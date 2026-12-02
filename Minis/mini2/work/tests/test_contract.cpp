// What the core promises to a transport (src/transport.h), checked with a recording transport. Doubles as
// a template for transport authors: it shows how a Transport is installed in a Runtime and driven.
#include <atomic>
#include <cstring>
#include <memory>

#include "pgasnet/pgx.h"
#include "runtime.h"
#include "shmem.h"
#include "test_util.h"

namespace {

struct Log {
  std::atomic<int> starts{0}, shutdowns{0}, quiets{0}, blocking_puts{0}, nbi_puts{0}, atomics{0};
  std::atomic<int> null_old{0}, last_width{0};
};

class RecordingTransport final : public pgx::Transport {
 public:
  explicit RecordingTransport(Log* log) : log_(log) {}
  pgx::Err Put(int, uint64_t, const void*, size_t, bool blocking) override {
    ++(blocking ? log_->blocking_puts : log_->nbi_puts);
    return PGX_OK;
  }
  pgx::Err Get(int, uint64_t, void* dst, size_t n) override {
    std::memset(dst, 0, n);
    return PGX_OK;
  }
  pgx::Err Atomic(int, pgx::AtomicOp, uint64_t, uint32_t width, int64_t, int64_t, int64_t* old) override {
    ++log_->atomics;
    log_->last_width = static_cast<int>(width);
    if (!old) ++log_->null_old;
    else *old = 8;  // even, so a seqlock sees a stable version
    return PGX_OK;
  }
  pgx::Err Call(int, uint32_t, const void*, size_t, void*, size_t, size_t* out_len) override {
    *out_len = 0;
    return PGX_OK;
  }
  pgx::Err SignalBarrier(int, uint64_t, int) override { return PGX_OK; }
  pgx::Err Quiet() override {
    ++log_->quiets;
    return PGX_OK;
  }
  bool PeerAlive(int) override { return true; }
  void Start() override { ++log_->starts; }
  void Shutdown() override { ++log_->shutdowns; }

 private:
  Log* log_;
};

}  // namespace

TEST(contract_transport_sees_what_it_was_promised) {
  Log log;
  pgx::Config cfg;
  cfg.rank = 0;
  cfg.npes = 2;  // PE 1 is "remote": every operation toward it goes through the transport
  cfg.heap_bytes = 1 << 20;
  cfg.timeout_ms = 1000;  // a failing assertion must not wait 30 s
  pgx_err e = PGX_OK;
  std::unique_ptr<pgx::Runtime> rt = pgx::Runtime::Create(cfg, &e);
  CHECK(rt != nullptr);
  if (!rt) return;
  rt->SetTransport(std::make_unique<RecordingTransport>(&log));
  CHECK(log.starts == 1);  // installed and started exactly once

  pgx::Bind(rt.get());
  long* x = static_cast<long*>(rt->HeapSlice(0, 64, &e));  // a symmetric address, no collective malloc needed
  CHECK(x != nullptr);
  long v = 1;

  shmem_putmem(x, &v, sizeof v, 1);
  shmem_putmem_nbi(x, &v, sizeof v, 1);
  CHECK(log.blocking_puts == 1 && log.nbi_puts == 1);  // the blocking flag reaches the transport
  shmem_quiet();
  CHECK(log.quiets == 1);

  CHECK(shmem_long_atomic_fetch_add(x, 1, 1) == 8);  // the old value comes back from the transport
  CHECK(log.last_width == 8);
  CHECK(shmem_int_atomic_fetch_add(reinterpret_cast<int*>(x), 1, 1) == 8 && log.last_width == 4);
  CHECK(pgx_seq_write(1, x, &v, sizeof v) == PGX_OK);  // the seqlock does not ask for the old value...
  CHECK(log.atomics > 2 && log.null_old == 0);         // ...but the transport never sees a null `old`

  CHECK(pgx_call(1, 3, nullptr, 0, nullptr, 0, nullptr) == PGX_OK);  // null out_len is fixed up by the core
  pgx::Bind(nullptr);

  // Finalize shuts the transport down, and the destructor must not do it a second time.
  pgx::Config one = cfg;
  one.npes = 1;
  Log log1;
  std::unique_ptr<pgx::Runtime> solo = pgx::Runtime::Create(one, &e);
  solo->SetTransport(std::make_unique<RecordingTransport>(&log1));
  CHECK(solo->Finalize() == PGX_OK);
  CHECK(log1.shutdowns == 1);
  solo.reset();
  CHECK(log1.shutdowns == 1);
  rt.reset();
  CHECK(log.shutdowns == 1);  // never finalized: the destructor shuts it down
}
