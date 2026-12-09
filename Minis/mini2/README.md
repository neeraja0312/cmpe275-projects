# Mini 2: Peer-to-peer distributed shared memory

**Team:** Neeraja, Vandan, Dhruv. CMPE 275, Fall 2026.

`pgasnet` is a C++17 library that gives service processes on several computers an OpenSHMEM-style shared memory (PGAS, partitioned global address space). Each process, called a PE, owns a slice of memory, and any PE can write (`put`), read (`get`) or run an atomic operation on another PE's slice without that PE's application code taking part. There is no central server, message queue, database or cache.

The assignment is in [mini2-dist-memory.md](mini2-dist-memory.md). The question it asks is how practical this model is in a service environment, compared with caches and remote procedure calls. The report answers it with measurements and cites its sources.

## Design in brief

```
 application ──► shmem_* / pgx_* API ──► Runtime (heap, allocator, barrier, RPC, error handling)
                                              │
                                  Transport interface (src/transport.h)
                                              │
                        ┌─────────────────────┼─────────────────────┐
                      TCP (default,      gRPC (optional)       loopback
                    no dependencies)                         (in-process, for tests)
```

- **API:** a subset of OpenSHMEM 1.5 (`work/include/shmem.h`): symmetric-heap allocation, `put`, `get`, atomics, `fence`, `quiet`, barrier, `wait_until`. Extensions use the `pgx_` prefix (`work/include/pgasnet/pgx.h`): remote procedure calls, consistent reads of shared blocks (a seqlock), error modes, per-operation tracing.
- **Peer-to-peer:** every PE is both server and client. The barrier is a decentralized dissemination barrier. Peers are listed in a static file; there is no coordinator.
- **Consistency model:** per-pair ordering of requests, explicit `fence`/`quiet`/barrier, atomics atomic only with respect to each other, consistent snapshots only through the seqlock reads. The rules and the tests that check them are in the report.
- **Dependencies:** the core uses only the C++ standard library and POSIX. gRPC is an optional backend, off by default. The benchmarks measure the footprint and speed difference.
- **Deliberate deviations from OpenSHMEM:** only the symmetric heap is remotely accessible (no static data); a blocking put returns after the target has applied it; no launcher, configuration comes from the environment; errors abort by default but can be returned as codes.

## Repository layout

```
Minis/mini2/
├── README.md, INSTALL.md                project overview and setup guide
├── mini2-dist-memory.md                 the assignment
├── report/, poster/                     report and one-slide poster
└── work/
    ├── include/    public headers: shmem.h, pgasnet/pgx.h, pgasnet/loopback.h
    ├── src/        runtime, API, seqlock reads, loopback fabric, transports
    ├── stub/       single-PE stand-in used until a network transport is built in
    ├── tests/      automated tests (own small harness, no framework)
    ├── apps/       demo applications built on the API
    ├── bench/      benchmarks and baselines
    ├── scripts/    one-command test and benchmark runners, plotting
    └── data/       raw benchmark results (CSV)
```

## Build and run

Requirements: CMake 3.20 or newer, and clang 16+ or g++ 13+ (Apple's own clang is rejected on purpose). On macOS: `brew install cmake llvm`.

```bash
cd Minis/mini2/work
cmake -S . -B build -DCMAKE_CXX_COMPILER="$(brew --prefix llvm)/bin/clang++"   # Linux: -DCMAKE_CXX_COMPILER=g++-13
cmake --build build -j
./build/pgasnet_tests                              # all tests
ctest --test-dir build                             # the tests plus the demo app in three modes
./build/config_table --loopback 4 --mode cached    # demo: 4 PEs, every read checked for consistency
```

This produces `build/libpgasnet.a` and `build/libpgasnet.dylib` (`.so` on Linux).
Options (use a separate build folder for each): `-DPGASNET_SANITIZE=address|thread`, `-DPGASNET_TRACE=ON` (per-operation timestamps), `-DPGASNET_WITH_GRPC=ON`, `-DPGASNET_WERROR=OFF`.

For the complete three-device setup, see [INSTALL.md](INSTALL.md). The `work/scripts/run_pe.sh` wrapper configures `PGASNET_PEERS`, `PGASNET_RANK`, the heap size, and the timeout before starting one PE.

## Tests

Automated tests cover the allocator, bounds and alignment checks, put/get for every pair of PEs, atomics under contention, the barrier, ordering (message-passing and delayed-put litmus tests), remote procedures, consistent reads, failure behavior (dead peer, timeouts), and the initialization path. The tests are run under AddressSanitizer, UndefinedBehaviorSanitizer and ThreadSanitizer as well as in release mode.

## Status

The C++ core, loopback test fabric, TCP transport and tests (60, including 6 that run one process per PE over TCP) are implemented. The transport has been run as separate processes on one machine and across the three-device router setup; raw results are in `work/data/` and `handoff/ROUTER-SESSION-RESULTS.md`.
