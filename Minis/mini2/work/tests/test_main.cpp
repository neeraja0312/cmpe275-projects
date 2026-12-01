// Runs every registered test. Optional argument: only run cases whose name contains it.
#include <chrono>
#include <cstring>

#include "pgasnet/pgx.h"
#include "test_util.h"

int main(int argc, char** argv) {
  pgx_set_error_mode(PGX_ERRMODE_RETURN);  // tests check error codes instead of aborting
  int ran = 0;
  for (const t::Case& c : t::Cases()) {
    if (argc > 1 && !std::strstr(c.name, argv[1])) continue;
    const int before = t::Failures();
    const auto start = std::chrono::steady_clock::now();
    c.fn();
    const long ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();
    std::printf("%-44s %s (%ld ms)\n", c.name, t::Failures() == before ? "ok" : "FAILED", ms);
    ++ran;
  }
  std::printf("%d tests, %d failed checks\n", ran, t::Failures().load());
  return t::Failures() == 0 && ran > 0 ? 0 : 1;
}
