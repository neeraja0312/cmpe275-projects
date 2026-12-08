// The TCP transport over real sockets. Each test forks one process per PE on 127.0.0.1, runs a body in every
// process and checks that all of them succeed. The bodies cover the transport contract (src/transport.h):
// data integrity, atomics, ordering, remote procedures, failure handling, deadlines.
#include <fcntl.h>
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

#include "shmem.h"
#include "test_util.h"

namespace {

using Body = void (*)(int me, int n);
using Clk = std::chrono::steady_clock;

void SleepMs(int ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }
double MsSince(Clk::time_point t) { return std::chrono::duration<double, std::milli>(Clk::now() - t).count(); }

// Runs body(me, n) in n forked processes, one PE each. `dying` is a bit mask of ranks that are expected to
// kill themselves (their exit status is not checked). Children never return from here.
void RunProcesses(int n, int timeout_ms, Body body, unsigned dying = 0, size_t heap = size_t{8} << 20) {
  static int round = 0;
  const int base = 20000 + (static_cast<int>(getpid()) * 13 + 29 * round++) % 20000;
  char path[] = "/tmp/pgasnet_peers_XXXXXX";
  const int pf = mkstemp(path);
  CHECK(pf >= 0);
  if (pf < 0) return;
  std::string peers;
  for (int i = 0; i < n; ++i) peers += std::to_string(i) + " 127.0.0.1:" + std::to_string(base + i) + "\n";
  CHECK(write(pf, peers.data(), peers.size()) == static_cast<ssize_t>(peers.size()));
  close(pf);

  std::fflush(nullptr);
  std::vector<pid_t> pids;
  for (int me = 0; me < n; ++me) {
    const pid_t pid = fork();
    if (pid == 0) {
      alarm(100);  // a hung child must not hang the test run
      setenv("PGASNET_PEERS", path, 1);
      setenv("PGASNET_RANK", std::to_string(me).c_str(), 1);
      setenv("SHMEM_SYMMETRIC_SIZE", std::to_string(heap).c_str(), 1);
      setenv("PGASNET_TIMEOUT_MS", std::to_string(timeout_ms).c_str(), 1);
      const int before = t::Failures();
      shmem_init();
      if (pgx_errno() != PGX_OK) _exit(3);
      const int app_fd = open("/dev/null", O_RDONLY);  // a file the application opens after init
      body(me, n);
      shmem_finalize();
      CHECK(fcntl(app_fd, F_GETFD) != -1);  // finalize must not close descriptors it does not own
      if (!dying && pgx_errno() != PGX_OK) {  // a clean shutdown must not report an error
        std::fprintf(stderr, "  PE%d finalize: %s\n", me, pgx_strerror(pgx_errno()));
        _exit(4);
      }
      _exit(t::Failures() > before ? 1 : 0);
    }
    CHECK(pid > 0);
    pids.push_back(pid);
  }
  for (int me = 0; me < n; ++me) {
    int status = 0;
    waitpid(pids[me], &status, 0);
    if (dying & (1u << me)) continue;
    const bool ok = WIFEXITED(status) && WEXITSTATUS(status) == 0;
    if (!ok) std::fprintf(stderr, "  PE%d did not finish cleanly (status %d)\n", me, status);
    CHECK(ok);
  }
  unlink(path);
}

[[noreturn]] void Die() { kill(getpid(), SIGKILL); for (;;) pause(); }

int Echo(void*, const void* in, size_t in_len, void* out, size_t cap, size_t* out_len) {
  std::memcpy(out, in, in_len < cap ? in_len : cap);
  *out_len = in_len;
  return 0;
}
int Slow(void*, const void*, size_t, void* out, size_t, size_t* out_len) {
  SleepMs(800);
  *static_cast<char*>(out) = 1;
  *out_len = 1;
  return 0;
}
int ReadBack(void* ctx, const void*, size_t, void* out, size_t, size_t* out_len) {
  const long v = shmem_long_g(static_cast<long*>(ctx), 0);  // a handler on PE1 reads PE0, the PE that called it
  std::memcpy(out, &v, sizeof v);
  *out_len = sizeof v;
  return pgx_errno() == PGX_OK ? 0 : 1;
}

// ---- bodies ----

void DataBody(int me, int n) {
  const size_t kSlot = size_t{5} << 20;
  char* buf = static_cast<char*>(shmem_calloc(n, kSlot));
  long* ctr = static_cast<long*>(shmem_calloc(1, sizeof(long)));
  long* arr = static_cast<long*>(shmem_calloc(1, 1000 * sizeof(long)));
  shmem_barrier_all();
  // Every PE writes and reads back every PE, up to 4 MiB. Large blocks go both ways at the same time, which
  // used to deadlock when the reader thread did the sending.
  for (size_t sz : {size_t{1}, size_t{7}, size_t{8}, size_t{9}, size_t{64}, size_t{1000}, size_t{65536},
                    size_t{1} << 20, size_t{4} << 20}) {
    std::vector<char> out(sz), in(sz);
    for (int dst = 0; dst < n; ++dst) {
      for (size_t i = 0; i < sz; ++i) out[i] = static_cast<char>(me * 31 + i * 7 + sz);
      shmem_putmem(buf + me * kSlot, out.data(), sz, dst);
      shmem_getmem(in.data(), buf + me * kSlot, sz, dst);
      CHECK(std::memcmp(in.data(), out.data(), sz) == 0);
    }
  }
  shmem_barrier_all();
  for (int i = 0; i < 1000; ++i) shmem_long_atomic_fetch_add(ctr, 1, 0);
  shmem_barrier_all();
  CHECK(shmem_long_atomic_fetch(ctr, 0) == 1000L * n);  // no update lost, none duplicated
  for (int i = 0; i < 100; ++i) shmem_barrier_all();
  if (me == 0) {  // non-blocking puts are all applied after quiet
    for (long i = 0; i < 1000; ++i) shmem_long_put_nbi(arr + i, &i, 1, 1);
    shmem_quiet();
  }
  shmem_barrier_all();
  if (me == 1) for (long i = 0; i < 1000; ++i) CHECK(arr[i] == i);
}

void LitmusBody(int me, int) {  // data, fence, flag: a reader that sees the flag sees all the data
  long* data = static_cast<long*>(shmem_calloc(1, 64 * sizeof(long)));
  long* flag = static_cast<long*>(shmem_calloc(1, sizeof(long)));
  long* ack = static_cast<long*>(shmem_calloc(1, sizeof(long)));
  shmem_barrier_all();
  long msg[64];
  for (long i = 1; i <= 1000; ++i) {
    if (me == 0) {
      for (long& w : msg) w = i;
      shmem_putmem(data, msg, sizeof msg, 1);
      shmem_fence();
      shmem_long_p(flag, i, 1);
      shmem_long_wait_until(ack, SHMEM_CMP_EQ, i);
    } else {
      shmem_long_wait_until(flag, SHMEM_CMP_EQ, i);
      CHECK(data[0] == i && data[31] == i && data[63] == i);
      shmem_long_p(ack, i, 0);
    }
  }
}

void RpcBody(int me, int) {
  long* x = static_cast<long*>(shmem_calloc(1, sizeof(long)));
  if (me == 0) *x = 77;
  CHECK(pgx_register_handler(1, Echo, nullptr) == PGX_OK);
  CHECK(pgx_register_handler(2, ReadBack, x) == PGX_OK);
  shmem_barrier_all();
  if (me == 1) {
    char in[11] = "0123456789", out[4];
    size_t len = 0;
    CHECK(pgx_call(0, 1, in, 11, out, sizeof out, &len) == PGX_ERR_TRUNCATED);
    CHECK(len == 11);  // a truncated reply still reports the full length
    char big[16];
    CHECK(pgx_call(0, 1, in, 11, big, sizeof big, &len) == PGX_OK && len == 11 && std::memcmp(big, in, 11) == 0);
    CHECK(pgx_call(0, 99, in, 1, big, sizeof big, &len) == PGX_ERR_NO_HANDLER);
  }
  if (me == 0) {  // a handler on PE1 calls back into PE0, which is waiting for it: must not deadlock
    long v = 0;
    CHECK(pgx_call(1, 2, nullptr, 0, &v, sizeof v, nullptr) == PGX_OK);
    CHECK(v == 77);
  }
  shmem_barrier_all();
}

void CrosstalkBody(int me, int) {  // PE2 dies while PE0 has a call in flight to the healthy PE1
  CHECK(pgx_register_handler(3, Slow, nullptr) == PGX_OK);
  shmem_barrier_all();
  if (me == 2) {
    SleepMs(300);
    Die();
  }
  if (me == 0) {
    char out[4];
    size_t len = 0;
    CHECK(pgx_call(1, 3, nullptr, 0, out, sizeof out, &len) == PGX_OK);  // not failed by PE2's death
  }
  SleepMs(1200);
}

void DeathBody(int me, int) {  // errors for the dead PE, normal service between the survivors
  long* x = static_cast<long*>(shmem_calloc(1, sizeof(long)));
  shmem_barrier_all();
  if (me == 2) Die();
  const auto s = Clk::now();  // slow machines (and sanitizers) may kill PE2 late: wait until it is noticed
  while (shmem_pe_accessible(2) && MsSince(s) < 5000) SleepMs(10);
  CHECK(shmem_pe_accessible(2) == 0);
  shmem_long_p(x, 1, 2);
  CHECK(pgx_errno() == PGX_ERR_UNREACHABLE);
  shmem_barrier_all();  // must fail, not hang
  CHECK(pgx_errno() != PGX_OK);
  shmem_long_p(x, 5, 1 - me);
  CHECK(pgx_errno() == PGX_OK);
  SleepMs(300);  // let the other survivor finish its own check first
}

void IdleBody(int me, int n) {  // a connection that stays idle longer than the (short) deadline must survive
  long* x = static_cast<long*>(shmem_calloc(1, sizeof(long)));
  shmem_barrier_all();
  SleepMs(2500);
  shmem_long_p(x, 5, (me + 1) % n);
  CHECK(pgx_errno() == PGX_OK);
  shmem_barrier_all();
  CHECK(pgx_errno() == PGX_OK);
}

}  // namespace

TEST(tcp_data_atomics_barrier_across_four_processes) { RunProcesses(4, 20000, DataBody, 0, size_t{32} << 20); }
TEST(tcp_fence_orders_data_before_flag) { RunProcesses(2, 20000, LitmusBody); }
TEST(tcp_remote_procedures_truncation_and_reentrant_handler) { RunProcesses(2, 5000, RpcBody); }
TEST(tcp_dead_peer_does_not_fail_calls_to_healthy_peers) { RunProcesses(3, 10000, CrosstalkBody, 1u << 2); }
TEST(tcp_dead_peer_reports_errors_survivors_keep_working) { RunProcesses(3, 4000, DeathBody, 1u << 2); }
TEST(tcp_idle_connection_survives_a_short_deadline) { RunProcesses(3, 300, IdleBody); }
