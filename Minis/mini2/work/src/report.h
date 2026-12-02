// Error reporting shared by every public entry point (D10).
#ifndef PGASNET_REPORT_H
#define PGASNET_REPORT_H

#include <atomic>
#include <cstdio>
#include <cstdlib>

#include "runtime.h"

namespace pgx {

inline std::atomic<int> g_error_mode{PGX_ERRMODE_ABORT};
inline thread_local pgx_err g_last_error = PGX_OK;

// Records the outcome of this call; aborts on failure in the default (spec-like) mode.
inline pgx_err Report(pgx_err e, const char* fn) {
  g_last_error = e;
  if (__builtin_expect(e != PGX_OK, 0) && g_error_mode.load(std::memory_order_relaxed) == PGX_ERRMODE_ABORT) {
    std::fprintf(stderr, "pgasnet: %s failed: %s\n", fn, pgx_strerror(e));
    std::abort();
  }
  return e;
}

// Runs f(runtime) if initialized, then reports its result.
template <class F>
pgx_err With(const char* fn, F&& f) {
  Runtime* rt = Current();
  return Report(rt ? f(*rt) : PGX_ERR_NOT_INIT, fn);
}

// For functions that hand the error code back to the caller (remote procedures, coherent reads): record
// it but never abort, in any error mode. A service must be able to handle "handler not registered".
template <class F>
pgx_err WithResult(F&& f) {
  Runtime* rt = Current();
  return g_last_error = rt ? f(*rt) : PGX_ERR_NOT_INIT;
}

}  // namespace pgx

#endif
