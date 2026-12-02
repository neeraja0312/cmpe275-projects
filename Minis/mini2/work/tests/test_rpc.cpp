// Remote procedures: registration, local and remote calls, every error path.
#include <cstring>

#include "pgasnet/loopback.h"
#include "shmem.h"
#include "test_util.h"

using pgx::LoopbackControl;
using pgx::RunLoopback;

namespace {

enum : uint32_t { kSum = 1, kWhoAmI = 2, kFail = 3, kEcho = 4, kAddToCounter = 5 };

int Sum(void*, const void* in, size_t in_len, void* out, size_t out_cap, size_t* out_len) {
  const long* v = static_cast<const long*>(in);
  long s = 0;
  for (size_t i = 0; i < in_len / sizeof(long); ++i) s += v[i];
  if (out_cap >= sizeof s) std::memcpy(out, &s, sizeof s);
  *out_len = sizeof s;
  return 0;
}

int WhoAmI(void*, const void*, size_t, void* out, size_t out_cap, size_t* out_len) {
  const int me = shmem_my_pe();  // the handler runs as the target PE
  if (out_cap >= sizeof me) std::memcpy(out, &me, sizeof me);
  *out_len = sizeof me;
  return 0;
}

int Fail(void*, const void*, size_t, void*, size_t, size_t* out_len) {
  *out_len = 0;
  return 17;
}

// Reports the full input length even if it does not fit, like snprintf.
int Echo(void*, const void* in, size_t in_len, void* out, size_t out_cap, size_t* out_len) {
  std::memcpy(out, in, in_len < out_cap ? in_len : out_cap);
  *out_len = in_len;
  return 0;
}

// Works on the target's own heap through the one-sided API, using the context pointer.
int AddToCounter(void* ctx, const void* in, size_t, void* out, size_t, size_t* out_len) {
  long add;
  std::memcpy(&add, in, sizeof add);
  const long old = shmem_long_atomic_fetch_add(static_cast<long*>(ctx), add, shmem_my_pe());
  std::memcpy(out, &old, sizeof old);
  *out_len = sizeof old;
  return 0;
}

}  // namespace

TEST(rpc_local_and_remote_calls) {
  RunLoopback(3, {}, [](int pe, LoopbackControl&) {
    CHECK(pgx_register_handler(kSum, Sum, nullptr) == PGX_OK);
    CHECK(pgx_register_handler(kWhoAmI, WhoAmI, nullptr) == PGX_OK);
    shmem_barrier_all();  // every handler is registered before anyone calls
    long in[100];
    for (int i = 0; i < 100; ++i) in[i] = i;
    for (int target = 0; target < 3; ++target) {  // includes our own PE, which runs locally
      long sum = 0;
      size_t len = 0;
      CHECK(pgx_call(target, kSum, in, sizeof in, &sum, sizeof sum, &len) == PGX_OK);
      CHECK(sum == 4950 && len == sizeof sum);
      int who = -1;
      CHECK(pgx_call(target, kWhoAmI, nullptr, 0, &who, sizeof who, nullptr) == PGX_OK);  // out_len may be NULL
      CHECK(who == target);
    }
    (void)pe;
  });
}

TEST(rpc_errors) {
  RunLoopback(2, {}, [](int pe, LoopbackControl&) {
    CHECK(pgx_register_handler(kFail, Fail, nullptr) == PGX_OK);
    CHECK(pgx_register_handler(kEcho, Echo, nullptr) == PGX_OK);
    CHECK(pgx_register_handler(9, nullptr, nullptr) == PGX_ERR_ARG);
    shmem_barrier_all();
    const int other = 1 - pe;
    char in[64] = "0123456789", out[64];
    size_t len = 99;
    CHECK(pgx_call(other, 77, in, 4, out, sizeof out, &len) == PGX_ERR_NO_HANDLER);
    CHECK(len == 0);
    CHECK(pgx_call(other, kFail, in, 4, out, sizeof out, &len) == PGX_ERR_HANDLER);
    CHECK(pgx_call(other, kEcho, in, 11, out, 4, &len) == PGX_ERR_TRUNCATED);  // 11 B result, 4 B buffer
    CHECK(len == 11);                                                          // tells the caller what it needs
    CHECK(pgx_call(other, kEcho, in, 11, out, sizeof out, &len) == PGX_OK);
    CHECK(len == 11 && std::memcmp(out, in, 11) == 0);
    CHECK(pgx_call(2, kEcho, in, 4, out, sizeof out, &len) == PGX_ERR_PE);
    CHECK(pgx_call(-1, kEcho, in, 4, out, sizeof out, &len) == PGX_ERR_PE);
    CHECK_ERR(PGX_ERR_PE);
  });
}

TEST(rpc_handler_can_use_one_sided_api_on_its_own_heap) {
  RunLoopback(3, {}, [](int pe, LoopbackControl&) {
    long* counter = static_cast<long*>(shmem_malloc(sizeof(long)));
    CHECK(pgx_register_handler(kAddToCounter, AddToCounter, counter) == PGX_OK);  // ctx = this PE's counter
    shmem_barrier_all();
    for (int i = 0; i < 100; ++i) {
      long add = 1, old = 0;
      CHECK(pgx_call(0, kAddToCounter, &add, sizeof add, &old, sizeof old, nullptr) == PGX_OK);
    }
    shmem_barrier_all();
    CHECK(shmem_long_g(counter, 0) == 300);  // all PEs' calls ran on PE 0's counter
    (void)pe;
  });
}

TEST(rpc_not_available_before_init) {
  CHECK(pgx_register_handler(1, Sum, nullptr) == PGX_ERR_NOT_INIT);
  CHECK(pgx_call(0, 1, nullptr, 0, nullptr, 0, nullptr) == PGX_ERR_NOT_INIT);
}

// Functions that return an error code never abort, even in the default abort mode (D10).
TEST(rpc_and_seqlock_errors_never_abort) {
  RunLoopback(1, {}, [](int, LoopbackControl&) {
    pgx_set_error_mode(PGX_ERRMODE_ABORT);
    CHECK(pgx_call(0, 99, nullptr, 0, nullptr, 0, nullptr) == PGX_ERR_NO_HANDLER);
    CHECK(pgx_register_handler(1, nullptr, nullptr) == PGX_ERR_ARG);
    int on_stack = 0;
    long buf[2];
    CHECK(pgx_seq_read(0, &on_stack, buf, sizeof buf) == PGX_ERR_BOUNDS);
    CHECK_ERR(PGX_ERR_BOUNDS);
    pgx_set_error_mode(PGX_ERRMODE_RETURN);
  });
}
