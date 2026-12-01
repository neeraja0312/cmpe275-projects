// Public C API: thin wrappers over Runtime. All error handling lives in Report()/With().
#include <atomic>
#include <cstdio>
#include <cstdlib>

#include "runtime.h"
#include "shmem.h"

using pgx::AtomicOp;
using pgx::Runtime;

namespace {

std::atomic<int> g_mode{PGX_ERRMODE_ABORT};
thread_local pgx_err t_err = PGX_OK;

// Records the outcome of this call; aborts on failure in the default (spec-like) mode.
pgx_err Report(pgx_err e, const char* fn) {
  t_err = e;
  if (__builtin_expect(e != PGX_OK, 0) && g_mode.load(std::memory_order_relaxed) == PGX_ERRMODE_ABORT) {
    std::fprintf(stderr, "pgasnet: %s failed: %s\n", fn, pgx_strerror(e));
    std::abort();
  }
  return e;
}

// Runs f(runtime) if initialized, then reports its result.
template <class F>
pgx_err With(const char* fn, F&& f) {
  Runtime* rt = pgx::Current();
  return Report(rt ? f(*rt) : PGX_ERR_NOT_INIT, fn);
}

void PutBytes(void* dest, const void* src, size_t n, int pe, bool blocking, const char* fn) {
  With(fn, [&](Runtime& r) { return r.Put(pe, dest, src, n, blocking); });
}

void PutElems(void* dest, const void* src, size_t nelems, size_t esize, int pe, bool blocking, const char* fn) {
  size_t n;
  if (__builtin_mul_overflow(nelems, esize, &n)) Report(PGX_ERR_ARG, fn);
  else PutBytes(dest, src, n, pe, blocking, fn);
}

void GetBytes(void* dst, const void* src, size_t n, int pe, const char* fn) {
  With(fn, [&](Runtime& r) { return r.Get(pe, dst, src, n); });
}

void GetElems(void* dst, const void* src, size_t nelems, size_t esize, int pe, const char* fn) {
  size_t n;
  if (__builtin_mul_overflow(nelems, esize, &n)) Report(PGX_ERR_ARG, fn);
  else GetBytes(dst, src, n, pe, fn);
}

// Returns the old value (0 if the operation failed).
int64_t Amo(AtomicOp op, void* addr, uint32_t width, int64_t a, int64_t b, int pe, const char* fn) {
  int64_t old = 0;
  With(fn, [&](Runtime& r) { return r.Atomic(pe, op, addr, width, a, b, &old); });
  return old;
}

}  // namespace

// ---------------------------------------------------------------------------------------------
// Errors, remote procedures
// ---------------------------------------------------------------------------------------------

extern "C" {

void pgx_set_error_mode(pgx_errmode mode) { g_mode.store(mode, std::memory_order_relaxed); }
pgx_err pgx_errno(void) { return t_err; }

const char* pgx_strerror(pgx_err e) {
  static const char* const kMsg[] = {
      "ok",
      "not initialized",
      "invalid argument",
      "PE index out of range",
      "address or length outside the symmetric heap",
      "misaligned address",
      "symmetric heap exhausted",
      "peer unreachable",
      "operation timed out",
      "remote procedure not registered",
      "remote procedure failed",
      "remote procedure output truncated",
      "protocol mismatch with peer",
  };
  return static_cast<unsigned>(e) < sizeof kMsg / sizeof kMsg[0] ? kMsg[e] : "unknown error";
}

pgx_err pgx_register_handler(uint32_t id, pgx_handler_fn fn, void* ctx) {
  return With(__func__, [&](Runtime& r) { return r.RegisterHandler(id, fn, ctx); });
}

pgx_err pgx_call(int pe, uint32_t id, const void* in, size_t in_len, void* out, size_t out_cap,
                 size_t* out_len) {
  return With(__func__, [&](Runtime& r) { return r.Call(pe, id, in, in_len, out, out_cap, out_len); });
}

// ---------------------------------------------------------------------------------------------
// Setup and queries
// ---------------------------------------------------------------------------------------------

void shmem_init(void) {
  if (pgx::Current()) {
    Report(PGX_ERR_ARG, __func__);  // second init
    return;
  }
  pgx_err e = PGX_OK;
  const pgx::Config cfg = pgx::ConfigFromEnv(&e);
  if (e != PGX_OK) {
    Report(e, __func__);
    return;
  }
  std::unique_ptr<Runtime> rt = Runtime::Create(cfg, &e);
  if (!rt) {
    Report(e, __func__);
    return;
  }
  if (cfg.npes > 1) {  // a single PE never talks to anyone
    std::unique_ptr<pgx::Transport> tr = pgx::MakeTransport(cfg, rt.get(), &e);
    if (!tr) {
      Report(e != PGX_OK ? e : PGX_ERR_UNREACHABLE, __func__);
      return;
    }
    rt->SetTransport(std::move(tr));
  }
  pgx::SetGlobal(rt.release());
  Report(PGX_OK, __func__);
}

void shmem_finalize(void) {
  Runtime* rt = pgx::Current();
  if (!rt) {
    Report(PGX_ERR_NOT_INIT, __func__);
    return;
  }
  const pgx_err e = rt->Finalize();
  if (pgx::TakeGlobal(rt)) delete rt;  // created by shmem_init
  else pgx::Bind(nullptr);             // loopback PE: its owner frees it
  Report(e, __func__);
}

int shmem_my_pe(void) {
  Runtime* rt = pgx::Current();
  if (!rt) return Report(PGX_ERR_NOT_INIT, __func__), -1;
  return rt->rank();
}

int shmem_n_pes(void) {
  Runtime* rt = pgx::Current();
  if (!rt) return Report(PGX_ERR_NOT_INIT, __func__), -1;
  return rt->npes();
}

int shmem_pe_accessible(int pe) {
  Runtime* rt = pgx::Current();
  if (!rt) return Report(PGX_ERR_NOT_INIT, __func__), 0;
  return rt->PeAccessible(pe);
}

int shmem_addr_accessible(const void* addr, int pe) {
  Runtime* rt = pgx::Current();
  if (!rt) return Report(PGX_ERR_NOT_INIT, __func__), 0;
  return rt->AddrAccessible(addr, pe);
}

// ---------------------------------------------------------------------------------------------
// Symmetric heap
// ---------------------------------------------------------------------------------------------

static void* HeapAlloc(size_t count, size_t size, bool zero, const char* fn) {
  Runtime* rt = pgx::Current();
  if (!rt) return Report(PGX_ERR_NOT_INIT, fn), nullptr;
  size_t n;
  pgx_err e = PGX_OK;
  void* p = nullptr;
  if (__builtin_mul_overflow(count, size, &n)) e = PGX_ERR_NOMEM;
  else p = rt->Malloc(n, zero, &e);
  Report(e, fn);
  return e == PGX_OK ? p : nullptr;
}

void* shmem_malloc(size_t size) { return HeapAlloc(1, size, false, __func__); }
void* shmem_calloc(size_t count, size_t size) { return HeapAlloc(count, size, true, __func__); }
void shmem_free(void* ptr) {
  With(__func__, [&](Runtime& r) { return r.Free(ptr); });
}

// ---------------------------------------------------------------------------------------------
// Untyped data movement and synchronization
// ---------------------------------------------------------------------------------------------

void shmem_putmem(void* dest, const void* src, size_t nbytes, int pe) {
  PutBytes(dest, src, nbytes, pe, true, __func__);
}
void shmem_putmem_nbi(void* dest, const void* src, size_t nbytes, int pe) {
  PutBytes(dest, src, nbytes, pe, false, __func__);
}
void shmem_getmem(void* dest, const void* src, size_t nbytes, int pe) {
  GetBytes(dest, src, nbytes, pe, __func__);
}

// Puts to one PE are applied in issue order by every transport, so a fence has nothing to wait for.
void shmem_fence(void) {
  With(__func__, [](Runtime&) { return PGX_OK; });
}
void shmem_quiet(void) {
  With(__func__, [](Runtime& r) { return r.Quiet(); });
}
void shmem_barrier_all(void) {
  With(__func__, [](Runtime& r) { return r.Barrier(true); });
}
void shmem_sync_all(void) {
  With(__func__, [](Runtime& r) { return r.Barrier(false); });
}

}  // extern "C"

// ---------------------------------------------------------------------------------------------
// Typed variants: one definition, expanded for every type in SHMEM_FOREACH_TYPE.
// ---------------------------------------------------------------------------------------------

#define SHMEM_DEFINE_TYPE(T, N)                                                                      \
  extern "C" {                                                                                       \
  void shmem_##N##_put(T* dest, const T* src, size_t nelems, int pe) {                               \
    PutElems(dest, src, nelems, sizeof(T), pe, true, __func__);                                      \
  }                                                                                                  \
  void shmem_##N##_put_nbi(T* dest, const T* src, size_t nelems, int pe) {                           \
    PutElems(dest, src, nelems, sizeof(T), pe, false, __func__);                                     \
  }                                                                                                  \
  void shmem_##N##_get(T* dest, const T* src, size_t nelems, int pe) {                               \
    GetElems(dest, src, nelems, sizeof(T), pe, __func__);                                            \
  }                                                                                                  \
  void shmem_##N##_p(T* dest, T value, int pe) { PutBytes(dest, &value, sizeof(T), pe, true, __func__); } \
  T shmem_##N##_g(const T* src, int pe) {                                                            \
    T v{};                                                                                           \
    GetBytes(&v, src, sizeof(T), pe, __func__);                                                      \
    return v;                                                                                        \
  }                                                                                                  \
  T shmem_##N##_atomic_fetch(const T* src, int pe) {                                                 \
    return static_cast<T>(Amo(AtomicOp::Fetch, const_cast<T*>(src), sizeof(T), 0, 0, pe, __func__)); \
  }                                                                                                  \
  void shmem_##N##_atomic_set(T* dest, T value, int pe) {                                            \
    Amo(AtomicOp::Swap, dest, sizeof(T), value, 0, pe, __func__);                                    \
  }                                                                                                  \
  T shmem_##N##_atomic_fetch_add(T* dest, T value, int pe) {                                         \
    return static_cast<T>(Amo(AtomicOp::FetchAdd, dest, sizeof(T), value, 0, pe, __func__));         \
  }                                                                                                  \
  T shmem_##N##_atomic_compare_swap(T* dest, T cond, T value, int pe) {                              \
    return static_cast<T>(Amo(AtomicOp::CompareSwap, dest, sizeof(T), cond, value, pe, __func__));   \
  }                                                                                                  \
  /* Older names, as used in the OpenMPI/OSHMEM man pages. */                                        \
  T shmem_##N##_fadd(T* dest, T value, int pe) {                                                     \
    return static_cast<T>(Amo(AtomicOp::FetchAdd, dest, sizeof(T), value, 0, pe, __func__));         \
  }                                                                                                  \
  T shmem_##N##_finc(T* dest, int pe) {                                                              \
    return static_cast<T>(Amo(AtomicOp::FetchAdd, dest, sizeof(T), 1, 0, pe, __func__));             \
  }                                                                                                  \
  T shmem_##N##_cswap(T* dest, T cond, T value, int pe) {                                            \
    return static_cast<T>(Amo(AtomicOp::CompareSwap, dest, sizeof(T), cond, value, pe, __func__));   \
  }                                                                                                  \
  T shmem_##N##_swap(T* dest, T value, int pe) {                                                     \
    return static_cast<T>(Amo(AtomicOp::Swap, dest, sizeof(T), value, 0, pe, __func__));             \
  }                                                                                                  \
  void shmem_##N##_wait_until(T* ivar, int cmp, T cmp_value) {                                       \
    With(__func__, [&](Runtime& r) { return r.WaitUntil(ivar, sizeof(T), cmp, cmp_value); });        \
  }                                                                                                  \
  }

SHMEM_FOREACH_TYPE(SHMEM_DEFINE_TYPE)
