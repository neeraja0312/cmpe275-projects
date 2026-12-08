// A global rate limiter implemented with one-sided atomics (M8, D14). Every request attempts to
// reserve one slot by atomically incrementing a counter owned by PE 0. The old value returned by
// fetch_add decides whether the request is inside the limit. No coordinator process handles the
// requests: PE 0 only owns the shared counter, while every PE runs the same request loop.
//
//   ratelimit --loopback 4                 4 PEs as threads of this process (default)
//   ratelimit --real                       one PE per process, configured from the environment
//   options: --limit N (default 1000), --requests N (default 1000), --delay-us N (default 0)
//
// The program is self-checking. It expects exactly min(limit, total requests) accepted requests,
// and reports any transport or atomic errors. A request that arrives after the limit is rejected;
// the counter may exceed the limit because every request must participate in one atomic operation.

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <string>
#include <thread>

#include "pgasnet/loopback.h"
#include "shmem.h"

namespace {

std::atomic<int> g_failures{0};
std::mutex g_print;

void Run(int pe, int npes, long limit, long requests, long delay_us) {
  // The counter and total are symmetric allocations, so every PE gets the same offsets.
  long* attempts = static_cast<long*>(shmem_calloc(1, sizeof(long)));       // owned by PE 0
  long* accepted_sum = static_cast<long*>(shmem_calloc(1, sizeof(long)));  // owned by PE 0
  if (!attempts || !accepted_sum) {
    ++g_failures;
    return;
  }
  shmem_barrier_all();

  long accepted = 0;
  long errors = 0;
  const auto start = std::chrono::steady_clock::now();
  for (long i = 0; i < requests; ++i) {
    const long old = shmem_long_atomic_fetch_add(attempts, 1, 0);
    if (pgx_errno() != PGX_OK) {
      ++errors;
    } else if (old < limit) {
      ++accepted;
    }
    if (delay_us > 0) std::this_thread::sleep_for(std::chrono::microseconds(delay_us));
  }
  const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();

  shmem_long_atomic_fetch_add(accepted_sum, accepted, 0);
  errors += pgx_errno() != PGX_OK;
  shmem_barrier_all();

  const long total_requests = requests * npes;
  const long expected = limit < total_requests ? limit : total_requests;
  const bool total_ok = pe != 0 || *accepted_sum == expected;
  if (errors || !total_ok) ++g_failures;

  {
    std::lock_guard<std::mutex> lk(g_print);
    std::printf("pe=%d limit=%ld requests=%ld accepted=%ld errors=%ld%s ms=%.1f\n", pe, limit, requests,
                accepted, errors, pe == 0 ? (total_ok ? " total_ok=1" : " total_ok=0") : "", ms);
  }
  shmem_barrier_all();
}

}  // namespace

int main(int argc, char** argv) {
  int pes = 4;
  bool real = false;
  long limit = 1000, requests = 1000, delay_us = 0;
  bool ok = true;
  for (int i = 1; ok && i < argc; ++i) {
    const std::string a = argv[i];
    if (a == "--real") real = true;
    else if (a == "--loopback" && i + 1 < argc) pes = std::atoi(argv[++i]);
    else if (a == "--limit" && i + 1 < argc) limit = std::atol(argv[++i]);
    else if (a == "--requests" && i + 1 < argc) requests = std::atol(argv[++i]);
    else if (a == "--delay-us" && i + 1 < argc) delay_us = std::atol(argv[++i]);
    else ok = false;
  }
  if (!ok || pes < 1 || limit < 0 || requests < 1 || delay_us < 0) {
    std::fprintf(stderr, "usage: %s [--loopback N | --real] [--limit N] [--requests N] [--delay-us N]\n", argv[0]);
    return 2;
  }

  pgx_set_error_mode(PGX_ERRMODE_RETURN);  // a service reports transport failures instead of aborting
  if (real) {
    shmem_init();
    if (pgx_errno() != PGX_OK) {
      std::fprintf(stderr, "shmem_init failed: %s\n", pgx_strerror(pgx_errno()));
      return 1;
    }
    Run(shmem_my_pe(), shmem_n_pes(), limit, requests, delay_us);
    shmem_finalize();
  } else {
    pgx::LoopbackOptions lo;
    lo.heap_bytes = (size_t{2} << 20);
    pgx::RunLoopback(pes, lo, [&](int pe, pgx::LoopbackControl&) { Run(pe, pes, limit, requests, delay_us); });
  }
  return g_failures.load() == 0 ? 0 : 1;
}
