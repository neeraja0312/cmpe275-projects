/* OpenSHMEM-compatible subset (D5). Names follow the OpenSHMEM 1.5 specification plus
 * the older atomic names used in the OpenMPI/OSHMEM man pages (fadd, finc, cswap, swap).
 *
 * Deviations from the specification (documented in the report):
 *   - Only the symmetric heap is remotely accessible, not static/global data.
 *   - A blocking put returns after the target has applied it (stronger than the spec).
 *   - shmem_init takes no launcher: rank and peers come from the environment (D6).
 *   - Errors abort by default (like the spec) or are returned via pgx_errno() (see pgx.h).
 *   - shmem_init after shmem_finalize is allowed (a service may restart its PE). Call both from one thread. */
#ifndef PGASNET_SHMEM_H
#define PGASNET_SHMEM_H

#include <stddef.h>

#include "pgasnet/pgx.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Comparison constants for wait_until. */
enum { SHMEM_CMP_EQ = 1, SHMEM_CMP_NE, SHMEM_CMP_GT, SHMEM_CMP_LE, SHMEM_CMP_LT, SHMEM_CMP_GE };

/* Setup. Configuration comes from the environment:
 *   PGASNET_PEERS=<file of "rank host:port" lines>   PGASNET_RANK=<n>
 *   SHMEM_SYMMETRIC_SIZE=<bytes>   PGASNET_TIMEOUT_MS=<ms, 0 = no deadline>
 * Without PGASNET_PEERS the process is a single PE.
 * Barriers and wait_until give up after the deadline (default 30 s), so a wait that is legitimately
 * longer needs PGASNET_TIMEOUT_MS=0. In the default abort mode, a timeout aborts the process.
 * Put/get/atomics/RPC deadlines are enforced by the transport. */
void shmem_init(void);
void shmem_finalize(void);          /* implies a barrier */
int shmem_my_pe(void);              /* -1 if not initialized */
int shmem_n_pes(void);              /* -1 if not initialized */
int shmem_pe_accessible(int pe);
int shmem_addr_accessible(const void* addr, int pe);

/* Symmetric heap. Collective: all PEs call in the same order with the same sizes.
 * Each call ends with a barrier (as in the OpenSHMEM man pages). Blocks are 64-byte
 * aligned. A size of 0 returns a minimum-size block. On failure (heap exhausted, size overflow)
 * shmem_malloc/calloc return NULL in RETURN error mode and abort in the default mode.
 * Passing different sizes on different PEs is undefined, as in the spec, and not detected.
 * The heap size is rounded up to 64 KiB on every host. */
void* shmem_malloc(size_t size);
void* shmem_calloc(size_t count, size_t size);
void shmem_free(void* ptr);

/* Byte-wise one-sided data movement. dest (put) and src (get) are symmetric
 * addresses in the heap, interpreted on the remote PE. */
void shmem_putmem(void* dest, const void* src, size_t nbytes, int pe);
void shmem_putmem_nbi(void* dest, const void* src, size_t nbytes, int pe);  /* complete with quiet */
void shmem_getmem(void* dest, const void* src, size_t nbytes, int pe);

/* Ordering and synchronization.
 * fence: puts to the same PE are applied in issue order (guaranteed by every transport),
 * so it never waits. quiet: all earlier puts are applied at their targets.
 * barrier_all = quiet + barrier. sync_all = barrier without quiet. */
void shmem_fence(void);
void shmem_quiet(void);
void shmem_barrier_all(void);
void shmem_sync_all(void);

/* Typed variants, generated from one list (D21). X(C type, name used in the function name). */
#define SHMEM_FOREACH_TYPE(X) X(long, long) X(int, int) X(long long, longlong)

#define SHMEM_DECLARE_TYPE(T, N)                                                   \
  void shmem_##N##_put(T* dest, const T* src, size_t nelems, int pe);              \
  void shmem_##N##_put_nbi(T* dest, const T* src, size_t nelems, int pe);          \
  void shmem_##N##_get(T* dest, const T* src, size_t nelems, int pe);              \
  void shmem_##N##_p(T* dest, T value, int pe);                                    \
  T shmem_##N##_g(const T* src, int pe);                                           \
  T shmem_##N##_atomic_fetch(const T* src, int pe);                                \
  void shmem_##N##_atomic_set(T* dest, T value, int pe);                           \
  T shmem_##N##_atomic_fetch_add(T* dest, T value, int pe);                        \
  T shmem_##N##_atomic_compare_swap(T* dest, T cond, T value, int pe);             \
  T shmem_##N##_fadd(T* dest, T value, int pe);                                    \
  T shmem_##N##_finc(T* dest, int pe);                                             \
  T shmem_##N##_cswap(T* dest, T cond, T value, int pe);                           \
  T shmem_##N##_swap(T* dest, T value, int pe);                                    \
  void shmem_##N##_wait_until(volatile T* ivar, int cmp, T cmp_value);

SHMEM_FOREACH_TYPE(SHMEM_DECLARE_TYPE)

#ifdef __cplusplus
}
#endif
#endif
