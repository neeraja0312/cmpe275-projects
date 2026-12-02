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

/* Error mode (D10). It applies to the void and value-returning shmem_* calls.
 * ABORT (default) mimics OpenSHMEM: print and abort().
 * RETURN is for services: the failing call returns and pgx_errno() holds the code.
 * Functions that return a pgx_err (pgx_register_handler, pgx_call, pgx_seq_*) never abort in either
 * mode: they return the code and also leave it in pgx_errno(). */
typedef enum { PGX_ERRMODE_ABORT = 0, PGX_ERRMODE_RETURN = 1 } pgx_errmode;

void pgx_set_error_mode(pgx_errmode mode);
pgx_err pgx_errno(void);              /* outcome of this thread's most recent pgasnet call (PGX_OK if it succeeded) */
const char* pgx_strerror(int err);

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

/* Coherent reads (D12). A versioned block lets many PEs read a region that other PEs update and always
 * get a consistent snapshot, with no lock and no involvement of the owner's application.
 * Layout: a 64-byte header (it holds the version) followed by the payload. Allocate it zeroed:
 *     void* block = shmem_calloc(1, PGX_SEQ_HEADER + payload_bytes);
 * `block` is a pointer into the local heap that names the same block on `pe`, as for put/get.
 * Writers take turns (compare-and-swap on the version), so several may write; readers retry while a
 * write is in progress. Both give up with PGX_ERR_TIMEOUT if a writer died halfway. */
#define PGX_SEQ_HEADER 64

pgx_err pgx_seq_write(int pe, void* block, const void* data, size_t n);
pgx_err pgx_seq_read(int pe, void* block, void* out, size_t n);

/* Validated cache: `out` keeps the last snapshot, and a read first fetches only the 8-byte version.
 * If it is unchanged, *hit = 1 and `out` is returned as it was (the caller must not modify it between
 * calls). Otherwise the block is re-read. Start with PGX_SEQ_CACHE_INIT. hit may be NULL. */
typedef struct { int64_t version; } pgx_seq_cache;
#define PGX_SEQ_CACHE_INIT { -1 }
pgx_err pgx_seq_read_cached(int pe, void* block, pgx_seq_cache* cache, void* out, size_t n, int* hit);

/* Stage tracing (D20). Active only when built with -DPGASNET_TRACE=ON;
 * otherwise reset is a no-op and dump returns -1. Not safe to call while
 * other threads are issuing operations. Returns 0 on success. */
void pgx_trace_reset(void);
int pgx_trace_dump(const char* csv_path);

#ifdef __cplusplus
}
#endif
#endif
