// Stands in for the transport owner's ConfigFromEnv and MakeTransport until a src/transport_*.cpp file
// exists (CMake then leaves this file out, so a real backend needs no change here). It runs a single PE:
// no peers, so no transport. Asking for peers without a backend is an error.
#include <cstdio>
#include <cstdlib>

#include "transport.h"

namespace pgx {

Config ConfigFromEnv(Err* err) {
  Config cfg;
  *err = PGX_OK;
  if (const char* v = std::getenv("SHMEM_SYMMETRIC_SIZE")) cfg.heap_bytes = std::strtoull(v, nullptr, 10);
  if (const char* v = std::getenv("PGASNET_TIMEOUT_MS")) cfg.timeout_ms = std::atoi(v);
  if (std::getenv("PGASNET_PEERS")) {
    std::fprintf(stderr, "pgasnet: PGASNET_PEERS is set but no transport backend is built in\n");
    *err = PGX_ERR_UNREACHABLE;
  }
  return cfg;
}

std::unique_ptr<Transport> MakeTransport(const Config&, OpHandler*, Err* err) {
  *err = PGX_ERR_UNREACHABLE;
  return nullptr;
}

}  // namespace pgx
