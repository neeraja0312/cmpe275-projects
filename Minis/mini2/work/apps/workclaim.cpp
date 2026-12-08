// Work claiming without a message queue (W6, D14). A table of jobs lives in shared memory, spread over the
// PEs (job j is on PE j % N, so no PE is a coordinator). Every PE walks the whole table and claims a job with
// compare-and-swap (0 -> its own id); only one PE can win each job. The winner does the work and counts the
// execution next to the job. Self-checks: every job was claimed, every job ran exactly once, and the numbers
// of jobs won by the PEs add up to the number of jobs. Exit status is non-zero if any check fails.
//
//   workclaim --loopback 4          4 PEs as threads of this process (default)
//   workclaim --real                one PE per process, configured from the environment
//   options: --jobs N (default 10000)   --work-us N (pretend each job takes this long, default 0)
//
// Limit: if a PE dies after claiming a job, the job stays claimed (no lease or recovery).
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <thread>

#include "pgasnet/loopback.h"
#include "shmem.h"

namespace {

std::atomic<int> g_failures{0};

void Run(int pe, int npes, long jobs, long work_us) {
  const long per_pe = (jobs + npes - 1) / npes;
  long* owner = static_cast<long*>(shmem_calloc(per_pe, sizeof(long)));  // 0 = free, else winner's id + 1
  long* runs = static_cast<long*>(shmem_calloc(per_pe, sizeof(long)));   // how often the job was executed
  long* total = static_cast<long*>(shmem_calloc(1, sizeof(long)));       // jobs won, summed on PE 0
  if (!owner || !runs || !total) {
    ++g_failures;
    return;
  }
  shmem_barrier_all();

  long won = 0, errors = 0;
  const auto start = std::chrono::steady_clock::now();
  for (long k = 0; k < jobs; ++k) {
    const long j = (k + pe * (jobs / npes)) % jobs;  // start at different places to spread the contention
    const int home = static_cast<int>(j % npes);
    const long slot = j / npes;
    const long previous = shmem_long_atomic_compare_swap(&owner[slot], 0, pe + 1, home);
    if (pgx_errno() != PGX_OK) {
      ++errors;
    } else if (previous == 0) {
      if (work_us) std::this_thread::sleep_for(std::chrono::microseconds(work_us));
      shmem_long_atomic_fetch_add(&runs[slot], 1, home);
      errors += pgx_errno() != PGX_OK;
      ++won;
    }
  }
  const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
  shmem_long_atomic_fetch_add(total, won, 0);
  shmem_barrier_all();

  long unclaimed = 0, not_once = 0;  // each PE checks the part of the table it holds
  for (long slot = 0; slot < per_pe; ++slot) {
    if (slot * npes + pe >= jobs) break;
    unclaimed += owner[slot] == 0;
    not_once += runs[slot] != 1;
  }
  const bool sum_ok = pe != 0 || *total == jobs;
  if (errors || unclaimed || not_once || !sum_ok) ++g_failures;
  std::printf("pe=%d jobs=%ld won=%ld errors=%ld unclaimed_here=%ld not_exactly_once_here=%ld%s ms=%.1f\n", pe, jobs,
              won, errors, unclaimed, not_once, pe == 0 ? (sum_ok ? " total_ok=1" : " total_ok=0") : "", ms);
  shmem_barrier_all();
}

}  // namespace

int main(int argc, char** argv) {
  int pes = 4;
  bool real = false;
  long jobs = 10000, work_us = 0;
  bool ok = true;
  for (int i = 1; ok && i < argc; ++i) {
    const std::string a = argv[i];
    if (a == "--real") real = true;
    else if (a == "--loopback" && i + 1 < argc) pes = std::atoi(argv[++i]);
    else if (a == "--jobs" && i + 1 < argc) jobs = std::atol(argv[++i]);
    else if (a == "--work-us" && i + 1 < argc) work_us = std::atol(argv[++i]);
    else ok = false;
  }
  if (!ok || pes < 1 || jobs < 1 || work_us < 0) {
    std::fprintf(stderr, "usage: %s [--loopback N | --real] [--jobs N] [--work-us N]\n", argv[0]);
    return 2;
  }
  pgx_set_error_mode(PGX_ERRMODE_RETURN);  // a service reports problems instead of aborting
  if (real) {
    shmem_init();
    if (pgx_errno() != PGX_OK) {
      std::fprintf(stderr, "shmem_init failed: %s\n", pgx_strerror(pgx_errno()));
      return 1;
    }
    Run(shmem_my_pe(), shmem_n_pes(), jobs, work_us);
    shmem_finalize();
  } else {
    pgx::LoopbackOptions lo;
    lo.heap_bytes = static_cast<size_t>(jobs) * 2 * sizeof(long) + (size_t{1} << 20);
    pgx::RunLoopback(pes, lo, [&](int pe, pgx::LoopbackControl&) { Run(pe, pes, jobs, work_us); });
  }
  return g_failures.load() == 0 ? 0 : 1;
}
