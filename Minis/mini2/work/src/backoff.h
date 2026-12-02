// Polling helpers shared by wait_until, the barrier and the seqlock loops.
#ifndef PGASNET_BACKOFF_H
#define PGASNET_BACKOFF_H

#include <chrono>
#include <thread>

namespace pgx {

inline void CpuRelax() {
#if defined(__x86_64__) || defined(__i386__)
  __builtin_ia32_pause();
#elif defined(__aarch64__)
  asm volatile("yield" ::: "memory");
#endif
}

// Wait ladder for a polling loop; i is the number of polls so far. Spin first (the value usually
// arrives within microseconds), then yield, then sleep briefly so a long wait does not burn a core.
inline void Backoff(unsigned i) {
  if (i < 256) CpuRelax();
  else if (i < 1024) std::this_thread::yield();
  else std::this_thread::sleep_for(std::chrono::microseconds(i < 2048 ? 50 : 200));
}

}  // namespace pgx

#endif
