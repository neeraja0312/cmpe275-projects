/* pgasnet extensions (the "pgx_" prefix): error handling, remote procedures, tracing.
 * The OpenSHMEM-compatible API is in shmem.h. */
#ifndef PGASNET_PGX_H
#define PGASNET_PGX_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
  PGX_OK = 0,
  PGX_ERR_NOT_INIT,     /* API used before shmem_init or after shmem_finalize */
  PGX_ERR_ARG,          /* bad argument: null handler, bad comparison constant, double init, bad free */
  PGX_ERR_PE,           /* PE index out of range */
  PGX_ERR_BOUNDS,       /* address or length outside the symmetric heap */
  PGX_ERR_ALIGN,        /* misaligned atomic or wait_until target */
  PGX_ERR_NOMEM,        /* symmetric heap exhausted */
  PGX_ERR_UNREACHABLE,  /* peer dead or connection lost */
  PGX_ERR_TIMEOUT,      /* blocking operation exceeded the deadline */
  PGX_ERR_NO_HANDLER,   /* remote procedure id not registered on the target */
  PGX_ERR_HANDLER,      /* remote procedure returned non-zero */
  PGX_ERR_TRUNCATED,    /* remote procedure output larger than the caller's buffer */
  PGX_ERR_PROTO         /* version, architecture or heap-size mismatch with a peer */
} pgx_err;

/* Error mode (D10). ABORT (default) mimics OpenSHMEM: print and abort().
 * RETURN is for services: the failing call returns and pgx_errno() holds the code. */
typedef enum { PGX_ERRMODE_ABORT = 0, PGX_ERRMODE_RETURN = 1 } pgx_errmode;

void pgx_set_error_mode(pgx_errmode mode);
pgx_err pgx_errno(void);              /* outcome of this thread's most recent pgasnet call */
const char* pgx_strerror(pgx_err err);

/* Remote procedures (D11). A handler runs on the target PE's library threads.
 * It writes at most out_cap bytes to out and sets *out_len to the length it
 * wants to return (like snprintf: a larger value reports truncation).
 * Return 0 on success, non-zero to fail the call.
 * Register handlers on every PE before the first barrier that precedes calls. */
typedef int (*pgx_handler_fn)(void* ctx, const void* in, size_t in_len,
                              void* out, size_t out_cap, size_t* out_len);

pgx_err pgx_register_handler(uint32_t id, pgx_handler_fn fn, void* ctx);
/* out_len may be NULL. Calling your own PE runs the handler locally. */
pgx_err pgx_call(int pe, uint32_t id, const void* in, size_t in_len,
                 void* out, size_t out_cap, size_t* out_len);

/* Stage tracing (D20). Active only when built with -DPGASNET_TRACE=ON;
 * otherwise reset is a no-op and dump returns -1. Not safe to call while
 * other threads are issuing operations. Returns 0 on success. */
void pgx_trace_reset(void);
int pgx_trace_dump(const char* csv_path);

#ifdef __cplusplus
}
#endif
#endif
