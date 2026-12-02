#include "runtime.h"

#include <sys/mman.h>

#include <cstring>
#include <thread>

#include "backoff.h"
#include "shmem.h"  // SHMEM_CMP_* constants
#include "trace.h"

namespace pgx {
namespace {

std::atomic<Runtime*> g_runtime{nullptr};
thread_local Runtime* t_runtime = nullptr;

constexpr size_t kHeapGranule = size_t{64} << 10;

inline size_t RoundUp(size_t n, size_t a) { return (n + a - 1) & ~(a - 1); }
inline bool Aligned(const void* p, size_t a) { return (reinterpret_cast<uintptr_t>(p) & (a - 1)) == 0; }

// Aligned 4- and 8-byte transfers are single atomic accesses (release store / acquire load), so a flag
// written by a put is seen whole and orders the bulk data written before it. Everything else is memcpy,
// which, as in OpenSHMEM, makes no atomicity promise.
template <class T>
void StoreAtomic(void* dst, const void* src) {
  T v;
  std::memcpy(&v, src, sizeof v);
  __atomic_store_n(static_cast<T*>(dst), v, __ATOMIC_RELEASE);
}
template <class T>
void LoadAtomic(void* dst, const void* src) {
  const T v = __atomic_load_n(static_cast<const T*>(src), __ATOMIC_ACQUIRE);
  std::memcpy(dst, &v, sizeof v);
}
void CopyIn(void* dst, const void* src, size_t n) {
  if (n == 8 && Aligned(dst, 8)) StoreAtomic<uint64_t>(dst, src);
  else if (n == 4 && Aligned(dst, 4)) StoreAtomic<uint32_t>(dst, src);
  else std::memmove(dst, src, n);  // a local put or get may overlap inside the heap
}
void CopyOut(void* dst, const void* src, size_t n) {
  if (n == 8 && Aligned(src, 8)) LoadAtomic<uint64_t>(dst, src);
  else if (n == 4 && Aligned(src, 4)) LoadAtomic<uint32_t>(dst, src);
  else std::memmove(dst, src, n);
}

template <class T>
int64_t DoAtomic(void* addr, AtomicOp op, int64_t a, int64_t b) {
  T* p = static_cast<T*>(addr);
  switch (op) {
    case AtomicOp::FetchAdd:
      return __atomic_fetch_add(p, static_cast<T>(a), __ATOMIC_SEQ_CST);
    case AtomicOp::CompareSwap: {
      T expected = static_cast<T>(a);
      __atomic_compare_exchange_n(p, &expected, static_cast<T>(b), false, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
      return expected;  // the old value whether or not the swap happened
    }
    case AtomicOp::Fetch:
      return __atomic_load_n(p, __ATOMIC_SEQ_CST);
    case AtomicOp::Swap:
      return __atomic_exchange_n(p, static_cast<T>(a), __ATOMIC_SEQ_CST);
  }
  return 0;
}

bool Compare(int64_t v, int cmp, int64_t x) {
  switch (cmp) {
    case SHMEM_CMP_EQ: return v == x;
    case SHMEM_CMP_NE: return v != x;
    case SHMEM_CMP_GT: return v > x;
    case SHMEM_CMP_LE: return v <= x;
    case SHMEM_CMP_LT: return v < x;
    case SHMEM_CMP_GE: return v >= x;
  }
  return false;
}

// Binds a runtime to the calling thread for the duration of a handler call.
struct ScopedBind {
  explicit ScopedBind(Runtime* rt) : prev_(t_runtime) { t_runtime = rt; }
  ~ScopedBind() { t_runtime = prev_; }
  Runtime* prev_;
};

}  // namespace

Runtime* Current() {
  Runtime* t = t_runtime;
  return t ? t : g_runtime.load(std::memory_order_acquire);
}
void SetGlobal(Runtime* rt) { g_runtime.store(rt, std::memory_order_release); }
bool TakeGlobal(Runtime* rt) {
  Runtime* expected = rt;
  return g_runtime.compare_exchange_strong(expected, nullptr);
}
void Bind(Runtime* rt) { t_runtime = rt; }

// ---------------------------------------------------------------------------------------------
// Construction
// ---------------------------------------------------------------------------------------------

std::unique_ptr<Runtime> Runtime::Create(const Config& cfg, Err* err) {
  if (cfg.npes < 1 || cfg.rank < 0 || cfg.rank >= cfg.npes || cfg.heap_bytes == 0 || cfg.timeout_ms < 0) {
    *err = PGX_ERR_ARG;
    return nullptr;
  }
  if (cfg.heap_bytes > SIZE_MAX - kHeapGranule) {
    *err = PGX_ERR_NOMEM;
    return nullptr;
  }
  // Rounded to a fixed granule (a multiple of every page size in use), so all hosts agree on the
  // heap size, and with it on what fits and what does not.
  const size_t size = RoundUp(cfg.heap_bytes, kHeapGranule);
  int flags = MAP_PRIVATE | MAP_ANON;
#ifdef MAP_NORESERVE
  flags |= MAP_NORESERVE;  // pages are committed on first touch only
#endif
  // Anonymous mappings are zero-filled and page-aligned, so offsets and addresses share alignment.
  void* p = mmap(nullptr, size, PROT_READ | PROT_WRITE, flags, -1, 0);
  if (p == MAP_FAILED) {
    *err = PGX_ERR_NOMEM;
    return nullptr;
  }
  *err = PGX_OK;
  return std::unique_ptr<Runtime>(new Runtime(cfg, static_cast<char*>(p), size));
}

Runtime::Runtime(const Config& cfg, char* base, size_t size)
    : rank_(cfg.rank), npes_(cfg.npes), timeout_ms_(cfg.timeout_ms), base_(base), size_(size) {
  for (int d = 1; d < npes_; d <<= 1) ++rounds_;
  const size_t nslots = size_t{2} * rounds_ * npes_;
  if (nslots) {
    slots_.reset(new std::atomic<uint64_t>[nslots]);
    for (size_t i = 0; i < nslots; ++i) slots_[i].store(0, std::memory_order_relaxed);  // epochs start at 1
  }
  free_[0] = size_;
}

Runtime::~Runtime() {
  if (transport_ && !shut_down_) transport_->Shutdown();  // no thread may call into us after this
  transport_.reset();
  munmap(base_, size_);
}

// ---------------------------------------------------------------------------------------------
// Symmetric heap: deterministic first-fit with coalescing, so every PE that makes the same calls in
// the same order gets the same offsets. Collective: ends in a barrier (OpenSHMEM man pages).
// ---------------------------------------------------------------------------------------------

void* Runtime::Malloc(size_t n, bool zero, Err* err) {
  char* result = nullptr;
  *err = PGX_OK;
  if (n > SIZE_MAX - kAlign) {
    *err = PGX_ERR_NOMEM;
  } else {
    const size_t sz = RoundUp(n ? n : 1, kAlign);
    for (auto it = free_.begin(); it != free_.end(); ++it) {
      if (it->second < sz) continue;
      const uint64_t off = it->first;
      const size_t rest = it->second - sz;
      free_.erase(it);
      if (rest) free_[off + sz] = rest;
      live_[off] = sz;
      result = base_ + off;
      if (zero) std::memset(result, 0, sz);  // reused blocks are dirty
      break;
    }
    if (!result) *err = PGX_ERR_NOMEM;
  }
  // Barrier even on failure, so PEs stay in step. A symmetric failure is reported on all of them.
  if (Err e = Barrier(true)) {
    *err = e;
    return nullptr;
  }
  return result;
}

Err Runtime::Free(void* p) {
  Err result = PGX_OK;
  if (p) {
    uint64_t off;
    auto it = ToOffset(p, 0, &off) == PGX_OK ? live_.find(off) : live_.end();
    if (it == live_.end()) {
      result = PGX_ERR_ARG;  // not a block returned by shmem_malloc, or already freed
    } else {
      size_t sz = it->second;
      live_.erase(it);
      auto next = free_.lower_bound(off);
      if (next != free_.begin()) {  // merge with the block before
        auto prev = std::prev(next);
        if (prev->first + prev->second == off) {
          off = prev->first;
          sz += prev->second;
          free_.erase(prev);
        }
      }
      if (next != free_.end() && off + sz == next->first) {  // merge with the block after
        sz += next->second;
        free_.erase(next);
      }
      free_[off] = sz;
    }
  }
  Err e = Barrier(true);
  return result ? result : e;
}

// ---------------------------------------------------------------------------------------------
// Initiator side. Operations on our own PE take the local fast path: no transport, no allocation.
// ---------------------------------------------------------------------------------------------

Err Runtime::Put(int pe, void* dest, const void* src, size_t n, bool blocking) {
  if (pe < 0 || pe >= npes_) return PGX_ERR_PE;
  if (n == 0) return PGX_OK;
  uint64_t off;
  if (Err e = ToOffset(dest, n, &off)) return e;
  if (!src) return PGX_ERR_ARG;
  if (pe == rank_) {
    CopyIn(base_ + off, src, n);
    return PGX_OK;
  }
  PGX_TRACE_SCOPE(kTracePut, pe, n);
  return transport_->Put(pe, off, src, n, blocking);
}

Err Runtime::Get(int pe, void* dst, const void* src, size_t n) {
  if (pe < 0 || pe >= npes_) return PGX_ERR_PE;
  if (n == 0) return PGX_OK;
  uint64_t off;
  if (Err e = ToOffset(src, n, &off)) return e;
  if (!dst) return PGX_ERR_ARG;
  if (pe == rank_) {
    CopyOut(dst, base_ + off, n);
    return PGX_OK;
  }
  PGX_TRACE_SCOPE(kTraceGet, pe, n);
  return transport_->Get(pe, off, dst, n);
}

Err Runtime::Atomic(int pe, AtomicOp op, void* addr, uint32_t width, int64_t a, int64_t b, int64_t* old) {
  if (pe < 0 || pe >= npes_) return PGX_ERR_PE;
  uint64_t off;
  if (Err e = ToOffset(addr, width, &off)) return e;
  if (off & (width - 1)) return PGX_ERR_ALIGN;  // checked here too, to fail before a network round trip
  if (pe == rank_) return ApplyAtomic(op, off, width, a, b, old);
  PGX_TRACE_SCOPE(kTraceAtomic, pe, width);
  int64_t discard;  // the transport contract says `old` is never null
  return transport_->Atomic(pe, op, off, width, a, b, old ? old : &discard);
}

Err Runtime::Call(int pe, uint32_t id, const void* in, size_t in_len, void* out, size_t out_cap,
                  size_t* out_len) {
  size_t unused;
  if (!out_len) out_len = &unused;
  *out_len = 0;
  if (pe < 0 || pe >= npes_) return PGX_ERR_PE;
  if (pe == rank_) return ApplyCall(id, in, in_len, out, out_cap, out_len);
  PGX_TRACE_SCOPE(kTraceCall, pe, in_len);
  return transport_->Call(pe, id, in, in_len, out, out_cap, out_len);
}

Err Runtime::Quiet() {
  if (!transport_) return PGX_OK;  // single PE: nothing is ever outstanding
  PGX_TRACE_SCOPE(kTraceQuiet, -1, 0);
  return transport_->Quiet();
}

bool Runtime::PeAccessible(int pe) const {
  if (pe < 0 || pe >= npes_) return false;
  return pe == rank_ || (transport_ && transport_->PeerAlive(pe));
}

bool Runtime::AddrAccessible(const void* addr, int pe) const {
  uint64_t off;
  return PeAccessible(pe) && ToOffset(addr, 0, &off) == PGX_OK && off < size_;
}

Err Runtime::RegisterHandler(uint32_t id, pgx_handler_fn fn, void* ctx) {
  if (!fn) return PGX_ERR_ARG;
  std::unique_lock<std::shared_mutex> lk(hmu_);
  handlers_[id] = Handler{fn, ctx};
  return PGX_OK;
}

// ---------------------------------------------------------------------------------------------
// Barrier: dissemination (Hensgen, Finkel, Manber 1988). In round k, signal PE (r + 2^k) and wait for
// PE (r - 2^k). No coordinator. The wait spins briefly (barriers are short), then blocks.
// After an error the PE group must be treated as broken.
// ---------------------------------------------------------------------------------------------

Err Runtime::Barrier(bool quiet_first) {
  if (quiet_first) {
    if (Err e = Quiet()) return e;
  }
  if (rounds_ == 0) return PGX_OK;
  PGX_TRACE_SCOPE(kTraceBarrier, -1, 0);
  const uint64_t epoch = ++epoch_;
  const auto deadline = Deadline();  // one deadline for the whole barrier, not one per round
  for (int k = 0, d = 1; k < rounds_; ++k, d <<= 1) {
    const int to = (rank_ + d) % npes_;
    const int from = (rank_ - d + npes_) % npes_;  // d < npes_
    if (Err e = transport_->SignalBarrier(to, epoch, k)) return e;
    if (Err e = WaitSlot(Slot(epoch, k, from), epoch, from, deadline)) return e;
  }
  return PGX_OK;
}

void Runtime::OnBarrierSignal(int from, uint64_t epoch, int round) {
  if (from < 0 || from >= npes_ || round < 0 || round >= rounds_) return;  // malformed: ignore
  Slot(epoch, round, from).store(epoch, std::memory_order_seq_cst);
  if (waiters_.load(std::memory_order_seq_cst) > 0) {
    { std::lock_guard<std::mutex> lk(mu_); }  // orders this store before a waiter's re-check
    cv_.notify_all();
  }
}

Err Runtime::WaitSlot(std::atomic<uint64_t>& slot, uint64_t epoch, int from, Clock::time_point deadline) {
  for (int i = 0; i < 2000; ++i) {  // fast path: lock-free spin
    if (slot.load(std::memory_order_acquire) == epoch) return PGX_OK;
    CpuRelax();
  }
  waiters_.fetch_add(1, std::memory_order_seq_cst);
  Err result = PGX_OK;
  {
    std::unique_lock<std::mutex> lk(mu_);
    while (slot.load(std::memory_order_seq_cst) != epoch) {
      if (!transport_->PeerAlive(from)) {
        result = PGX_ERR_UNREACHABLE;
        break;
      }
      if (Clock::now() >= deadline) {
        result = PGX_ERR_TIMEOUT;
        break;
      }
      cv_.wait_for(lk, std::chrono::milliseconds(10));  // bounded, so a lost wake-up costs 10 ms at most
    }
  }
  waiters_.fetch_sub(1, std::memory_order_seq_cst);
  return result;
}

Err Runtime::WaitUntil(void* ivar, uint32_t width, int cmp, int64_t value) {
  if (cmp < SHMEM_CMP_EQ || cmp > SHMEM_CMP_GE) return PGX_ERR_ARG;
  uint64_t off;
  if (Err e = ToOffset(ivar, width, &off)) return e;
  if (off & (width - 1)) return PGX_ERR_ALIGN;
  const void* p = base_ + off;
  Clock::time_point deadline{};
  for (unsigned i = 0;; ++i) {
    const int64_t v = width == 8 ? static_cast<int64_t>(__atomic_load_n(static_cast<const int64_t*>(p), __ATOMIC_ACQUIRE))
                                 : static_cast<int64_t>(__atomic_load_n(static_cast<const int32_t*>(p), __ATOMIC_ACQUIRE));
    if (Compare(v, cmp, value)) return PGX_OK;
    if (i >= 1024) {  // a long wait: from here on, check the deadline
      if (i == 1024) deadline = Deadline();
      if (Clock::now() >= deadline) return PGX_ERR_TIMEOUT;
    }
    Backoff(i);
  }
}

Err Runtime::Finalize() {
  Err e = Barrier(true);
  if (transport_ && !shut_down_) {
    shut_down_ = true;
    transport_->Shutdown();
  }
  return e;
}

// ---------------------------------------------------------------------------------------------
// Target side. Called by transport threads, concurrently.
// ---------------------------------------------------------------------------------------------

Err Runtime::ApplyPut(uint64_t off, const void* src, size_t n) {
  if (Err e = CheckRange(off, n)) return e;
  CopyIn(base_ + off, src, n);
  return PGX_OK;
}

Err Runtime::ApplyGet(uint64_t off, void* dst, size_t n) {
  if (Err e = CheckRange(off, n)) return e;
  CopyOut(dst, base_ + off, n);
  return PGX_OK;
}

Err Runtime::ApplyAtomic(AtomicOp op, uint64_t off, uint32_t width, int64_t a, int64_t b, int64_t* old) {
  if (width != 4 && width != 8) return PGX_ERR_ARG;
  if (Err e = CheckRange(off, width)) return e;
  if (off & (width - 1)) return PGX_ERR_ALIGN;
  void* addr = base_ + off;
  const int64_t r = width == 8 ? DoAtomic<int64_t>(addr, op, a, b) : DoAtomic<int32_t>(addr, op, a, b);
  if (old) *old = r;
  return PGX_OK;
}

void* Runtime::HeapSlice(uint64_t off, size_t n, Err* err) {
  *err = CheckRange(off, n);
  return *err == PGX_OK ? base_ + off : nullptr;
}

Err Runtime::ApplyCall(uint32_t id, const void* in, size_t in_len, void* out, size_t out_cap,
                       size_t* out_len) {
  Handler h;
  {
    std::shared_lock<std::shared_mutex> lk(hmu_);
    auto it = handlers_.find(id);
    if (it == handlers_.end()) return PGX_ERR_NO_HANDLER;
    h = it->second;
  }
  size_t len = 0;
  {
    ScopedBind bind(this);  // so the handler can use shmem_* as this PE
    if (h.fn(h.ctx, in, in_len, out, out_cap, &len) != 0) return PGX_ERR_HANDLER;
  }
  if (out_len) *out_len = len;
  return len > out_cap ? PGX_ERR_TRUNCATED : PGX_OK;
}

}  // namespace pgx
