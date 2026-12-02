// Symmetric heap: allocator, free/coalescing, symmetry across PEs, error paths.
#include <cstdint>
#include <cstdlib>

#include "pgasnet/loopback.h"
#include "shmem.h"
#include "test_util.h"

using pgx::LoopbackControl;
using pgx::LoopbackOptions;
using pgx::RunLoopback;

TEST(heap_blocks_are_symmetric_across_pes) {
  RunLoopback(3, {}, [](int pe, LoopbackControl&) {
    long* a = static_cast<long*>(shmem_malloc(8 * sizeof(long)));
    long* b = static_cast<long*>(shmem_malloc(8 * sizeof(long)));
    CHECK(a && b && a != b);
    CHECK((reinterpret_cast<uintptr_t>(a) & 63) == 0);
    CHECK((reinterpret_cast<uintptr_t>(b) & 63) == 0);
    shmem_barrier_all();
    // Writing through our own pointer b into the neighbour lands at the same offset in its heap.
    shmem_long_p(&b[3], 100 + pe, (pe + 1) % 3);
    shmem_barrier_all();
    CHECK(b[3] == 100 + (pe + 2) % 3);
    CHECK(a[3] == 0);  // fresh heap memory is zero
    shmem_free(b);
    shmem_free(a);
  });
}

TEST(heap_free_reuses_and_coalesces) {
  RunLoopback(2, {}, [](int, LoopbackControl&) {
    void* a = shmem_malloc(100);  // 100 B rounds up to 128 B
    void* b = shmem_malloc(100);
    void* c = shmem_malloc(100);
    CHECK(a < b && b < c);
    shmem_free(b);
    CHECK(shmem_malloc(100) == b);  // exact hole is reused
    shmem_free(b);
    shmem_free(a);  // a and b are adjacent: they merge into one 256 B hole
    CHECK(shmem_malloc(250) == a);
    shmem_free(a);
    shmem_free(c);  // everything is free and merged again
    CHECK(shmem_malloc(1u << 20) == a);  // the whole 1 MiB heap in one block
    shmem_free(a);
  });
}

TEST(heap_failure_modes) {
  RunLoopback(2, {}, [](int, LoopbackControl&) {
    CHECK(shmem_malloc(2u << 20) == nullptr);  // larger than the heap
    CHECK_ERR(PGX_ERR_NOMEM);
    CHECK(shmem_calloc(SIZE_MAX, 2) == nullptr);  // count * size overflows
    CHECK_ERR(PGX_ERR_NOMEM);

    void* p = shmem_malloc(64);
    CHECK(p != nullptr);
    CHECK_ERR(PGX_OK);
    shmem_free(p);
    CHECK_ERR(PGX_OK);
    shmem_free(p);  // double free
    CHECK_ERR(PGX_ERR_ARG);
    int on_stack = 0;
    shmem_free(&on_stack);  // never returned by shmem_malloc
    CHECK_ERR(PGX_ERR_ARG);
    shmem_free(nullptr);  // allowed, like free()
    CHECK_ERR(PGX_OK);
    CHECK(shmem_malloc(64) != nullptr);  // heap still usable after all of that
  });
}

TEST(heap_calloc_zeroes_reused_memory) {
  RunLoopback(2, {}, [](int, LoopbackControl&) {
    long* p = static_cast<long*>(shmem_malloc(16 * sizeof(long)));
    for (int i = 0; i < 16; ++i) p[i] = 7;
    shmem_free(p);
    long* q = static_cast<long*>(shmem_calloc(16, sizeof(long)));
    CHECK(q == p);  // same block, previously dirty
    for (int i = 0; i < 16; ++i) CHECK(q[i] == 0);
  });
}

TEST(heap_zero_size_and_accessibility) {
  RunLoopback(2, {}, [](int pe, LoopbackControl&) {
    void* z = shmem_malloc(0);  // a valid, distinct, minimum-size block
    CHECK(z != nullptr);
    CHECK(shmem_addr_accessible(z, 1 - pe) == 1);
    int on_stack = 0;
    CHECK(shmem_addr_accessible(&on_stack, 1 - pe) == 0);
    CHECK(shmem_addr_accessible(z, 5) == 0);  // no such PE
    CHECK(shmem_pe_accessible(pe) == 1 && shmem_pe_accessible(2) == 0 && shmem_pe_accessible(-1) == 0);
    CHECK(shmem_my_pe() == pe && shmem_n_pes() == 2);
  });
}

TEST(heap_single_pe_needs_no_peers) {
  RunLoopback(1, {}, [](int, LoopbackControl&) {
    long* x = static_cast<long*>(shmem_malloc(sizeof(long)));
    shmem_long_p(x, 5, 0);
    CHECK(*x == 5 && shmem_long_g(x, 0) == 5);
    CHECK(shmem_long_atomic_fetch_add(x, 3, 0) == 5 && *x == 8);
    shmem_barrier_all();
    shmem_sync_all();
    shmem_free(x);
  });
}

// The heap is rounded to 64 KiB on every host, so what fits does not depend on the page size.
TEST(heap_size_is_rounded_to_a_fixed_granule) {
  pgx::LoopbackOptions opts;
  opts.heap_bytes = 1000000;  // rounds up to 1,048,576
  RunLoopback(2, opts, [](int, LoopbackControl&) {
    void* all = shmem_malloc(1048576);
    CHECK(all != nullptr);
    shmem_free(all);
    CHECK(shmem_malloc(1048576 + 64) == nullptr);
    CHECK_ERR(PGX_ERR_NOMEM);
  });
}
