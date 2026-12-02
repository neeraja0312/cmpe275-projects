// Coherent reads: consistent snapshots under concurrent writers, validated cache, stuck writers.
#include <atomic>
#include <chrono>
#include <thread>

#include "pgasnet/loopback.h"
#include "shmem.h"
#include "test_util.h"

using pgx::LoopbackControl;
using pgx::LoopbackOptions;
using pgx::RunLoopback;

// The payload is copied with plain memcpy while a writer may be inside it. That race is the point of a
// seqlock (the version check discards torn copies), but ThreadSanitizer cannot know that.
#if defined(__SANITIZE_THREAD__)
#define PGX_UNDER_TSAN 1
#elif defined(__has_feature)
#if __has_feature(thread_sanitizer)
#define PGX_UNDER_TSAN 1
#endif
#endif

TEST(seq_readers_never_see_torn_snapshots) {
#ifdef PGX_UNDER_TSAN
  return;
#endif
  constexpr int kWords = 32, kWrites = 1500;
  std::atomic<int> writers_done{0};
  std::atomic<long> torn{0}, reads{0};
  RunLoopback(4, {}, [&](int pe, LoopbackControl&) {
    void* block = shmem_calloc(1, PGX_SEQ_HEADER + kWords * sizeof(long));
    shmem_barrier_all();
    long buf[kWords];
    if (pe == 1 || pe == 2) {  // two writers at once: they must take turns
      for (int k = 1; k <= kWrites; ++k) {
        for (long& w : buf) w = pe * 1000000L + k;
        CHECK(pgx_seq_write(0, block, buf, sizeof buf) == PGX_OK);
      }
      ++writers_done;
    } else {  // PE 0 reads its own block, PE 3 reads remotely
      while (writers_done.load() < 2) {
        CHECK(pgx_seq_read(0, block, buf, sizeof buf) == PGX_OK);
        for (int i = 1; i < kWords; ++i) torn += buf[i] != buf[0];
        ++reads;
      }
    }
    shmem_barrier_all();
    if (pe == 0) CHECK(*static_cast<long*>(block) == 2 * 2 * kWrites);  // every write bumped the version twice
  });
  CHECK(torn.load() == 0);
  CHECK(reads.load() > 0);
}

TEST(seq_cache_hits_until_the_block_changes) {
  RunLoopback(2, {}, [](int pe, LoopbackControl&) {
    void* block = shmem_calloc(1, PGX_SEQ_HEADER + 8 * sizeof(long));
    long data[8], out[8] = {};
    pgx_seq_cache cache = PGX_SEQ_CACHE_INIT;
    int hit = -1;
    shmem_barrier_all();
    for (long gen = 1; gen <= 3; ++gen) {
      if (pe == 0) {
        for (long& w : data) w = gen;
        CHECK(pgx_seq_write(0, block, data, sizeof data) == PGX_OK);
      }
      shmem_barrier_all();
      if (pe == 1) {
        CHECK(pgx_seq_read_cached(0, block, &cache, out, sizeof out, &hit) == PGX_OK);
        CHECK(hit == 0 && out[0] == gen && out[7] == gen);  // changed since last time: re-read
        CHECK(pgx_seq_read_cached(0, block, &cache, out, sizeof out, &hit) == PGX_OK);
        CHECK(hit == 1 && out[0] == gen);                   // unchanged: only the version was fetched
        CHECK(pgx_seq_read_cached(0, block, &cache, out, sizeof out, nullptr) == PGX_OK);  // hit may be NULL
      }
      shmem_barrier_all();
    }
    CHECK(pgx_seq_read_cached(0, block, nullptr, out, sizeof out, &hit) == PGX_ERR_ARG);
  });
}

TEST(seq_errors_and_stuck_writer) {
  LoopbackOptions opts;
  opts.timeout_ms = 100;
  RunLoopback(2, opts, [](int pe, LoopbackControl&) {
    void* block = shmem_calloc(1, PGX_SEQ_HEADER + 64);
    long buf[8] = {};
    shmem_barrier_all();
    if (pe == 1) {
      int on_stack = 0;
      CHECK(pgx_seq_read(0, &on_stack, buf, sizeof buf) == PGX_ERR_BOUNDS);
      CHECK(pgx_seq_write(0, &on_stack, buf, sizeof buf) == PGX_ERR_BOUNDS);
      CHECK(pgx_seq_read(0, block, buf, 1 << 20) == PGX_ERR_BOUNDS);  // payload larger than the heap
      CHECK(pgx_seq_write(5, block, buf, sizeof buf) == PGX_ERR_PE);
    }
    shmem_barrier_all();
    if (pe == 0) shmem_long_atomic_set(static_cast<long*>(block), 7, 0);  // a writer "died" inside the block
    shmem_barrier_all();
    if (pe == 1) {
      CHECK(pgx_seq_read(0, block, buf, sizeof buf) == PGX_ERR_TIMEOUT);
      CHECK(pgx_seq_write(0, block, buf, sizeof buf) == PGX_ERR_TIMEOUT);
    }
  });
}
