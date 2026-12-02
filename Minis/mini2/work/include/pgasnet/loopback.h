/* In-process test fabric (N7). Runs N PEs as threads of one process, each with its own
 * symmetric heap, connected by a transport that applies operations directly.
 * Used by tests and by anyone developing without a network. Not a performance baseline. */
#ifndef PGASNET_LOOPBACK_H
#define PGASNET_LOOPBACK_H

#include <cstddef>
#include <functional>

namespace pgx {

struct LoopbackOptions {
  size_t heap_bytes = 1u << 20;  // per PE
  int timeout_ms = 5000;         // deadline for blocking waits (0 = none)
  // Non-blocking puts wait until a quiet (or a later operation to the same target) instead of being
  // applied at once, so tests can tell quiet, barrier and sync_all apart.
  bool delay_nbi_puts = false;
};

class LoopbackControl {
 public:
  virtual ~LoopbackControl() = default;
  virtual void Kill(int pe) = 0;          // later operations toward pe fail with PGX_ERR_UNREACHABLE; out of range is ignored
  virtual bool Alive(int pe) const = 0;
};

// Calls fn(pe, ctl) on one thread per PE; every shmem_* / pgx_* call on that thread acts as that PE.
// No shmem_init is needed. Returns when all threads are done.
void RunLoopback(int npes, const LoopbackOptions& opts,
                 const std::function<void(int pe, LoopbackControl& ctl)>& fn);

}  // namespace pgx

#endif
