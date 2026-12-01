// Stage timestamps for latency decomposition (D20). Compiled out unless PGASNET_TRACE is defined.
// A scope records one operation: mark 0 at entry, extra marks added by PGX_TRACE_MARK() (a transport
// calls it on the initiating thread at fixed stages), and the last mark at exit. Up to 8 marks.
#ifndef PGASNET_TRACE_H
#define PGASNET_TRACE_H

#ifdef PGASNET_TRACE

#include <cstddef>
#include <cstdint>

namespace pgx {

enum TraceOp : uint8_t { kTracePut, kTraceGet, kTraceAtomic, kTraceCall, kTraceBarrier, kTraceQuiet };

struct TraceRec {
  uint64_t t[8];  // steady_clock nanoseconds
  uint32_t bytes;
  int32_t pe;
  uint8_t op;
  uint8_t nmarks;
};

class TraceScope {
 public:
  TraceScope(TraceOp op, int pe, size_t bytes);
  ~TraceScope();
  TraceScope(const TraceScope&) = delete;
  TraceScope& operator=(const TraceScope&) = delete;

 private:
  TraceRec* rec_;
  TraceRec* prev_;
};

void TraceMark();

}  // namespace pgx

#define PGX_TRACE_SCOPE(op, pe, bytes) ::pgx::TraceScope pgx_trace_scope_((op), (pe), (bytes))
#define PGX_TRACE_MARK() ::pgx::TraceMark()

#else

#define PGX_TRACE_SCOPE(op, pe, bytes) ((void)0)
#define PGX_TRACE_MARK() ((void)0)

#endif
#endif
