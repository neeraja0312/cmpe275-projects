#include "trace.h"

#include <cstdio>

#include "pgasnet/pgx.h"

#ifdef PGASNET_TRACE

#include <chrono>
#include <memory>
#include <mutex>
#include <vector>

namespace pgx {
namespace {

constexpr size_t kMaxRecs = size_t{1} << 16;  // per thread; later operations are dropped, not reallocated

struct ThreadBuf {
  std::vector<TraceRec> recs;
};

std::mutex g_mu;
std::vector<std::unique_ptr<ThreadBuf>> g_bufs;  // outlive their threads so loopback runs can be dumped
thread_local ThreadBuf* t_buf = nullptr;
thread_local TraceRec* t_cur = nullptr;

uint64_t Now() {
  return static_cast<uint64_t>(std::chrono::steady_clock::now().time_since_epoch().count());
}

ThreadBuf* Buf() {
  if (!t_buf) {
    auto b = std::make_unique<ThreadBuf>();
    b->recs.reserve(kMaxRecs);
    std::lock_guard<std::mutex> lk(g_mu);
    t_buf = b.get();
    g_bufs.push_back(std::move(b));
  }
  return t_buf;
}

void AddMark(TraceRec* r) {
  if (r->nmarks < 8) r->t[r->nmarks++] = Now();
}

}  // namespace

TraceScope::TraceScope(TraceOp op, int pe, size_t bytes) : rec_(nullptr), prev_(t_cur) {
  ThreadBuf* b = Buf();
  if (b->recs.size() == kMaxRecs) return;
  b->recs.push_back(TraceRec{});
  rec_ = &b->recs.back();  // stable: capacity is reserved up front
  rec_->op = op;
  rec_->pe = pe;
  rec_->bytes = static_cast<uint32_t>(bytes);
  AddMark(rec_);
  t_cur = rec_;
}

TraceScope::~TraceScope() {
  if (!rec_) return;
  AddMark(rec_);  // TraceMark() leaves the last slot free for this exit mark
  t_cur = prev_;
}

void TraceMark() {
  if (t_cur && t_cur->nmarks < 7) AddMark(t_cur);
}

}  // namespace pgx

extern "C" void pgx_trace_reset(void) {
  std::lock_guard<std::mutex> lk(pgx::g_mu);
  for (auto& b : pgx::g_bufs) b->recs.clear();
}

extern "C" int pgx_trace_dump(const char* path) {
  std::FILE* f = std::fopen(path, "w");
  if (!f) return -1;
  std::fprintf(f, "op,pe,bytes,nmarks,t0,t1,t2,t3,t4,t5,t6,t7\n");
  std::lock_guard<std::mutex> lk(pgx::g_mu);
  for (auto& b : pgx::g_bufs) {
    for (const pgx::TraceRec& r : b->recs) {
      std::fprintf(f, "%u,%d,%u,%u", r.op, r.pe, r.bytes, r.nmarks);
      for (int i = 0; i < 8; ++i) {
        if (i < r.nmarks) std::fprintf(f, ",%llu", static_cast<unsigned long long>(r.t[i]));
        else std::fputc(',', f);
      }
      std::fputc('\n', f);
    }
  }
  return std::fclose(f) == 0 ? 0 : -1;
}

#else

extern "C" void pgx_trace_reset(void) {}
extern "C" int pgx_trace_dump(const char*) { return -1; }

#endif
