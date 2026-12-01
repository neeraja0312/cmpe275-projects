// Minimal test harness (D15): no external framework. TEST(name) registers a case, CHECK records a failure
// without stopping, so one run reports everything. Safe to call CHECK from loopback PE threads.
#ifndef PGASNET_TEST_UTIL_H
#define PGASNET_TEST_UTIL_H

#include <atomic>
#include <cstdio>
#include <vector>

namespace t {

struct Case {
  const char* name;
  void (*fn)();
};

inline std::vector<Case>& Cases() {
  static std::vector<Case> cases;
  return cases;
}
inline std::atomic<int>& Failures() {
  static std::atomic<int> n{0};
  return n;
}
struct Register {
  Register(const char* name, void (*fn)()) { Cases().push_back({name, fn}); }
};

}  // namespace t

#define TEST(name)                                  \
  static void name();                               \
  static t::Register register_##name(#name, name);  \
  static void name()

#define CHECK(cond)                                                           \
  do {                                                                        \
    if (!(cond)) {                                                            \
      std::fprintf(stderr, "  FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);  \
      ++t::Failures();                                                        \
    }                                                                         \
  } while (0)

// The error code of the most recent pgasnet call on this thread.
#define CHECK_ERR(code) CHECK(pgx_errno() == (code))

#endif
