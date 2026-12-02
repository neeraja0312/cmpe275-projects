#include "pgasnet/loopback.h"

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

#include "runtime.h"

namespace pgx {
namespace {

// All PEs of one run. Operations call the target's OpHandler directly, on the caller's thread.
class Fabric final : public LoopbackControl {
 public:
  Fabric(int n, bool delay) : handlers_(n, nullptr), alive_(new std::atomic<bool>[n]), delay_(delay) {
    for (int i = 0; i < n; ++i) alive_[i].store(true);
  }
  void Attach(int pe, OpHandler* h) { handlers_[pe] = h; }
  void Kill(int pe) override {
    if (InRange(pe)) alive_[pe].store(false);
  }
  bool Alive(int pe) const override { return InRange(pe) && alive_[pe].load(); }
  OpHandler* Target(int pe) const { return Alive(pe) ? handlers_[pe] : nullptr; }  // null if dead
  int size() const { return static_cast<int>(handlers_.size()); }
  bool delay() const { return delay_; }

 private:
  bool InRange(int pe) const { return pe >= 0 && pe < size(); }
  std::vector<OpHandler*> handlers_;
  std::unique_ptr<std::atomic<bool>[]> alive_;
  const bool delay_;
};

// One PE's view of the fabric. With delay_nbi_puts, non-blocking puts wait in a per-target queue until
// something orders them: a quiet, or any later operation to the same target (requests from one source to
// one target are applied in issue order, as the Transport contract promises).
class PeerEndpoint final : public Transport {
 public:
  PeerEndpoint(Fabric* f, int me) : f_(f), me_(me), pending_(f->size()) {}

  Err Put(int pe, uint64_t off, const void* src, size_t n, bool blocking) override {
    if (f_->delay() && !blocking) {
      if (!f_->Alive(pe)) return PGX_ERR_UNREACHABLE;
      std::lock_guard<std::mutex> lk(mu_);
      const char* p = static_cast<const char*>(src);
      pending_[pe].push_back({off, std::vector<char>(p, p + n)});  // copy: the caller may reuse src
      return PGX_OK;
    }
    return Via(pe, [&](OpHandler& h) { return h.ApplyPut(off, src, n); });
  }
  Err Get(int pe, uint64_t off, void* dst, size_t n) override {
    return Via(pe, [&](OpHandler& h) { return h.ApplyGet(off, dst, n); });
  }
  Err Atomic(int pe, AtomicOp op, uint64_t off, uint32_t width, int64_t a, int64_t b, int64_t* old) override {
    return Via(pe, [&](OpHandler& h) { return h.ApplyAtomic(op, off, width, a, b, old); });
  }
  Err Call(int pe, uint32_t id, const void* in, size_t in_len, void* out, size_t out_cap,
           size_t* out_len) override {
    return Via(pe, [&](OpHandler& h) { return h.ApplyCall(id, in, in_len, out, out_cap, out_len); });
  }
  Err SignalBarrier(int pe, uint64_t epoch, int round) override {
    return Via(pe, [&](OpHandler& h) {
      h.OnBarrierSignal(me_, epoch, round);
      return PGX_OK;
    });
  }
  Err Quiet() override {
    Err result = PGX_OK;
    for (int pe = 0; pe < f_->size(); ++pe) {
      const Err e = Flush(pe);
      if (result == PGX_OK) result = e;
    }
    return result;
  }
  bool PeerAlive(int pe) override { return f_->Alive(pe); }
  void Start() override {}
  void Shutdown() override { Quiet(); }

 private:
  struct Pending {
    uint64_t off;
    std::vector<char> data;
  };

  // Runs f on the target after applying everything queued for it earlier.
  template <class F>
  Err Via(int pe, F&& f) {
    OpHandler* h = f_->Target(pe);
    if (!h) return PGX_ERR_UNREACHABLE;
    if (Err e = Flush(pe)) return e;
    return f(*h);
  }

  Err Flush(int pe) {
    if (!f_->delay()) return PGX_OK;  // nothing is ever queued
    std::lock_guard<std::mutex> lk(mu_);
    std::vector<Pending>& q = pending_[pe];
    OpHandler* h = f_->Target(pe);
    Err result = q.empty() || h ? PGX_OK : PGX_ERR_UNREACHABLE;
    for (const Pending& p : q) {
      if (!h) break;
      if (Err e = h->ApplyPut(p.off, p.data.data(), p.data.size())) result = result ? result : e;
    }
    q.clear();
    return result;
  }

  Fabric* f_;
  int me_;
  std::mutex mu_;
  std::vector<std::vector<Pending>> pending_;  // indexed by target PE
};

}  // namespace

void RunLoopback(int npes, const LoopbackOptions& opts,
                 const std::function<void(int, LoopbackControl&)>& fn) {
  if (npes < 1 || opts.heap_bytes == 0 || opts.timeout_ms < 0) {
    std::fprintf(stderr, "RunLoopback: need npes >= 1, heap_bytes > 0, timeout_ms >= 0\n");
    std::abort();
  }
  Fabric fabric(npes, opts.delay_nbi_puts);  // declared first, destroyed last: runtimes point into it
  std::vector<std::unique_ptr<Runtime>> pes;
  for (int pe = 0; pe < npes; ++pe) {
    Config cfg;
    cfg.rank = pe;
    cfg.npes = npes;
    cfg.heap_bytes = opts.heap_bytes;
    cfg.timeout_ms = opts.timeout_ms;
    Err e = PGX_OK;
    pes.push_back(Runtime::Create(cfg, &e));
    if (!pes.back()) {
      std::fprintf(stderr, "RunLoopback: cannot create PE %d: %s\n", pe, pgx_strerror(e));
      std::abort();
    }
    fabric.Attach(pe, pes.back().get());
    pes.back()->SetTransport(std::make_unique<PeerEndpoint>(&fabric, pe));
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
