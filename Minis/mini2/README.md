# Mini 2: Peer-to-peer distributed shared memory

C++ library giving service processes an OpenSHMEM-compatible symmetric heap
they can read, write and run atomics on across hosts, with no central server.
The assignment is in [mini2-dist-memory.md](mini2-dist-memory.md). The full
plan (interpretation, decisions, division of work, experiments, schedule) is in
[PLAN.md](PLAN.md).

- `work/`: source, tests, benchmarks, apps (the part that gets zipped for submission)
- `handoff/`: handoff template, change log for the frozen contract, time log
- `report/`, `poster/`: report and the one-slide poster

**Status (Tue Dec 1, evening):** core (N1 to N9), coherent reads (D12) and the config-table app (N11) are done and tested on loopback (44 tests), and have been through two independent reviews. The core handoff `handoff/HANDOFF-core.md` is waiting for both teammates to accept it. There is no network transport yet. Per-package status: PLAN.md section 6.8.

## Team and ownership

| Person | Part | Handoff |
|---|---|---|
| Neeraja (Mac) | Core, API, loopback fabric, config-table app | H1 `handoff/HANDOFF-core.md` |
| Mac teammate | TCP transport, failure detection, rate-limiter app | H2 `handoff/HANDOFF-transport.md` |
| Windows teammate | gRPC backend, benchmarks, baselines, rules table, work-claim app | H3/H4 `handoff/HANDOFF-eval.md` |

Work packages and hours are in PLAN.md section 6. Log your own hours in
[handoff/CONTRIBUTIONS.md](handoff/CONTRIBUTIONS.md).

## Working rules

- Work on the `mini2-handoff` branch. Commit small, with messages in the style
  of mini1 ("Add ...", "Fix ...", "Update ...").
- Only edit files in your own area. The shared contract (`work/include/shmem.h`,
  `work/include/pgasnet/pgx.h`, `work/src/transport.h`) is **draft v2**: it freezes
  when both teammates have read it and agreed. After that, changes need all three
  of us and a line in `handoff/CHANGELOG-contract.md`.
- Backends go in `work/src/transport_<name>.cpp`. The single-PE stand-in in `work/stub/`
  drops out of the build by itself. Apps go in `work/apps/`, tests in `work/tests/`:
  CMake builds every `*.cpp` there.
- Raw benchmark CSVs go in `work/data/` and are tracked (the repo-wide `*.csv`
  ignore is overridden for this folder).
- No build outputs and no third-party libraries in git.

## Setup

macOS (Apple's clang is not allowed, use Homebrew LLVM):

```bash
brew install cmake llvm
brew install grpc protobuf     # only for the optional gRPC backend
brew install iperf3            # network baselines, measurement only
```

Windows: WSL2 (Ubuntu) with mirrored networking, then
`sudo apt install build-essential clang cmake iperf3`. See PLAN.md section 10.

## Build

From `Minis/mini2/work` (CMake 3.20+, clang 16+ or gcc 13+, not Apple's clang):

```bash
cmake -S . -B build -DCMAKE_CXX_COMPILER="$(brew --prefix llvm)/bin/clang++"
cmake --build build -j
./build/pgasnet_tests                     # 44 tests
ctest --test-dir build                    # the tests plus the demo app
./build/config_table --loopback 4 --mode cached   # demo: 4 PEs as threads
```

Options: `-DPGASNET_SANITIZE=address|thread`, `-DPGASNET_TRACE=ON`, `-DPGASNET_WERROR=OFF`.
Use a separate build folder for each. Details are in `handoff/HANDOFF-core.md`.

## Checklist

- [x] Contract headers drafted (N1)
- [x] Config-table app (N11), runs on loopback
- [x] Core (N1 to N9), coherent reads (D12), handoff H1 written
- [ ] Contract v2 read and agreed by both teammates (freeze)
- [ ] H1 core handoff accepted by both
- [ ] H2 transport handoff accepted
- [ ] H3 eval-kit handoff accepted (H4 gRPC if kept)
- [ ] Router session A (3 PEs across the three laptops)
- [ ] Router session B (benchmarks)
- [ ] Rules table, OCE table, claims ledger, `citations.md`
- [ ] Report, poster, demo
- [ ] `INSTALL.md` written (draft from Setup and Build above) and verified on a clean machine
- [ ] Zip built and uploaded to Canvas
