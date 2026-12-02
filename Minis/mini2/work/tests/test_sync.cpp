// Barrier, wait_until, fence/quiet litmus tests, behaviour when a peer dies.
#include <atomic>
#include <chrono>
#include <thread>

#include "pgasnet/loopback.h"
#include "shmem.h"
#include "test_util.h"

using pgx::LoopbackControl;
using pgx::LoopbackOptions;
using pgx::RunLoopback;

TEST(sync_barrier_holds_everyone_until_all_arrive) {
  for (int npes : {1, 2, 3, 4, 5, 8}) {
    std::atomic<int> arrived{0};
    RunLoopback(npes, {}, [&](int, LoopbackControl&) {
      for (int round = 0; round < 300; ++round) {  // many epochs reuse the two slot parities
        arrived.fetch_add(1);
        shmem_barrier_all();
        CHECK(arrived.load() == npes * (round + 1));  // all arrivals of this round are visible
        shmem_sync_all();
      }
    });
  }
}

TEST(sync_barrier_makes_prior_puts_visible) {
  RunLoopback(4, {}, [](int pe, LoopbackControl&) {
    long* slots = static_cast<long*>(shmem_malloc(4 * sizeof(long)));
    shmem_barrier_all();
    for (int round = 1; round <= 200; ++round) {
      for (int dst = 0; dst < 4; ++dst) shmem_long_p(&slots[pe], round * 10 + pe, dst);  // everyone writes everyone
      shmem_barrier_all();
      for (int src = 0; src < 4; ++src) CHECK(slots[src] == round * 10 + src);
      shmem_barrier_all();
    }
  });
}

// Message passing: bulk data, fence, then a flag. A reader that sees the flag must see all the data.
TEST(sync_fence_orders_data_before_flag) {
  constexpr int kWords = 64, kIters = 3000;
  RunLoopback(2, {}, [](int pe, LoopbackControl&) {
    long* data = static_cast<long*>(shmem_malloc(kWords * sizeof(long)));
    long* flag = static_cast<long*>(shmem_malloc(sizeof(long)));
    long* ack = static_cast<long*>(shmem_malloc(sizeof(long)));
    shmem_barrier_all();
    long msg[kWords];
    for (long i = 1; i <= kIters; ++i) {
      if (pe == 0) {
        for (long& w : msg) w = i;
        shmem_putmem(data, msg, sizeof msg, 1);
        shmem_fence();
        shmem_long_p(flag, i, 1);
        shmem_long_wait_until(ack, SHMEM_CMP_EQ, i);  // do not overwrite data the reader is still checking
      } else {
        shmem_long_wait_until(flag, SHMEM_CMP_EQ, i);
        for (long w : {data[0], data[kWords / 2], data[kWords - 1]}) CHECK(w == i);
        shmem_long_p(ack, i, 0);
      }
    }
  });
}

TEST(sync_wait_until_all_comparisons) {
  RunLoopback(1, {}, [](int, LoopbackControl&) {
    long* v = static_cast<long*>(shmem_malloc(sizeof(long)));
    int* w = static_cast<int*>(shmem_malloc(sizeof(int)));
    shmem_long_p(v, 5, 0);
    shmem_int_atomic_set(w, -4, 0);
    shmem_long_wait_until(v, SHMEM_CMP_EQ, 5);
    shmem_long_wait_until(v, SHMEM_CMP_NE, 3);
    shmem_long_wait_until(v, SHMEM_CMP_GT, 4);
    shmem_long_wait_until(v, SHMEM_CMP_GE, 5);
    shmem_long_wait_until(v, SHMEM_CMP_LE, 5);
    shmem_long_wait_until(v, SHMEM_CMP_LT, 6);
    shmem_int_wait_until(w, SHMEM_CMP_LT, 0);  // negative 4-byte values compare as signed
    CHECK_ERR(PGX_OK);
    shmem_long_wait_until(v, 99, 0);  // not a comparison constant
    CHECK_ERR(PGX_ERR_ARG);
    int on_stack = 0;
    shmem_int_wait_until(&on_stack, SHMEM_CMP_EQ, 0);
    CHECK_ERR(PGX_ERR_BOUNDS);
  });
}

TEST(sync_wait_until_is_woken_by_a_remote_put) {
  RunLoopback(2, {}, [](int pe, LoopbackControl&) {
    long* v = static_cast<long*>(shmem_malloc(sizeof(long)));
    shmem_barrier_all();
    if (pe == 0) {
      std::this_thread::sleep_for(std::chrono::milliseconds(50));  // long enough to reach the sleeping phase
      shmem_long_p(v, 1, 1);
    } else {
      shmem_long_wait_until(v, SHMEM_CMP_EQ, 1);
      CHECK_ERR(PGX_OK);
    }
  });
}

TEST(sync_wait_until_times_out) {
  LoopbackOptions opts;
  opts.timeout_ms = 100;
  RunLoopback(1, opts, [](int, LoopbackControl&) {
    long* v = static_cast<long*>(shmem_malloc(sizeof(long)));
    const auto start = std::chrono::steady_clock::now();
    shmem_long_wait_until(v, SHMEM_CMP_EQ, 1);  // never happens
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();
    CHECK_ERR(PGX_ERR_TIMEOUT);
    CHECK(ms >= 100 && ms < 2000);
  });
}

TEST(sync_dead_peer_fails_operations_and_barrier) {
  RunLoopback(3, {}, [](int pe, LoopbackControl& ctl) {
    long* x = static_cast<long*>(shmem_malloc(sizeof(long)));
    shmem_barrier_all();
    if (pe == 2) {
      ctl.Kill(2);  // PE 2 "crashes" and takes no further part
      return;
    }
    while (ctl.Alive(2)) std::this_thread::yield();
    CHECK(shmem_pe_accessible(2) == 0);
    shmem_long_p(x, 1, 2);
    CHECK_ERR(PGX_ERR_UNREACHABLE);
    CHECK(shmem_long_g(x, 2) == 0);
    CHECK_ERR(PGX_ERR_UNREACHABLE);
    shmem_long_p(x, 1, 1 - pe);  // the survivors can still talk to each other
    CHECK_ERR(PGX_OK);
    shmem_barrier_all();  // must fail, not hang
    CHECK_ERR(PGX_ERR_UNREACHABLE);
  });
}

TEST(sync_barrier_times_out_when_a_peer_never_arrives) {
  LoopbackOptions opts;
  opts.timeout_ms = 150;
  std::atomic<int> done{0};
  RunLoopback(2, opts, [&](int pe, LoopbackControl&) {
    if (pe == 0) {
      shmem_barrier_all();  // PE 1 is alive but never calls the barrier
      CHECK_ERR(PGX_ERR_TIMEOUT);
      done = 1;
    } else {
      while (!done.load()) std::this_thread::yield();
    }
  });
}

// ---- Delayed non-blocking puts: the loopback holds them until something orders them, so these tests
// ---- can actually tell quiet, barrier_all, sync_all and a later blocking put apart.

TEST(sync_nbi_put_is_invisible_until_quiet) {
  LoopbackOptions opts;
  opts.delay_nbi_puts = true;
  std::atomic<int> step{0};
  RunLoopback(2, opts, [&](int pe, LoopbackControl&) {
    long* x = static_cast<long*>(shmem_malloc(sizeof(long)));
    if (pe == 0) {
      shmem_long_put_nbi(x, new long(42), 1, 1);  // leaked on purpose: the source must not be needed after the call
      step = 1;
      while (step.load() < 2) std::this_thread::yield();
      shmem_quiet();
      step = 3;
    } else {
      while (step.load() < 1) std::this_thread::yield();
      CHECK(shmem_long_g(x, 1) == 0);  // issued, but not applied yet
      step = 2;
      while (step.load() < 3) std::this_thread::yield();
      CHECK(shmem_long_g(x, 1) == 42);  // quiet applied it
    }
  });
}

// With 4 PEs PE 0 signals PE 1 and PE 2 during a barrier but never PE 3. A signal is ordered after earlier
// puts to the same PE, so sync_all (no quiet) leaves a put to PE 3 outstanding, and barrier_all (quiet first)
// completes it.
TEST(sync_barrier_all_completes_nbi_puts_but_sync_all_does_not) {
  LoopbackOptions opts;
  opts.delay_nbi_puts = true;
  std::atomic<int> checked{0};
  RunLoopback(4, opts, [&](int pe, LoopbackControl&) {
    long* x = static_cast<long*>(shmem_malloc(sizeof(long)));
    long one = 1;
    if (pe == 0) shmem_long_put_nbi(x, &one, 1, 3);
    shmem_sync_all();  // synchronizes, but does not complete outstanding puts
    if (pe == 3) {
      CHECK(shmem_long_g(x, 3) == 0);
      checked = 1;
    } else if (pe == 0) {
      while (!checked.load()) std::this_thread::yield();
    }
    shmem_barrier_all();  // quiet + barrier: now the put is applied
    if (pe == 3) CHECK(shmem_long_g(x, 3) == 1);
  });
}

TEST(sync_blocking_put_is_ordered_after_earlier_nbi_puts_to_the_same_pe) {
  LoopbackOptions opts;
  opts.delay_nbi_puts = true;
  RunLoopback(2, opts, [](int pe, LoopbackControl&) {
    long* data = static_cast<long*>(shmem_malloc(64 * sizeof(long)));
    long* flag = static_cast<long*>(shmem_malloc(sizeof(long)));
    if (pe == 0) {
      long msg[64];
      for (long& w : msg) w = 9;
      shmem_putmem_nbi(data, msg, sizeof msg, 1);
      shmem_fence();  // free: the transport keeps requests to one PE in order
      shmem_long_p(flag, 1, 1);
    } else {
      shmem_long_wait_until(flag, SHMEM_CMP_EQ, 1);
      CHECK(shmem_long_g(&data[0], 1) == 9 && shmem_long_g(&data[63], 1) == 9);
    }
  });
}
