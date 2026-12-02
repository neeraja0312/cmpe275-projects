// Coherent reads (D12): a seqlock over one-sided operations. The version word is even when the block is
// stable and odd while a writer is inside it. Everything here composes Runtime operations, so it works
// unchanged over every transport and on the local fast path.
#include "backoff.h"
#include "report.h"

namespace pgx {
namespace {

Err FetchVersion(Runtime& r, int pe, void* block, int64_t* v) {
  return r.Atomic(pe, AtomicOp::Fetch, block, 8, 0, 0, v);
}

char* Payload(void* block) { return static_cast<char*>(block) + PGX_SEQ_HEADER; }

Err SeqWrite(Runtime& r, int pe, void* block, const void* data, size_t n) {
  const auto deadline = r.Deadline();
  int64_t v;
  if (Err e = FetchVersion(r, pe, block, &v)) return e;
  for (unsigned i = 0;; ++i) {  // become the writer: even -> odd
    if ((v & 1) == 0) {
      int64_t old;
      if (Err e = r.Atomic(pe, AtomicOp::CompareSwap, block, 8, v, v + 1, &old)) return e;
      if (old == v) break;  // we own it
      v = old;              // someone else got there first
    } else {
      Backoff(i);
      if (Err e = FetchVersion(r, pe, block, &v)) return e;
    }
    if (Runtime::Clock::now() >= deadline) return PGX_ERR_TIMEOUT;
  }
  __atomic_thread_fence(__ATOMIC_RELEASE);  // the odd version must be visible before any payload store
  const Err put = r.Put(pe, Payload(block), data, n, true);  // applied before we move on (blocking put)
  // Always release the block, even if the put failed, so readers are not stuck on an odd version.
  const Err rel = r.Atomic(pe, AtomicOp::FetchAdd, block, 8, 1, 0, nullptr);
  return put ? put : rel;
}

Err SeqRead(Runtime& r, int pe, void* block, void* out, size_t n, int64_t* version) {
  const auto deadline = r.Deadline();
  for (unsigned i = 0;; ++i) {
    int64_t v1;
    if (Err e = FetchVersion(r, pe, block, &v1)) return e;
    if ((v1 & 1) == 0) {
      if (Err e = r.Get(pe, out, Payload(block), n)) return e;
      __atomic_thread_fence(__ATOMIC_ACQUIRE);  // the copy must not be reordered after the second version read
      int64_t v2;
      if (Err e = FetchVersion(r, pe, block, &v2)) return e;
      if (v1 == v2) {
        *version = v1;
        return PGX_OK;
      }
    }
    if (Runtime::Clock::now() >= deadline) return PGX_ERR_TIMEOUT;
    Backoff(i);
  }
}

Err SeqReadCached(Runtime& r, int pe, void* block, pgx_seq_cache* c, void* out, size_t n, int* hit) {
  if (!c) return PGX_ERR_ARG;
  int64_t v;
  if (Err e = FetchVersion(r, pe, block, &v)) return e;
  if ((v & 1) == 0 && v == c->version) {
    if (hit) *hit = 1;
    return PGX_OK;
  }
  if (hit) *hit = 0;
  return SeqRead(r, pe, block, out, n, &c->version);
}

}  // namespace
}  // namespace pgx

extern "C" {

pgx_err pgx_seq_write(int pe, void* block, const void* data, size_t n) {
  return pgx::WithResult([&](pgx::Runtime& r) { return pgx::SeqWrite(r, pe, block, data, n); });
}

pgx_err pgx_seq_read(int pe, void* block, void* out, size_t n) {
  int64_t unused;
  return pgx::WithResult([&](pgx::Runtime& r) { return pgx::SeqRead(r, pe, block, out, n, &unused); });
}

pgx_err pgx_seq_read_cached(int pe, void* block, pgx_seq_cache* cache, void* out, size_t n, int* hit) {
  return pgx::WithResult([&](pgx::Runtime& r) { return pgx::SeqReadCached(r, pe, block, cache, out, n, hit); });
}

}  // extern "C"
