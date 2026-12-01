#include "pgasnet/loopback.h"

#include <atomic>
#include <cstdlib>
#include <memory>
#include <thread>
#include <vector>

#include "runtime.h"

namespace pgx {
namespace {

// All PEs of one run. Operations call the target's OpHandler directly, on the caller's thread.
class Fabric final : public LoopbackControl {
 public:
  explicit Fabric(int n) : handlers_(n, nullptr), alive_(new std::atomic<bool>[n]) {
    for (int i = 0; i < n; ++i) alive_[i].store(true);
  }
  void Attach(int pe, OpHandler* h) { handlers_[pe] = h; }
  void Kill(int pe) override { alive_[pe].store(false); }
  bool Alive(int pe) const override { return alive_[pe].load(); }
  // Target of an operation, or null if it is dead.
  OpHandler* Target(int pe) const { return Alive(pe) ? handlers_[pe] : nullptr; }
  std::unique_ptr<Transport> Endpoint(int me);

 private:
  std::vector<OpHandler*> handlers_;
  std::unique_ptr<std::atomic<bool>[]> alive_;
};

class PeerEndpoint final : public Transport {
 public:
  PeerEndpoint(Fabric* f, int me) : f_(f), me_(me) {}
  Err Put(int pe, uint64_t off, const void* src, size_t n, bool) override {
    OpHandler* h = f_->Target(pe);
    return h ? h->ApplyPut(off, src, n) : PGX_ERR_UNREACHABLE;
  }
  Err Get(int pe, uint64_t off, void* dst, size_t n) override {
    OpHandler* h = f_->Target(pe);
    return h ? h->ApplyGet(off, dst, n) : PGX_ERR_UNREACHABLE;
  }
  Err Atomic(int pe, AtomicOp op, uint64_t off, uint32_t width, int64_t a, int64_t b, int64_t* old) override {
    OpHandler* h = f_->Target(pe);
    return h ? h->ApplyAtomic(op, off, width, a, b, old) : PGX_ERR_UNREACHABLE;
  }
  Err Call(int pe, uint32_t id, const void* in, size_t in_len, void* out, size_t out_cap,
           size_t* out_len) override {
    OpHandler* h = f_->Target(pe);
    return h ? h->ApplyCall(id, in, in_len, out, out_cap, out_len) : PGX_ERR_UNREACHABLE;
  }
  Err SignalBarrier(int pe, uint64_t epoch, int round) override {
    OpHandler* h = f_->Target(pe);
    if (!h) return PGX_ERR_UNREACHABLE;
    h->OnBarrierSignal(me_, epoch, round);
    return PGX_OK;
  }
  Err Quiet() override { return PGX_OK; }  // every put was already applied when it returned
  bool PeerAlive(int pe) override { return f_->Alive(pe); }
  void Shutdown() override {}

 private:
  Fabric* f_;
  int me_;
};

std::unique_ptr<Transport> Fabric::Endpoint(int me) { return std::make_unique<PeerEndpoint>(this, me); }

}  // namespace

void RunLoopback(int npes, const LoopbackOptions& opts,
                 const std::function<void(int, LoopbackControl&)>& fn) {
  Fabric fabric(npes);  // declared first, destroyed last: runtimes (and their endpoints) point into it
  std::vector<std::unique_ptr<Runtime>> pes;
  for (int pe = 0; pe < npes; ++pe) {
    Config cfg;
    cfg.rank = pe;
    cfg.npes = npes;
    cfg.heap_bytes = opts.heap_bytes;
    cfg.timeout_ms = opts.timeout_ms;
    Err e = PGX_OK;
    pes.push_back(Runtime::Create(cfg, &e));
    if (!pes.back()) std::abort();  // test tooling: a bad configuration is a bug in the caller
    fabric.Attach(pe, pes.back().get());
    pes.back()->SetTransport(fabric.Endpoint(pe));
  }
  std::vector<std::thread> threads;
  for (int pe = 0; pe < npes; ++pe) {
    threads.emplace_back([&, pe] {
      Bind(pes[pe].get());
      fn(pe, fabric);
      Bind(nullptr);
    });
  }
  for (std::thread& t : threads) t.join();
}

}  // namespace pgx
