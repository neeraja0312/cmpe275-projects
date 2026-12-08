// Correctness checks that need a real transport between separate processes (W5): run with
// scripts/run_local.sh on one machine or run_pe.sh on several. The in-process tests cannot see these paths.
//
//   netcheck truncate     a reply longer than the caller's buffer reports PGX_ERR_TRUNCATED, the full length
//                         and the first bytes (rule in src/transport.h)
//   netcheck bulk [MiB]   every PE puts to and gets from every other PE at the same time, then checks bytes
//   netcheck death        (3 or more PEs) the last PE exits; the survivors' operations among themselves must
//                         keep working, and operations on the dead PE must fail instead of hanging
// Exit status is non-zero if a check fails.
#include <unistd.h>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

#include "shmem.h"

namespace {

int g_failures = 0;

void Check(bool ok, const char* what) {
  if (!ok) {
    std::printf("pe=%d FAIL %s (last error: %s)\n", shmem_my_pe(), what, pgx_strerror(pgx_errno()));
    ++g_failures;
  }
}

unsigned char Byte(int src, size_t i) { return static_cast<unsigned char>(src * 41 + i * 7 + (i >> 8)); }

int Hundred(void*, const void*, size_t, void* out, size_t out_cap, size_t* out_len) {
  for (size_t i = 0; i < 100 && i < out_cap; ++i) static_cast<unsigned char*>(out)[i] = Byte(0, i);
  *out_len = 100;
  return 0;
}

void Truncate(int pe, int npes) {
  pgx_register_handler(1, Hundred, nullptr);
  shmem_barrier_all();
  unsigned char out[10] = {};
  size_t len = 0;
  const pgx_err e = pgx_call((pe + 1) % npes, 1, nullptr, 0, out, sizeof out, &len);
  Check(e == PGX_ERR_TRUNCATED, "status is PGX_ERR_TRUNCATED");
  Check(len == 100, "out_len is the full length, 100");
  Check(out[0] == Byte(0, 0) && out[9] == Byte(0, 9), "the first out_cap bytes were delivered");
}

void Bulk(int pe, int npes, size_t n) {
  unsigned char* in = static_cast<unsigned char*>(shmem_malloc(n * npes));
  Check(in != nullptr, "allocate");
  if (!in) return;
  std::vector<unsigned char> out(n), back(n);
  for (size_t i = 0; i < n; ++i) out[i] = Byte(pe, i);
  shmem_barrier_all();
  const auto start = std::chrono::steady_clock::now();
  // Several non-blocking puts per peer: requests and acknowledgements then travel both ways at once.
  for (int rep = 0; rep < 4; ++rep) {
    for (int k = 1; k < npes; ++k) {
      shmem_putmem_nbi(in + pe * n, out.data(), n, (pe + k) % npes);
      Check(pgx_errno() == PGX_OK, "bulk put");
    }
  }
  shmem_barrier_all();
  for (int src = 0; src < npes; ++src) {
    size_t wrong = 0;
    for (size_t i = 0; i < n; ++i) wrong += src != pe && in[src * n + i] != Byte(src, i);
    Check(wrong == 0, "every byte put by a peer arrived");
  }
  for (int k = 1; k < npes; ++k) {
    const int from = (pe + k) % npes;
    shmem_getmem(back.data(), in + pe * n, n, from);
    Check(pgx_errno() == PGX_OK && back == out, "bulk get returns what was put");
  }
  std::printf("pe=%d bulk of %zu bytes per peer took %.0f ms\n", pe, n,
              std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());
}

void Death(int pe, int npes) {
  long* x = static_cast<long*>(shmem_calloc(1, sizeof(long)));
  shmem_barrier_all();
  const int victim = npes - 1;
  if (pe == victim) {
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    _exit(0);  // crash: no finalize, the sockets just close
  }
  // Keep operations between survivors in flight while the victim dies.
  const int friend_pe = (pe + 1) % victim;
  long errors = 0, ops = 0;
  const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(2);
  while (std::chrono::steady_clock::now() < until) {
    shmem_long_atomic_fetch_add(x, 1, friend_pe);
    errors += pgx_errno() != PGX_OK;
    ++ops;
  }
  std::printf("pe=%d operations on survivor %d: %ld, failed: %ld\n", pe, friend_pe, ops, errors);
  Check(errors == 0, "operations between survivors are unaffected by another PE's death");
  const auto start = std::chrono::steady_clock::now();
  shmem_long_p(x, 1, victim);
  Check(pgx_errno() == PGX_ERR_UNREACHABLE, "put to the dead PE reports UNREACHABLE");
  shmem_barrier_all();
  Check(pgx_errno() != PGX_OK, "barrier with a dead PE returns an error");
  Check(std::chrono::steady_clock::now() - start < std::chrono::seconds(40), "failure is reported within 40 s");
}

}  // namespace

int main(int argc, char** argv) {
  const std::string mode = argc > 1 ? argv[1] : "";
  const long mib = argc > 2 ? std::atol(argv[2]) : 8;
  if ((mode != "truncate" && mode != "bulk" && mode != "death") || mib < 1) {
    std::fprintf(stderr, "usage: %s truncate | bulk [MiB per peer] | death   (start with run_local.sh)\n", argv[0]);
    return 2;
  }
  pgx_set_error_mode(PGX_ERRMODE_RETURN);
  shmem_init();
  if (pgx_errno() != PGX_OK) {
    std::fprintf(stderr, "shmem_init failed: %s\n", pgx_strerror(pgx_errno()));
    return 1;
  }
  const int pe = shmem_my_pe(), npes = shmem_n_pes();
  if (npes < (mode == "death" ? 3 : 2)) {
    std::fprintf(stderr, "netcheck %s needs more PEs\n", mode.c_str());
    return 2;
  }
  if (mode == "truncate") Truncate(pe, npes);
  else if (mode == "bulk") Bulk(pe, npes, static_cast<size_t>(mib) << 20);
  else Death(pe, npes);
  std::printf("pe=%d %s: %s\n", pe, mode.c_str(), g_failures ? "FAILED" : "ok");
  if (mode == "death") {
    std::fflush(stdout);
    shmem_finalize();  // its barrier fails at once (the dead PE is known), but it joins the transport's threads
    _exit(g_failures ? 1 : 0);
  }
  shmem_finalize();
  Check(pgx_errno() == PGX_OK, "finalize");
  return g_failures ? 1 : 0;
}
