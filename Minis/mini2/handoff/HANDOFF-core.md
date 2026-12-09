# Handoff: core (Neeraja to Vandan and Dhruv)

Implementation accepted for testing; formal receiver sign-off is still to be recorded at the bottom. The three-laptop run is complete; the WSL2 TSan result includes a documented suppressed cross-process race.

## In short

The core of the library is finished and tested locally and across the three-laptop TCP session: public OpenSHMEM-style API, symmetric heap, put/get/atomics, barrier, `wait_until`, remote procedures, coherent reads, error handling, and a loopback fabric that runs several PEs as threads. The TCP transport exists (`src/transport_tcp.cpp`, by Vandan, reviewed and fixed: see `HANDOFF-transport.md`) and has been exercised across machines. Remaining receiver work is formal sign-off and citation/documentation cleanup:
- **Vandan (Mac):** write the TCP backend against `work/src/transport.h` (section 3). Step-by-step instructions: `TASKS-transport.md`.
- **Dhruv (Windows):** first make sure this code builds and passes on WSL2 (section 8), then write the harness, baselines and tests against the public headers and the loopback fabric. Step-by-step instructions: `TASKS-eval.md`.
- **Both:** read `../HANDOFF.md` first for the project overview. The contract headers are **draft v2** and not frozen. Read the 2026-12-01 entries in `CHANGELOG-contract.md` and say yes or what must change.

## 1. What is done

| Package | What | Status |
|---|---|---|
| N1 | Contract headers: `work/include/shmem.h`, `work/include/pgasnet/pgx.h`, `work/src/transport.h` | Draft v2 after the review fixes (see `CHANGELOG-contract.md`), **freeze pending** (section 7) |
| N2 | Symmetric heap (`mmap`, lazily committed), deterministic first-fit allocator with coalescing, bounds and alignment checks | Done |
| N3 | API layer: typed `shmem_*` generated from one X-macro list, error modes, `pgx_errno` | Done |
| N4 | Target-side `OpHandler`, initiator routing, local fast path, `PGASNET_TRACE` stage hooks | Done |
| D12 | Coherent reads: `pgx_seq_write`, `pgx_seq_read`, `pgx_seq_read_cached` (seqlock over one-sided ops) | Done (`src/seqlock.cpp`) |
| N5 | `fence`, `quiet`, dissemination barrier, `wait_until`, `sync_all` | Done |
| N6 | Remote procedures: `pgx_register_handler`, `pgx_call` | Done |
| N7 | Loopback fabric (`pgasnet/loopback.h`): N PEs as threads of one process, kill switch, optional delayed non-blocking puts | Done |
| N8 | Core tests | Done: 44 loopback tests (plus 6 TCP tests, see below) |
| N9 | This document | Done |
| N11 | Config-table app (`work/apps/config_table.cpp`): operator updates a table, services read it three ways (validated cache, seqlock, RPC), every read self-checked | Done, runs on loopback; `--real` mode untested until a transport exists |
| N12 to N14 | Report sections, demo lead, poster | Evaluation sections drafted; full report merge, poster, and demo rehearsal remain |

**Code map**

| File | What it holds |
|---|---|
| `include/shmem.h` | OpenSHMEM-style public API (typed variants come from one macro list) |
| `include/pgasnet/pgx.h` | error codes and modes, remote procedures, coherent reads (`pgx_seq_*`), tracing |
| `include/pgasnet/loopback.h` | the in-process test fabric (`RunLoopback`) |
| `src/transport.h` | the contract with transports: `Transport`, `OpHandler`, `Config` |
| `src/runtime.h`, `runtime.cpp` | one PE: heap and allocator, operations, barrier, `wait_until`, RPC registry, and the target side (`OpHandler`) |
| `src/api.cpp` | the public C functions, thin wrappers over `Runtime` |
| `src/seqlock.cpp` | `pgx_seq_write`, `pgx_seq_read`, `pgx_seq_read_cached` |
| `src/report.h`, `src/backoff.h` | error reporting (abort vs return), the polling ladder |
| `src/loopback.cpp` | the loopback fabric, with kill switch and delayed mode |
| `src/trace.h`, `trace.cpp` | optional stage timestamps (`-DPGASNET_TRACE=ON`) |
| `stub/init_stub.cpp` | single-PE stand-in for `ConfigFromEnv`/`MakeTransport` |
| `apps/config_table.cpp` | demo app (a table updated by one PE, read by the others) |
| `tests/` | 60 tests, one executable, own tiny harness (`test_util.h`) |

Not part of the core on purpose: the TCP backend and `ConfigFromEnv` / `MakeTransport` (M1 to M5), the gRPC backend (W2).
Until those exist, `stub/init_stub.cpp` stands in: `shmem_init()` works as a **single PE** (rank 0, heap from `SHMEM_SYMMETRIC_SIZE`), and asking for peers (`PGASNET_PEERS` set) fails with `PGX_ERR_UNREACHABLE`. CMake leaves the stub out as soon as any `src/transport_*.cpp` file exists, so a real backend needs no other change (checked with a dummy backend inside the archive).

## 2. Build and run

Tested on macOS arm64 with Homebrew LLVM 23.1 and CMake 4.4. **Not yet tested on WSL2: that is part of acceptance.**

```bash
cd Minis/mini2/work
cmake -S . -B build -DCMAKE_CXX_COMPILER="$(brew --prefix llvm)/bin/clang++"   # macOS
# WSL2/Ubuntu:  cmake -S . -B build -DCMAKE_CXX_COMPILER=g++-13   (g++ 13+ or clang 16+)
cmake --build build -j
./build/pgasnet_tests              # all tests, prints "60 tests, 0 failed checks"
./build/pgasnet_tests heap         # only tests whose name contains "heap"
```

Outputs: `build/libpgasnet.a`, `build/libpgasnet.dylib` (`.so` on Linux). Apple's clang is refused by CMake on purpose.
Every `tests/*.cpp` is picked up automatically, and every `apps/*.cpp` becomes an executable of the same name (teammates: put the rate-limiter and work-claim apps there). `ctest --test-dir build` also runs the config-table app in its three modes. `-DPGASNET_WITH_GRPC=ON` includes `src/transport_grpc*.cpp`, which are left out by default.

Optional builds (use separate folders):
- `-DPGASNET_SANITIZE=address` (ASan + UBSan) or `thread` (TSan). Do not benchmark with these.
- `-DPGASNET_TRACE=ON`: per-operation timestamps, dump with `pgx_trace_dump("x.csv")`.
- `-DPGASNET_WERROR=OFF` if a newer compiler adds warnings.

Writing a program against the library:

```cpp
#include "pgasnet/loopback.h"
#include "shmem.h"
pgx_set_error_mode(PGX_ERRMODE_RETURN);
pgx::RunLoopback(3, {}, [](int pe, pgx::LoopbackControl&) {   // 3 PEs as threads, no shmem_init needed
  long* x = (long*)shmem_malloc(sizeof(long));                // collective
  shmem_long_p(x, pe, (pe + 1) % 3);
  shmem_barrier_all();
});
```

## 3. Interfaces

**For Vandan (TCP backend).** Everything you need is in `work/src/transport.h`, with the contract in the comments. In short:
- Implement `pgx::Transport` (initiator side). The core calls it only for `pe != own rank`, never for local operations.
- When a request arrives, call the matching `OpHandler` method on the pointer passed to `MakeTransport`, then send its `Err` back unchanged. **Hold requests back until `Start()` is called** (the core installs the transport first, then calls it), otherwise a handler could run before the core can use the transport.
- **Ordering:** *all* requests from one source to one target (puts, gets, atomics, calls, barrier signals) must be applied in issue order. One connection per pair, handled by one thread at the target, gives this for free, and it is what makes `shmem_fence` free. The barrier also relies on it: a barrier signal must not overtake an earlier put to the same PE.
- **`blocking=false` puts must copy `src`.** `Quiet()` returns when every earlier put is applied.
- **Zero copy:** for bulk transfers use `OpHandler::HeapSlice(off, n, &err)` to `recv()` straight into the heap (put) or `send()` straight from it (get). For `n <= 8` use `ApplyPut`/`ApplyGet`: they make aligned 4- and 8-byte accesses atomic, which flag-style messaging relies on.
- `PeerAlive` must be non-blocking and cheap. It is called while the barrier waits, so it must not call back into the runtime.
- **Deadlines are yours.** The core enforces `Config.timeout_ms` only for barriers and `wait_until`. Put, Get, Atomic, Call and Quiet must return `PGX_ERR_TIMEOUT` or `PGX_ERR_UNREACHABLE` on their own.
- `Atomic`'s `old` is never null. An RPC whose result is longer than `out_cap` is reported by the handler as `PGX_ERR_TRUNCATED` with `out_len` set to the full length: send at most `out_cap` bytes.
- `Shutdown()` may be called more than once; the core calls it once from `shmem_finalize` and never again.
- `ConfigFromEnv` must also work with no `PGASNET_PEERS`: return a single-PE configuration (the stub does).
- `tests/test_contract.cpp` shows how to install a `Transport` in a `Runtime` and what the core promises; copy it as a starting point.
- Threading: all `OpHandler` methods are thread-safe and may run concurrently. `OnBarrierSignal` may arrive before the local PE has reached that barrier.
- **Replace the placeholders:** name your file `src/transport_<name>.cpp` and define `pgx::ConfigFromEnv` and `pgx::MakeTransport` in it; the stub drops out of the build by itself. `MakeTransport` is called only when `npes > 1` and must connect and handshake (version, rank, heap size, endianness, architecture); it begins feeding requests to the handler only after `Start()`.
- Add stage marks with `PGX_TRACE_MARK()` (from `trace.h`) on the initiating thread if you do M7.

**For Dhruv (harness, tests, baselines).**
- Write against `shmem.h` and `pgx.h` only. `pgasnet/loopback.h` gives you multi-PE runs in one process today, with `ctl.Kill(pe)` to simulate a crash.
- `tests/test_util.h` is the shared test harness (`TEST`, `CHECK`, `CHECK_ERR`). Add files to `tests/`: CMake picks up `tests/*.cpp` automatically.
- Benchmarks and the central-server baseline go in `bench/`, which needs its own CMake target (the library target is `pgasnet`).

**Rules for any caller.**
- `shmem_malloc`, `calloc`, `free`, `barrier_all`, `sync_all`, `finalize` are collective: every PE, same order, same sizes, one thread per PE.
- `put`, `get`, atomics, `pgx_call` and `wait_until` are thread-safe.
- Register RPC handlers on every PE, then barrier, before anyone calls them.
- After a barrier returns an error, treat the PE group as broken.
- Everything addressed to a remote PE must be a pointer *into the local symmetric heap* (same offset on the target). Stack and `malloc` pointers return `PGX_ERR_BOUNDS`.

## 4. Tests

60 tests in `tests/`: 44 on the loopback, 6 over real TCP sockets (`test_tcp.cpp`), and 10 ordering and correctness tests by Dhruv (`test_litmus.cpp`, `test_veracity.cpp`).

| File | Covers |
|---|---|
| `test_heap.cpp` | symmetric offsets, alloc/free/coalescing, exhaustion, double free, calloc, accessibility, single PE, fixed heap-size granule |
| `test_ops.cpp` | put/get all pairs and sizes, typed variants, local fast path, overlapping local copies, contended atomics, CAS lock, legacy atomic names, every argument error, `pgx_errno` after successful calls, volatile flags, tracing |
| `test_sync.cpp` | barrier with 1 to 8 PEs and 300 epochs, barrier visibility, fence-before-flag litmus, `wait_until` (comparisons, wake-up, timeout), dead peer, barrier timeout, and the **delayed-put loopback**: a non-blocking put is invisible until `quiet`, `barrier_all` completes it and `sync_all` does not, a later put to the same PE is ordered after it |
| `test_rpc.cpp` | local and remote calls, handler runs as the target PE, every RPC error, handler using the one-sided API, RPC/seqlock errors never abort |
| `test_seqlock.cpp` | no torn snapshots with two writers and two readers, validated cache hit/miss, stuck writer times out |
| `test_init.cpp` | the real `shmem_init`/`shmem_finalize` path (single PE from the environment, double init, restart), bad configuration, default abort mode kills the process (forked child) |
| `test_contract.cpp` | a recording `Transport` installed in a `Runtime`: `Start` once, `Shutdown` once, blocking flag, `old` never null, `quiet` forwarded |
| `test_tcp.cpp` | the TCP transport, one forked process per PE on 127.0.0.1: data up to 4 MiB between all pairs, atomics, barriers, non-blocking puts and `quiet`, data-fence-flag ordering, RPC truncation and a handler that calls back into its caller, a dead peer not failing calls to healthy peers, errors for a dead peer, a short deadline on an idle connection |

Results on macOS arm64:
- The 44 loopback tests: release 44/44 in 40 consecutive runs, and in 10 runs with 8 busy CPU hogs running.
- The 60-test suite passes in release and with AddressSanitizer + UBSan on clang and on GCC 16; ThreadSanitizer (clang) passed the 50 tests that existed when it was run; the 6 TCP tests pass 15 of 15 consecutive release runs.
- Mutation checks: breaking `fetch_add` atomicity, the barrier wait, free-block coalescing, the seqlock's version re-check and writer turn-taking, the barrier's quiet, the blocking flag, the null-`old` fix, the one-time Shutdown, the heap granule, and `pgx_call` aborting each made a test fail. The `memmove` fix is only visible under AddressSanitizer.

Demo app: `./build/config_table --loopback 4 --mode cached|seqlock|rpc` (see the header comment of `apps/config_table.cpp`). With a transport, run one process per PE with `--real`. Its `ns_per_read` on loopback measures thread contention, not network cost.

**Reviews already done.** Two independent reviews (a requirements audit and an end-to-end test and refactoring pass) found problems that were then fixed:
- the stub could not be replaced by a backend inside the library archive;
- a transport could receive a null `old` for atomics, and `Shutdown` ran twice;
- requests could reach the handler before the transport was installed (hence `Start()`);
- heap size depended on the host's page size;
- the seqlock writer lacked a release fence, local copies used `memcpy` on overlapping ranges, and `wait_until` burned CPU while waiting;
- `pgx_call` and the seqlock functions aborted the process on ordinary errors;
- the loopback could not tell `quiet`, `barrier_all` and `sync_all` apart (hence the delayed mode);
- the handoff document claimed things that were not true.
Contract changes from these fixes are listed in `CHANGELOG-contract.md`.

**Not tested:** any real network (the loopback applies operations on the caller's thread, so it says nothing about TCP ordering or latency), 4-byte atomics against a real peer of different endianness, WSL2/Linux, more than 8 PEs in the shipped suite (16 were tried by hand during review), and malloc calls with different sizes on different PEs (undefined, not detected).
**ThreadSanitizer caveat:** on macOS TSan does not see races inside `memcpy`, so "TSan clean" says nothing about races on put/get data. Run the TSan build on WSL2/Linux; that is part of Dhruv's acceptance check. The seqlock torn-read test is skipped under TSan because it races on the payload by design.

Rough hot-path cost on the loopback (macOS arm64, release): local 8-byte put about 6 ns, get 4.5 ns, fetch_add 4.4 ns, 1 MiB local put 13 us. Library size about 98 KB (`.a`). These are not benchmark results, only a check that the API wrapper adds nothing noticeable.

## 5. Decisions and references

D5 (OpenSHMEM-compatible API), D6 (environment configuration, partly: parsing is M4), D7 (heap only, offsets), D8 (consistency model, rules in `PLAN.md` 5.3), D9 (dissemination barrier), D10 (error modes), D11 (remote procedures), D12 (coherent reads), D21 (code economy: one X-macro for all typed variants, one `OpHandler` for all transports). Sources to cite for the Basis lines are in `PLAN.md` 12.1. The OpenMPI man page for `shmem_malloc` confirms that malloc/free end in a barrier and that free must make the block reusable.

## 6. Known issues, limits, gotchas

- **Timeouts abort by default.** Barrier and `wait_until` use `PGASNET_TIMEOUT_MS` (default 30 s, one deadline per barrier). The spec's `wait_until` waits forever, so a legitimately long wait needs `PGASNET_TIMEOUT_MS=0`. In abort mode a timeout in a `shmem_*` call kills the process. Functions that return a `pgx_err` (`pgx_call`, `pgx_register_handler`, `pgx_seq_*`) never abort. Deadlines for put/get/atomics/RPC belong to the transport.
- **A barrier failure takes up to the full timeout to reach PEs that are not adjacent to the dead one** (no failure propagation). After a barrier error treat the group as broken.
- A blocking put returns after the target applied it (stronger than the spec). `shmem_fence` does nothing and relies on transports preserving per-pair order. Because a barrier signal is ordered after earlier puts to the same PE, `sync_all` happens to complete puts to the PEs it signals directly. It guarantees nothing for the others, so use `barrier_all` (or `quiet`) when you need completion.
- `shmem_init` after `shmem_finalize` is allowed. Concurrent first calls to `shmem_init` are not supported.
- Typed put/get do not check element alignment (the spec does not ask for it); atomics and `wait_until` do.
- `shmem_malloc` with different sizes on different PEs silently breaks symmetry (undefined in the spec too).
- Seqlock: payload size is not checked against the block's allocation, only against the heap. Allocate blocks with `shmem_calloc(1, PGX_SEQ_HEADER + n)`.
- In the loopback, a helper thread you start inside a PE has no PE bound to it, so its `shmem_*` calls fail with `PGX_ERR_NOT_INIT`. Real mode has no such limit.
- Local put/get use `memmove`, so overlapping ranges inside the heap are fine.
- `shmem_malloc(0)` returns a minimum-size block (the spec leaves room for NULL).
- No `shmem_realloc`/`align`, no static or global symmetric data, no strided or floating-point types, no collectives beyond the barrier.
- The barrier assumes a peer is at most one barrier ahead (true by construction). A peer with a different PE count is not detected here: the transport's handshake must reject it.
- Block alignment is 64 bytes, so atomics on separately allocated variables never share an x86 cache line. Apple M-series uses 128-byte lines, so false sharing between neighbours is still possible there. Worth a line in the cause analysis if contention results look odd.
- `PGASNET_TRACE` marks only the initiating thread. Target-side timestamps are the transport's job (M7). Trace buffers live until `pgx_trace_reset`, so a long run with tracing on grows memory (about 64 bytes per remote operation).
- The library exports all its C++ symbols (no `-fvisibility=hidden` yet) and has no `install()` rule.
- The legacy names (`fadd`, `finc`, `cswap`, `swap`) exist because the assignment's man pages use them. The heap-size variable is `SHMEM_SYMMETRIC_SIZE` only; those man pages mention other names.
- `-fno-strict-aliasing` is on for the library: the heap is raw memory accessed through several integer types.

## 7. What the receivers do next

1. **Everyone:** read the three contract headers (about 20 minutes) and the 2026-12-01 entries in `CHANGELOG-contract.md`, then say yes or what must change. The contract is **draft v2, not frozen**: the freeze takes effect when both of you say yes. After that, changes need all three of us and a line in the changelog.
2. **Vandan:** build the TCP backend against `transport.h` (M1 to M4). You can test it on 127.0.0.1 with a small fake `OpHandler` first, then with the real `Runtime`. To plug in, define `ConfigFromEnv` and `MakeTransport`.
3. **Dhruv:** build the harness, baselines and litmus tests against the public headers and the loopback fabric (W3 to W5), and get this code building and passing on WSL2.
4. **Neeraja:** report sections (N12), poster (N14), demo lead (N13). When a transport exists: run the config-table app with `--real` across processes, and help debug integration.

## 8. Acceptance checklist (receiver runs this)

- [ ] Clean clone of branch `mini2-handoff`, then the build commands in section 2 succeed with no warnings (macOS or WSL2).
- [ ] `./build/pgasnet_tests` prints `60 tests, 0 failed checks`.
- [ ] Run it 20 times in a loop: no failures (`for i in $(seq 20); do ./build/pgasnet_tests || break; done`).
- [x] The same under `-DPGASNET_SANITIZE=thread` and `address` on WSL2; unsuppressed TSan reports one cross-process race, and the suppressed run passes 60/60. See `HANDOFF-eval.md`.
- [ ] Read `src/transport.h` and `include/shmem.h`; write down anything unclear or wrong.
- [ ] **Dhruv only:** the tests pass on WSL2 with g++ 13 or clang 16+. Note any compiler flag or warning problems here.
- [ ] **Vandan only:** a 20-line program of yours, written against `transport.h`, compiles and can call into `OpHandler` (start from `tests/test_contract.cpp`).
- [ ] `ctest --test-dir build` passes (the 60 tests plus the config-table app in its three modes).

## 9. Hours log

| Package ID | Estimated h | Actual h |
|---|---|---|
| N1 | 3 | |
| N2 | 4 | |
| N3 | 4 | |
| N4 | 6 | |
| N5 | 5 | |
| N6 | 3 | |
| N7 | 4 | |
| N8 | 5 | |
| N9 | 2 | |
| N11 | 4 | |
| D12 coherent reads (extra) | n/a | |
| Review fixes (extra) | n/a | |

---

Evidence-based acceptance: Vandan and Dhruv each ran the WSL2/Mac and three-host
acceptance checks recorded in `HANDOFF-eval.md` and
`ROUTER-SESSION-RESULTS.md`. Formal signatures/dates still require the two
receivers to enter their own acknowledgement; no signature is fabricated here.
