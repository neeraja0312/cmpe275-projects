// Correctness at scale (W5): invariants that must hold exactly with 2, 3 and 6 PEs, repeated. Rules (R..)
// refer to handoff/RULES-TABLE.md.
#include <cstdint>
#include <vector>

#include "pgasnet/loopback.h"
#include "shmem.h"
#include "test_util.h"

using pgx::LoopbackControl;
using pgx::LoopbackOptions;
using pgx::RunLoopback;

namespace {

constexpr int kScales[] = {2, 3, 6};

// A different byte pattern for every (source, destination, round).
uint8_t Byte(int src, int dst, int round, size_t i) {
  return static_cast<uint8_t>(src * 41 + dst * 17 + round * 13 + i * 7 + (i >> 8));
}

}  // namespace

// R-atomic: no increment is lost, whether it is a fetch_add or a compare-and-swap loop, int or long.
TEST(veracity_counters_lose_no_updates) {
  constexpr int kOps = 5000;
  for (int npes : kScales) {
    RunLoopback(npes, {}, [&](int, LoopbackControl&) {
      long* added = static_cast<long*>(shmem_calloc(1, sizeof(long)));
      int* swapped = static_cast<int*>(shmem_calloc(1, sizeof(int)));
      shmem_barrier_all();
      for (int i = 0; i < kOps; ++i) {
        shmem_long_atomic_fetch_add(added, 1, i % npes);  // every PE's counter gets hit
        int seen = shmem_int_atomic_fetch(swapped, 0);
        for (;;) {
          const int old = shmem_int_atomic_compare_swap(swapped, seen, seen + 1, 0);
          if (old == seen) break;
          seen = old;
        }
      }
      shmem_barrier_all();
      long sum = 0;
      for (int p = 0; p < npes; ++p) sum += shmem_long_g(added, p);
      CHECK(sum == static_cast<long>(kOps) * npes);
      CHECK(shmem_int_g(swapped, 0) == kOps * npes);
      shmem_barrier_all();
    });
  }
}

// R-barrier: after barrier_all, everything every PE wrote to every PE is there, byte for byte. The delayed
// mode makes the barrier's quiet do the work.
TEST(veracity_all_to_all_checksums) {
  constexpr size_t kSizes[] = {1, 8, 13, 4096, 70001};
  constexpr size_t kSlot = 70001;
  for (int npes : kScales) {
    LoopbackOptions opts;
    opts.heap_bytes = kSlot * 8;
    opts.delay_nbi_puts = true;
    RunLoopback(npes, opts, [&](int pe, LoopbackControl&) {
      uint8_t* in = static_cast<uint8_t*>(shmem_calloc(npes, kSlot));
      std::vector<uint8_t> out(kSlot);
      int round = 0;
      for (int repeat = 0; repeat < 4; ++repeat) {
        for (size_t n : kSizes) {
          ++round;
          for (int dst = 0; dst < npes; ++dst) {
            for (size_t i = 0; i < n; ++i) out[i] = Byte(pe, dst, round, i);
            shmem_putmem_nbi(in + pe * kSlot, out.data(), n, dst);
          }
          shmem_barrier_all();
          size_t wrong = 0;
          for (int src = 0; src < npes; ++src)
            for (size_t i = 0; i < n; ++i) wrong += in[src * kSlot + i] != Byte(src, pe, round, i);
          CHECK(wrong == 0);
          shmem_barrier_all();  // nobody overwrites while a peer is still checking
        }
      }
    });
  }
}

// R-rma: large transfers (1 MiB and 16 MiB, the sizes a real transport has to split) arrive intact.
TEST(veracity_large_transfers) {
  for (size_t n : {size_t{1} << 20, size_t{16} << 20}) {
    LoopbackOptions opts;
    opts.heap_bytes = n + (size_t{1} << 20);
    RunLoopback(2, opts, [n](int pe, LoopbackControl&) {
      uint8_t* buf = static_cast<uint8_t*>(shmem_malloc(n));
      std::vector<uint8_t> local(n);
      if (pe == 0) {
        for (size_t i = 0; i < n; ++i) local[i] = Byte(0, 1, 3, i);
        shmem_putmem(buf, local.data(), n, 1);
        std::vector<uint8_t> back(n);
        shmem_getmem(back.data(), buf, n, 1);
        CHECK(back == local);
      }
      shmem_barrier_all();
    });
  }
}

// R-atomic, R-wait: a token goes round a ring many times; each PE adds 1 and hands it on, so the final value
// proves that no hop was lost or duplicated.
TEST(veracity_token_ring) {
  constexpr long kLaps = 300;
  for (int npes : kScales) {
    RunLoopback(npes, {}, [&](int pe, LoopbackControl&) {
      long* token = static_cast<long*>(shmem_calloc(1, sizeof(long)));
      shmem_barrier_all();
      const int next = (pe + 1) % npes;
      for (long lap = 0; lap < kLaps; ++lap) {
        const long mine = lap * npes + pe;  // the value at which it is this PE's turn
        if (mine > 0) shmem_long_wait_until(token, SHMEM_CMP_EQ, mine);
        shmem_long_p(token, mine + 1, next);
      }
      shmem_barrier_all();
      if (pe == 0) CHECK(*token == kLaps * npes);
    });
  }
}
