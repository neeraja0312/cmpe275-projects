// put / get / atomics across PEs, local fast path, typed variants, argument checking.
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <thread>
#include <vector>

#include "pgasnet/loopback.h"
#include "shmem.h"
#include "test_util.h"

using pgx::LoopbackControl;
using pgx::RunLoopback;

TEST(ops_put_get_every_pair_and_size) {
  RunLoopback(3, {}, [](int pe, LoopbackControl&) {
    const size_t kSizes[] = {1, 3, 4, 7, 8, 9, 64, 1000, 65536};
    char* buf = static_cast<char*>(shmem_malloc(65536 * 3));  // one region per source PE
    shmem_barrier_all();
    for (size_t n : kSizes) {
      std::vector<char> out(n), in(n);
      for (int dst = 0; dst < 3; ++dst) {
        for (size_t i = 0; i < n; ++i) out[i] = static_cast<char>(pe * 31 + i * 7 + n);
        shmem_putmem(buf + pe * 65536, out.data(), n, dst);  // my slot on PE dst
        shmem_getmem(in.data(), buf + pe * 65536, n, dst);   // read it back from dst
        CHECK(std::memcmp(in.data(), out.data(), n) == 0);
      }
    }
    shmem_barrier_all();
    shmem_free(buf);
  });
}

TEST(ops_typed_variants_and_nbi) {
  RunLoopback(2, {}, [](int pe, LoopbackControl&) {
    long* l = static_cast<long*>(shmem_malloc(16 * sizeof(long)));
    int* i = static_cast<int*>(shmem_malloc(16 * sizeof(int)));
    long long* ll = static_cast<long long*>(shmem_malloc(16 * sizeof(long long)));
    shmem_barrier_all();
    long ls[16];
    int is[16];
    long long lls[16];
    for (int k = 0; k < 16; ++k) ls[k] = k * 1000L + pe, is[k] = k * 10 + pe, lls[k] = k * 100000LL + pe;
    shmem_long_put(l, ls, 16, 1 - pe);
    shmem_int_put_nbi(i, is, 16, 1 - pe);
    shmem_longlong_put(ll, lls, 16, 1 - pe);
    shmem_quiet();
    shmem_barrier_all();
    for (int k = 0; k < 16; ++k) {
      CHECK(l[k] == k * 1000L + (1 - pe));
      CHECK(i[k] == k * 10 + (1 - pe));
      CHECK(ll[k] == k * 100000LL + (1 - pe));
    }
    long back[16];
    shmem_long_get(back, l, 16, 1 - pe);  // what the other PE holds: my own values
    for (int k = 0; k < 16; ++k) CHECK(back[k] == k * 1000L + pe);
    CHECK(shmem_int_g(&i[5], 1 - pe) == 5 * 10 + pe);
    shmem_barrier_all();  // the other PE is done reading ll before we overwrite it
    shmem_longlong_p(&ll[2], -7, 1 - pe);
    shmem_barrier_all();
    CHECK(ll[2] == -7);
  });
}

TEST(ops_local_fast_path_matches_remote_semantics) {
  RunLoopback(2, {}, [](int pe, LoopbackControl&) {
    long* x = static_cast<long*>(shmem_malloc(4 * sizeof(long)));
    long src[4] = {1, 2, 3, 4}, dst[4] = {};
    shmem_long_put(x, src, 4, pe);
    shmem_long_get(dst, x, 4, pe);
    CHECK(std::memcmp(src, dst, sizeof src) == 0);
    CHECK(shmem_long_atomic_fetch_add(&x[0], 10, pe) == 1 && x[0] == 11);
    CHECK(shmem_long_atomic_compare_swap(&x[1], 2, 20, pe) == 2 && x[1] == 20);
    CHECK(shmem_long_atomic_compare_swap(&x[1], 2, 99, pe) == 20 && x[1] == 20);  // failed swap keeps the value
  });
}

TEST(ops_atomic_counter_under_contention) {
  constexpr int kPes = 4, kIters = 5000;
  RunLoopback(kPes, {}, [](int pe, LoopbackControl&) {
    long* ctr = static_cast<long*>(shmem_malloc(sizeof(long)));
    shmem_barrier_all();
    long last = -1;
    bool increasing = true;
    for (int i = 0; i < kIters; ++i) {
      const long old = shmem_long_atomic_fetch_add(ctr, 1, 0);
      increasing = increasing && old > last;  // every PE sees strictly growing values
      last = old;
    }
    CHECK(increasing);
    shmem_barrier_all();
    CHECK(shmem_long_atomic_fetch(ctr, 0) == kPes * kIters);  // no lost updates
    if (pe == 0) CHECK(*ctr == kPes * kIters);
  });
}

TEST(ops_cas_lock_gives_mutual_exclusion) {
  constexpr int kPes = 4, kIters = 500;
  RunLoopback(kPes, {}, [](int pe, LoopbackControl&) {
    long* lock = static_cast<long*>(shmem_malloc(sizeof(long)));
    long* shared = static_cast<long*>(shmem_malloc(sizeof(long)));
    shmem_barrier_all();
    for (int i = 0; i < kIters; ++i) {
      while (shmem_long_atomic_compare_swap(lock, 0, pe + 1, 0) != 0) std::this_thread::yield();
      shmem_long_p(shared, shmem_long_g(shared, 0) + 1, 0);  // plain read-modify-write, protected by the lock
      CHECK(shmem_long_atomic_fetch(lock, 0) == pe + 1);     // nobody else took it meanwhile
      shmem_long_atomic_set(lock, 0, 0);
    }
    shmem_barrier_all();
    CHECK(shmem_long_g(shared, 0) == kPes * kIters);
  });
}

TEST(ops_int_atomics_and_legacy_names) {
  RunLoopback(2, {}, [](int pe, LoopbackControl&) {
    int* x = static_cast<int*>(shmem_malloc(sizeof(int)));
    long* y = static_cast<long*>(shmem_malloc(sizeof(long)));
    shmem_barrier_all();
    if (pe == 1) {
      CHECK(shmem_int_atomic_fetch_add(x, 5, 0) == 0);
      CHECK(shmem_int_fadd(x, 5, 0) == 5);
      CHECK(shmem_int_finc(x, 0) == 10);
      CHECK(shmem_int_cswap(x, 11, -3, 0) == 11);  // negative values survive the 4-byte round trip
      CHECK(shmem_int_swap(x, 42, 0) == -3);
      CHECK(shmem_long_swap(y, 9, 0) == 0);
      CHECK(shmem_long_cswap(y, 9, 10, 0) == 9);
      CHECK(shmem_long_finc(y, 0) == 10);
    }
    shmem_barrier_all();
    if (pe == 0) CHECK(*x == 42 && *y == 11);
  });
}

TEST(ops_argument_errors) {
  RunLoopback(2, {}, [](int pe, LoopbackControl&) {
    long* x = static_cast<long*>(shmem_malloc(8 * sizeof(long)));
    long local[8] = {};
    CHECK_ERR(PGX_OK);

    shmem_long_put(x, local, 1, 2);  // no PE 2
    CHECK_ERR(PGX_ERR_PE);
    shmem_long_put(x, local, 1, -1);
    CHECK_ERR(PGX_ERR_PE);
    shmem_long_get(local, x, 1, 2);
    CHECK_ERR(PGX_ERR_PE);

    shmem_long_put(x + 8, local, 1, 1 - pe);  // starts exactly at the end of my block, still in heap
    CHECK_ERR(PGX_OK);
    shmem_long_put(local, local, 1, 1 - pe);  // destination is on the stack, not in the heap
    CHECK_ERR(PGX_ERR_BOUNDS);
    shmem_long_get(local, local, 1, 1 - pe);  // source is on the stack
    CHECK_ERR(PGX_ERR_BOUNDS);
    shmem_putmem(x, local, size_t{1} << 40, 1 - pe);  // far larger than the heap
    CHECK_ERR(PGX_ERR_BOUNDS);
    shmem_long_put(x, nullptr, 1, 1 - pe);
    CHECK_ERR(PGX_ERR_ARG);
    shmem_long_put(x, local, SIZE_MAX / 4, 1 - pe);  // element count overflows
    CHECK_ERR(PGX_ERR_ARG);
    shmem_putmem(x, local, 0, 1 - pe);  // zero length is a no-op
    CHECK_ERR(PGX_OK);

    shmem_long_atomic_fetch_add(reinterpret_cast<long*>(reinterpret_cast<char*>(x) + 4), 1, 1 - pe);
    CHECK_ERR(PGX_ERR_ALIGN);
    shmem_long_atomic_fetch_add(local, 1, 0);  // not in the heap
    CHECK_ERR(PGX_ERR_BOUNDS);
    shmem_long_atomic_fetch_add(x, 1, 7);
    CHECK_ERR(PGX_ERR_PE);
  });
}

TEST(ops_use_before_init_and_double_init) {
  long v = 0;
  shmem_long_p(&v, 1, 0);  // no runtime on this thread
  CHECK_ERR(PGX_ERR_NOT_INIT);
  CHECK(shmem_my_pe() == -1);
  CHECK_ERR(PGX_ERR_NOT_INIT);
  CHECK(shmem_malloc(8) == nullptr);
  CHECK_ERR(PGX_ERR_NOT_INIT);
  pgx::RunLoopback(1, {}, [](int, LoopbackControl&) {
    shmem_init();  // already initialized (a PE is bound to this thread)
    CHECK_ERR(PGX_ERR_ARG);
    shmem_finalize();  // clean shutdown, then the PE is gone
    CHECK_ERR(PGX_OK);
    CHECK(shmem_my_pe() == -1);
    CHECK_ERR(PGX_ERR_NOT_INIT);
  });
}

TEST(ops_error_strings_cover_every_code) {
  for (int e = PGX_OK; e <= PGX_ERR_PROTO; ++e) CHECK(pgx_strerror(static_cast<pgx_err>(e))[0] != '\0');
}

// Tracing is compiled out by default (dump returns -1). When built with -DPGASNET_TRACE=ON, remote
// operations leave one row each with entry and exit timestamps.
TEST(ops_trace_dump) {
  const char* path = "pgasnet_trace_test.csv";
  pgx_trace_reset();
  RunLoopback(2, {}, [](int pe, LoopbackControl&) {
    long* x = static_cast<long*>(shmem_malloc(sizeof(long)));
    for (int i = 0; i < 10; ++i) shmem_long_p(x, i, 1 - pe);
    shmem_barrier_all();
  });
  if (pgx_trace_dump(path) != 0) return;  // tracing not compiled in
  std::FILE* f = std::fopen(path, "r");
  CHECK(f != nullptr);
  if (!f) return;
  char line[256];
  int rows = 0;
  CHECK(std::fgets(line, sizeof line, f) && std::strncmp(line, "op,pe,bytes", 11) == 0);
  while (std::fgets(line, sizeof line, f)) ++rows;
  std::fclose(f);
  std::remove(path);
  CHECK(rows >= 20);  // at least the 2 x 10 remote puts
}

TEST(ops_local_overlapping_copy_behaves_like_memmove) {
  RunLoopback(1, {}, [](int, LoopbackControl&) {
    char* p = static_cast<char*>(shmem_malloc(256));
    char shadow[256];  // a plain array: GCC mistakes a std::vector here for an empty buffer (-Warray-bounds)
    for (int i = 0; i < 256; ++i) p[i] = shadow[i] = static_cast<char>(i * 7);
    shmem_putmem(p + 8, p, 100, 0);  // source and destination overlap inside the heap
    std::memmove(shadow + 8, shadow, 100);
    CHECK(std::memcmp(p, shadow, 256) == 0);
    shmem_getmem(p, p + 4, 100, 0);  // overlapping the other way
    std::memmove(shadow, shadow + 4, 100);
    CHECK(std::memcmp(p, shadow, 256) == 0);
    CHECK_ERR(PGX_OK);
  });
}

TEST(ops_last_error_is_cleared_by_a_successful_call) {
  RunLoopback(2, {}, [](int pe, LoopbackControl&) {
    long* x = static_cast<long*>(shmem_malloc(sizeof(long)));
    shmem_long_p(x, 1, 9);
    CHECK_ERR(PGX_ERR_PE);
    CHECK(shmem_my_pe() == pe);
    CHECK_ERR(PGX_OK);
    shmem_long_p(x, 1, 9);
    CHECK(shmem_n_pes() == 2);
    CHECK_ERR(PGX_OK);
    shmem_long_p(x, 1, 9);
    CHECK(shmem_pe_accessible(0) == 1);
    CHECK_ERR(PGX_OK);
    shmem_long_p(x, 1, 9);
    CHECK(shmem_addr_accessible(x, 0) == 1);
    CHECK_ERR(PGX_OK);
  });
}

TEST(ops_wait_until_accepts_volatile_flags) {
  RunLoopback(1, {}, [](int, LoopbackControl&) {
    volatile long* v = static_cast<volatile long*>(shmem_malloc(sizeof(long)));
    *v = 3;
    shmem_long_wait_until(v, SHMEM_CMP_EQ, 3);  // compiles with volatile and with plain pointers
    CHECK_ERR(PGX_OK);
  });
}

TEST(ops_strerror_accepts_any_integer) {
  CHECK(std::strcmp(pgx_strerror(999), "unknown error") == 0);
  CHECK(std::strcmp(pgx_strerror(-1), "unknown error") == 0);
}
