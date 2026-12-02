// Internal contract between the core (Runtime) and the transport backends (TCP, gRPC, loopback).
// Draft: not frozen yet (see handoff/CHANGELOG-contract.md).
#ifndef PGASNET_TRANSPORT_H
#define PGASNET_TRANSPORT_H

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "pgasnet/pgx.h"

namespace pgx {

using Err = pgx_err;

// Atomic operations on 4- or 8-byte integers in the symmetric heap. All return the old value.
enum class AtomicOp : uint8_t { FetchAdd, CompareSwap, Fetch, Swap };
// FetchAdd: a = addend.  CompareSwap: a = expected, b = desired.  Fetch: no operands.  Swap: a = new value.

struct Config {
  int rank = 0;
  int npes = 1;
  size_t heap_bytes = size_t{64} << 20;  // SHMEM_SYMMETRIC_SIZE
  int timeout_ms = 30000;                // PGASNET_TIMEOUT_MS, 0 = no deadline
  std::vector<std::string> peers;        // "host:port" indexed by rank (empty for loopback)
};

// Target side. Implemented by Runtime; a transport calls these when a request arrives.
// Thread-safe: may be called concurrently from any transport thread. Return PGX_OK or an error
// the transport must send back to the initiator unchanged.
class OpHandler {
 public:
  virtual ~OpHandler() = default;
  virtual Err ApplyPut(uint64_t off, const void* src, size_t n) = 0;
  virtual Err ApplyGet(uint64_t off, void* dst, size_t n) = 0;
  virtual Err ApplyAtomic(AtomicOp op, uint64_t off, uint32_t width, int64_t a, int64_t b, int64_t* old) = 0;
  virtual Err ApplyCall(uint32_t id, const void* in, size_t in_len, void* out, size_t out_cap, size_t* out_len) = 0;
  virtual void OnBarrierSignal(int from, uint64_t epoch, int round) = 0;
  // Zero-copy access for bulk transfers: after a successful bounds check returns a pointer to
  // [off, off+n) in the local heap, so a transport can recv() straight into it (put) or send()
  // straight from it (get). Use ApplyPut/ApplyGet for n <= 8: they keep 4/8-byte accesses atomic.
  virtual void* HeapSlice(uint64_t off, size_t n, Err* err) = 0;
};

// Initiator side. Implemented by each backend; the Runtime calls these for operations on a remote PE
// (pe != own rank). All methods are thread-safe and must not call back into the Runtime.
//   Ordering: all requests from one source to one target (puts, gets, atomics, calls, barrier signals)
//          are applied in issue order. That is what makes shmem_fence free.
//   Put:   blocking=true returns after the target applied the data. blocking=false may return earlier,
//          and must copy src first (the caller may reuse it).
//   Quiet: returns once every earlier put to every PE has been applied, or the first error.
//   Get/Atomic: complete round trips. `old` of Atomic is never null.
//   Call:  out_len is set to the handler's reported length. If that exceeds out_cap the target returns
//          PGX_ERR_TRUNCATED; send back min(out_len, out_cap) bytes plus the length itself, never more
//          than out_cap bytes.
//   Deadlines: the core enforces Config.timeout_ms for barriers and wait_until only. Put, Get, Atomic,
//          Call and Quiet must give up with PGX_ERR_TIMEOUT or PGX_ERR_UNREACHABLE on their own.
//   PeerAlive: non-blocking, cheap (it is called while the barrier waits); false once the peer is
//          considered failed.
//   Start: called exactly once, right after the transport is installed in the Runtime. Until then,
//          requests that arrive must be held back, not passed to the OpHandler.
//   Shutdown: stop every thread that calls into the OpHandler. May be called more than once.
class Transport {
 public:
  virtual ~Transport() = default;
  virtual Err Put(int pe, uint64_t off, const void* src, size_t n, bool blocking) = 0;
  virtual Err Get(int pe, uint64_t off, void* dst, size_t n) = 0;
  virtual Err Atomic(int pe, AtomicOp op, uint64_t off, uint32_t width, int64_t a, int64_t b, int64_t* old) = 0;
  virtual Err Call(int pe, uint32_t id, const void* in, size_t in_len, void* out, size_t out_cap,
                   size_t* out_len) = 0;
  virtual Err SignalBarrier(int pe, uint64_t epoch, int round) = 0;
  virtual Err Quiet() = 0;
  virtual bool PeerAlive(int pe) = 0;
  virtual void Start() = 0;
  virtual void Shutdown() = 0;
};

// Provided by the transport owner (M4). stub/init_stub.cpp stands in for them, and is left out of the
// build automatically as soon as a src/transport_*.cpp file exists.
// ConfigFromEnv reads PGASNET_PEERS (rank host:port lines), PGASNET_RANK, SHMEM_SYMMETRIC_SIZE,
// PGASNET_TIMEOUT_MS. Without PGASNET_PEERS it must return a single-PE configuration (the stub does).
// MakeTransport is called only when npes > 1. It connects to all peers and handshakes (version, rank,
// heap size, endianness, architecture), then waits for Start() before it feeds requests to `handler`.
Config ConfigFromEnv(Err* err);
std::unique_ptr<Transport> MakeTransport(const Config& cfg, OpHandler* handler, Err* err);

}  // namespace pgx

#endif
