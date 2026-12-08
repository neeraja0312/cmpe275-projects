// Ordering litmus tests (W5). Each says which rule of handoff/RULES-TABLE.md (R..) it checks. The loopback
// runs in delayed mode: a non-blocking put is held back until something orders it, so a missing quiet or
// fence shows up every time instead of once in a million runs. That demonstrates what the contract ALLOWS;
// how often it happens on a real network is a separate measurement.
#include <atomic>
#include <thread>

#include "pgasnet/loopback.h"
#include "shmem.h"
#include "test_util.h"

using pgx::LoopbackControl;
using pgx::LoopbackOptions;
using pgx::RunLoopback;

namespace {
LoopbackOptions Delayed() {
  LoopbackOptions o;
  o.delay_nbi_puts = true;
  return o;
}

// PE 0 writes data to PE 1 (non-blocking) and then raises a flag on PE 2, a different target. PE 2 reads the
// data from PE 1 when it sees the flag. Returns what PE 2 read.
long DataSeenThroughThirdPe(bool quiet_before_flag) {
  std::atomic<long> seen{-1};
  RunLoopback(3, Delayed(), [&](int pe, LoopbackControl&) {
    long* data = static_cast<long*>(shmem_calloc(1, sizeof(long)));
    long* flag = static_cast<long*>(shmem_calloc(1, sizeof(long)));
    shmem_barrier_all();
    if (pe == 0) {
      const long value = 42;
      shmem_long_put_nbi(data, &value, 1, 1);
      if (quiet_before_flag) shmem_quiet();
      else shmem_fence();  // orders puts to one PE only, so it does not help here
      shmem_long_p(flag, 1, 2);
      while (seen.load() < 0) std::this_thread::yield();  // the barrier below would quiet and spoil the test
    } else if (pe == 2) {
      shmem_long_wait_until(flag, SHMEM_CMP_EQ, 1);
      seen = shmem_long_g(data, 1);
    }
    shmem_barrier_all();
  });
  return seen;
}
}  // namespace

// R-fence: fence does not order puts to different PEs (negative case).
TEST(litmus_fence_does_not_order_across_targets) { CHECK(DataSeenThroughThirdPe(false) == 0); }

// R-quiet: after quiet, a flag sent to a third PE guarantees the data.
TEST(litmus_quiet_orders_across_targets) { CHECK(DataSeenThroughThirdPe(true) == 42); }

// R-order: puts from one PE to one target are applied in issue order, also non-blocking ones.
TEST(litmus_puts_to_one_target_apply_in_issue_order) {
  RunLoopback(2, Delayed(), [](int pe, LoopbackControl&) {
    long* x = static_cast<long*>(shmem_calloc(1, sizeof(long)));
    if (pe == 0) {
      for (long v = 1; v <= 100; ++v) shmem_long_put_nbi(x, &v, 1, 1);
      CHECK(shmem_long_g(x, 1) == 100);  // the get is ordered after all of them
    }
    shmem_barrier_all();
  });
}

// R-order: an atomic to the same target cannot overtake an earlier non-blocking put (message passing with an
// atomic flag), repeated many times.
TEST(litmus_message_passing_with_atomic_flag) {
  constexpr long kIters = 2000;
  RunLoopback(2, Delayed(), [](int pe, LoopbackControl&) {
    long* data = static_cast<long*>(shmem_calloc(32, sizeof(long)));
    long* flag = static_cast<long*>(shmem_calloc(1, sizeof(long)));
    long* ack = static_cast<long*>(shmem_calloc(1, sizeof(long)));
    shmem_barrier_all();
    long msg[32];
    for (long i = 1; i <= kIters; ++i) {
      if (pe == 0) {
        for (long& w : msg) w = i;
        shmem_long_put_nbi(data, msg, 32, 1);
        shmem_long_atomic_set(flag, i, 1);
        shmem_long_wait_until(ack, SHMEM_CMP_EQ, i);
      } else {
        shmem_long_wait_until(flag, SHMEM_CMP_EQ, i);
        CHECK(data[0] == i && data[31] == i);
        shmem_long_p(ack, i, 0);
      }
    }
  });
}

// R-quiet: quiet completes the outstanding puts to every target, not only the last one used.
TEST(litmus_quiet_completes_puts_to_all_targets) {
  RunLoopback(4, Delayed(), [](int pe, LoopbackControl&) {
    long* x = static_cast<long*>(shmem_calloc(1, sizeof(long)));
    shmem_barrier_all();
    if (pe == 0) {
      const long v = 7;
      for (int dst = 1; dst < 4; ++dst) shmem_long_put_nbi(x, &v, 1, dst);
      shmem_quiet();
      for (int dst = 1; dst < 4; ++dst) CHECK(shmem_long_g(x, dst) == 7);
    }
    shmem_barrier_all();
  });
}

// R-fail: an outstanding put whose target dies is reported by quiet, not silently dropped.
TEST(litmus_quiet_reports_a_put_to_a_dead_peer) {
  RunLoopback(2, Delayed(), [](int pe, LoopbackControl& ctl) {
    long* x = static_cast<long*>(shmem_calloc(1, sizeof(long)));
    shmem_barrier_all();
    if (pe == 0) {
      const long v = 1;
      shmem_long_put_nbi(x, &v, 1, 1);
      ctl.Kill(1);
      shmem_quiet();
      CHECK_ERR(PGX_ERR_UNREACHABLE);
    }
  });
}
