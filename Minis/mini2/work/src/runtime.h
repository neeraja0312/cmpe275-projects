// Per-PE runtime: symmetric heap, allocator, initiator-side operations, barrier, RPC registry.
// Also the target-side OpHandler that every transport calls into.
#ifndef PGASNET_RUNTIME_H
#define PGASNET_RUNTIME_H

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <map>
#include <memory>
#include <mutex>
#include <shared_mutex>
#include <unordered_map>

#include "transport.h"

namespace pgx {

constexpr size_t kAlign = 64;  // allocation alignment: one x86 cache line, atomics never share a line

class Runtime final : public OpHandler {
 public:
  using Clock = std::chrono::steady_clock;
  // Maps the symmetric heap. Returns nullptr and sets *err on bad configuration or mmap failure.
  static std::unique_ptr<Runtime> Create(const Config& cfg, Err* err);
  ~Runtime() override;
  Runtime(const Runtime&) = delete;
  Runtime& operator=(const Runtime&) = delete;

  // Installs the transport and starts it. Call once, before the first operation on another PE.
  // Not needed when npes == 1.
  void SetTransport(std::unique_ptr<Transport> t) {
    transport_ = std::move(t);
    transport_->Start();
  }

  int rank() const { return rank_; }
  int npes() const { return npes_; }

  // ---- Symmetric heap (collective: every PE, same order, same sizes). Each ends in a barrier. ----
  void* Malloc(size_t n, bool zero, Err* err);
  Err Free(void* p);

  // ---- Initiator side. dest/src/addr are pointers into this PE's heap that name the same offset on `pe`. ----
  Err Put(int pe, void* dest, const void* src, size_t n, bool blocking);
  Err Get(int pe, void* dst, const void* src, size_t n);
  Err Atomic(int pe, AtomicOp op, void* addr, uint32_t width, int64_t a, int64_t b, int64_t* old);
  Err Call(int pe, uint32_t id, const void* in, size_t in_len, void* out, size_t out_cap, size_t* out_len);
  Err Quiet();
  Err Barrier(bool quiet_first);
  Err WaitUntil(void* ivar, uint32_t width, int cmp, int64_t value);
  Err RegisterHandler(uint32_t id, pgx_handler_fn fn, void* ctx);
  bool PeAccessible(int pe) const;
  bool AddrAccessible(const void* addr, int pe) const;
  Err Finalize();  // barrier, then stop the transport
  // Deadline for a blocking wait that starts now (time_point::max() when the timeout is 0).
  Clock::time_point Deadline() const {
    return timeout_ms_ ? Clock::now() + std::chrono::milliseconds(timeout_ms_) : Clock::time_point::max();
  }

  // ---- Target side (OpHandler). ----
  Err ApplyPut(uint64_t off, const void* src, size_t n) override;
  Err ApplyGet(uint64_t off, void* dst, size_t n) override;
  Err ApplyAtomic(AtomicOp op, uint64_t off, uint32_t width, int64_t a, int64_t b, int64_t* old) override;
  Err ApplyCall(uint32_t id, const void* in, size_t in_len, void* out, size_t out_cap, size_t* out_len) override;
  void OnBarrierSignal(int from, uint64_t epoch, int round) override;
  void* HeapSlice(uint64_t off, size_t n, Err* err) override;

 private:
  struct Handler {
    pgx_handler_fn fn;
    void* ctx;
  };

  Runtime(const Config& cfg, char* base, size_t size);

  Err CheckRange(uint64_t off, size_t n) const {
    return (off > size_ || n > size_ - off) ? PGX_ERR_BOUNDS : PGX_OK;
  }
  Err CheckTransfer(int pe, const void* p, const void* buffer, size_t n, uint64_t* off) const {
    if (pe < 0 || pe >= npes_) return PGX_ERR_PE;
    if (!n) return PGX_OK;
    if (Err e = ToOffset(p, n, off)) return e;
    return buffer ? PGX_OK : PGX_ERR_ARG;
  }
  // Pointer inside the heap -> offset. The unsigned subtraction also rejects pointers below the base.
  Err ToOffset(const void* p, size_t n, uint64_t* off) const {
    *off = static_cast<uint64_t>(reinterpret_cast<uintptr_t>(p) - reinterpret_cast<uintptr_t>(base_));
    return CheckRange(*off, n);
  }
  std::atomic<uint64_t>& Slot(uint64_t epoch, int round, int from) {
    return slots_[(static_cast<size_t>(epoch & 1) * rounds_ + round) * npes_ + from];
  }
  Err WaitSlot(std::atomic<uint64_t>& slot, uint64_t epoch, int from, Clock::time_point deadline);

  // Immutable after construction (read without locks on the hot path).
  const int rank_, npes_, timeout_ms_;
  char* const base_;
  const size_t size_;
  int rounds_ = 0;  // dissemination barrier rounds = ceil(log2(npes))
  std::unique_ptr<Transport> transport_;
  bool shut_down_ = false;  // Shutdown runs once, in Finalize or the destructor

  // Allocator state. Collective calls only, so single-threaded per PE; deterministic, so offsets match across PEs.
  std::map<uint64_t, size_t> free_;                 // offset -> size, coalesced, first-fit
  std::unordered_map<uint64_t, size_t> live_;       // offset -> size, validates free()

  // Barrier state. slots_[parity][round][from] holds the epoch of the latest signal. A peer can be at
  // most one epoch ahead, so two parities are enough and the barrier fast path takes no lock.
  uint64_t epoch_ = 0;
  std::unique_ptr<std::atomic<uint64_t>[]> slots_;
  std::atomic<int> waiters_{0};
  std::mutex mu_;
  std::condition_variable cv_;

  std::shared_mutex hmu_;
  std::unordered_map<uint32_t, Handler> handlers_;
};

// The runtime that API calls on this thread act on: a thread-bound one (loopback PEs, RPC handlers)
// if set, else the process-wide one created by shmem_init.
Runtime* Current();
void SetGlobal(Runtime* rt);
bool TakeGlobal(Runtime* rt);  // clears the global if it is rt; returns whether it was
void Bind(Runtime* rt);        // bind/unbind the calling thread

}  // namespace pgx

#endif
