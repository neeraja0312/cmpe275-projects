// Weak placeholders so the core builds and tests alone. The transport owner (package M4) provides the
// real ConfigFromEnv and MakeTransport; a strong definition elsewhere overrides these automatically.
#include <cstdio>

#include "transport.h"

namespace pgx {

__attribute__((weak)) Config ConfigFromEnv(Err* err) {
  std::fprintf(stderr, "pgasnet: no transport backend linked (ConfigFromEnv is a placeholder)\n");
  *err = PGX_ERR_UNREACHABLE;
  return Config{};
}

__attribute__((weak)) std::unique_ptr<Transport> MakeTransport(const Config&, OpHandler*, Err* err) {
  *err = PGX_ERR_UNREACHABLE;
  return nullptr;
}

}  // namespace pgx
