# Handoff: core (Neeraja to Mac teammate and Windows teammate)

Not accepted yet. Each receiver runs section 8 and signs at the bottom.

## 1. What is done

| Package | What | Status |
|---|---|---|
| N1 | Contract headers: `work/include/shmem.h`, `work/include/pgasnet/pgx.h`, `work/src/transport.h` | Draft v1, **freeze pending** (see section 7) |
| N2 | Symmetric heap (`mmap`, lazily committed), deterministic first-fit allocator with coalescing, bounds and alignment checks | Done |
| N3 | API layer: typed `shmem_*` generated from one X-macro list, error modes, `pgx_errno` | Done |
| N4 | Target-side `OpHandler`, initiator routing, local fast path, `PGASNET_TRACE` stage hooks | Done |
| N5 | `fence`, `quiet`, dissemination barrier, `wait_until`, `sync_all` | Done |
| N6 | Remote procedures: `pgx_register_handler`, `pgx_call` | Done |
| N7 | Loopback fabric (`pgasnet/loopback.h`): N PEs as threads of one process, with a kill switch | Done |
| N8 | Core tests | Done: 28 tests |
| N9 | This document | Done |
| N11 | Config-table app | Not started |
| N12 to N14 | Report sections, demo lead, poster | Not started |

Not part of the core on purpose: the TCP backend and `ConfigFromEnv` / `MakeTransport` (M1 to M5), the gRPC backend (W2).
Until those exist, `shmem_init()` with more than one PE fails with `PGX_ERR_UNREACHABLE` (weak placeholders in `src/init_stub.cpp`).

## 2. Build and run

Tested on macOS arm64 with Homebrew LLVM 23.1 and CMake 4.4. **Not yet tested on WSL2: that is part of acceptance.**

```bash
cd Minis/mini2/work
cmake -S . -B build -DCMAKE_CXX_COMPILER="$(brew --prefix llvm)/bin/clang++"   # macOS
# WSL2/Ubuntu:  cmake -S . -B build -DCMAKE_CXX_COMPILER=g++-13   (g++ 13+ or clang 16+)
cmake --build build -j
./build/pgasnet_tests              # all tests, prints "28 tests, 0 failed checks"
./build/pgasnet_tests heap         # only tests whose name contains "heap"
```

Outputs: `build/libpgasnet.a`, `build/libpgasnet.dylib` (`.so` on Linux). Apple's clang is refused by CMake on purpose.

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

**For the Mac teammate (TCP backend).** Everything you need is in `work/src/transport.h`, with the contract in the comments. In short:
- Implement `pgx::Transport` (initiator side). The core calls it only for `pe != own rank`, never for local operations.
- When a request arrives, call the matching `OpHandler` method on the pointer passed to `MakeTransport`, then send its `Err` back unchanged.
- **Ordering:** puts from one source to one target must be applied in issue order. One connection per pair, handled by one thread at the target, gives this for free, and it is what makes `shmem_fence` free.
- **`blocking=false` puts must copy `src`.** `Quiet()` returns when every earlier put is applied.
- **Zero copy:** for bulk transfers use `OpHandler::HeapSlice(off, n, &err)` to `recv()` straight into the heap (put) or `send()` straight from it (get). For `n <= 8` use `ApplyPut`/`ApplyGet`: they make aligned 4- and 8-byte accesses atomic, which flag-style messaging relies on.
- `PeerAlive` must be non-blocking and cheap. It is called while the barrier waits, so it must not call back into the runtime.
- Threading: all `OpHandler` methods are thread-safe and may run concurrently. `OnBarrierSignal` may arrive before the local PE has reached that barrier.
- **Replace the placeholders:** define `pgx::ConfigFromEnv` and `pgx::MakeTransport` (strong definitions override the weak ones in `init_stub.cpp`; no file needs deleting). `MakeTransport` is called only when `npes > 1` and must connect, handshake (version, rank, heap size, endianness, architecture) and start serving before returning.
- Add stage marks with `PGX_TRACE_MARK()` (from `trace.h`) on the initiating thread if you do M7.

**For the Windows teammate (harness, tests, baselines).**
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

28 tests in `tests/` (about 650 lines):

| File | Covers |
|---|---|
| `test_heap.cpp` | symmetric offsets, alloc/free/coalescing, exhaustion, double free, calloc, accessibility, single PE |
| `test_ops.cpp` | put/get all pairs and sizes, typed variants, local fast path, contended atomics, CAS lock, legacy atomic names, every argument error, use before init, tracing |
| `test_sync.cpp` | barrier with 1 to 8 PEs and 300 epochs, barrier visibility, fence-before-flag litmus (3000 rounds), `wait_until` (all comparisons, wake-up, timeout), dead peer, barrier timeout |
| `test_rpc.cpp` | local and remote calls, handler runs as the target PE, every RPC error, handler using the one-sided API |

Results on macOS arm64:
- Release: 28/28 pass, 40 consecutive runs without a failure.
- AddressSanitizer + UBSan: clean. ThreadSanitizer: clean (10 runs).
- Mutation checks: deliberately breaking `fetch_add` atomicity, the barrier wait and free-block coalescing each made tests fail, so the tests are not hollow.

**Not tested:** any real network (the loopback applies operations on the caller's thread, so it says nothing about ordering or latency over TCP), 4-byte atomics against a real peer of different endianness, WSL2/Linux, large PE counts beyond 8, and abort-mode behaviour (tests run in return mode).

Rough hot-path cost on the loopback (macOS arm64, `-O3`): local 8-byte put 6 ns, get 4.5 ns, fetch_add 4.4 ns, 1 MiB local put 13 us. Library size about 90 KB (`.a`). These are not benchmark results, only a check that the API wrapper adds nothing noticeable.

## 5. Decisions and references

D5 (OpenSHMEM-compatible API), D6 (environment configuration, partly: parsing is M4), D7 (heap only, offsets), D8 (consistency model, rules in `PLAN.md` 5.3), D9 (dissemination barrier), D10 (error modes), D11 (remote procedures), D21 (code economy: one X-macro for all typed variants, one `OpHandler` for all transports). Sources to cite for the Basis lines are in `PLAN.md` 12.1. The OpenMPI man page for `shmem_malloc` confirms that malloc/free end in a barrier and that free must make the block reusable.

## 6. Known issues, limits, gotchas

- **Timeouts abort by default.** Barrier, `wait_until` and RPC share `PGASNET_TIMEOUT_MS` (default 30 s). The spec's `wait_until` waits forever, so a legitimately long wait needs `PGASNET_TIMEOUT_MS=0`. In abort mode a timeout kills the process.
- A blocking put returns after the target applied it (stronger than the spec). `shmem_fence` does nothing and relies on transports preserving per-pair order.
- `shmem_malloc(0)` returns a minimum-size block (the spec leaves room for NULL).
- No `shmem_realloc`/`align`, no static or global symmetric data, no strided or floating-point types, no collectives beyond the barrier.
- The barrier assumes a peer is at most one barrier ahead (true by construction). A signal that arrives for a different PE group size is ignored.
- Block alignment is 64 bytes, so atomics on separately allocated variables never share an x86 cache line. Apple M-series uses 128-byte lines, so false sharing between neighbours is still possible there. Worth a line in the cause analysis if contention results look odd.
- `PGASNET_TRACE` marks only the initiating thread. Target-side timestamps are the transport's job (M7).
- The legacy names (`fadd`, `finc`, `cswap`, `swap`) exist because the assignment's man pages use them. The heap-size variable is `SHMEM_SYMMETRIC_SIZE` only; those man pages mention other names.
- `-fno-strict-aliasing` is on for the library: the heap is raw memory accessed through several integer types.

## 7. What the receivers do next

1. **Everyone:** read the three contract headers (about 20 minutes) and say what must change. The freeze is Tue Dec 1 noon, then changes go in `handoff/CHANGELOG-contract.md`.
2. **Mac teammate:** build the TCP backend against `transport.h` (M1 to M4). You can test it on 127.0.0.1 with a small fake `OpHandler` first, then with the real `Runtime`. To plug in, define `ConfigFromEnv` and `MakeTransport`.
3. **Windows teammate:** build the harness, baselines and litmus tests against the public headers and the loopback fabric (W3 to W5), and get this code building and passing on WSL2.
4. **Neeraja:** config-table app (N11) once a transport runs, then report sections.

## 8. Acceptance checklist (receiver runs this)

- [ ] Clean clone of branch `mini2-handoff`, then the build commands in section 2 succeed with no warnings (macOS or WSL2).
- [ ] `./build/pgasnet_tests` prints `28 tests, 0 failed checks`.
- [ ] Run it 20 times in a loop: no failures (`for i in $(seq 20); do ./build/pgasnet_tests || break; done`).
- [ ] Optional: the same under `-DPGASNET_SANITIZE=thread`.
- [ ] Read `src/transport.h` and `include/shmem.h`; write down anything unclear or wrong.
- [ ] **Windows teammate only:** the tests pass on WSL2 with g++ 13 or clang 16+. Note any compiler flag or warning problems here.
- [ ] **Mac teammate only:** a 20-line program of yours, written against `transport.h`, compiles and can call into `OpHandler`.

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

---

Accepted on ____ by ____ (Mac teammate).
Accepted on ____ by ____ (Windows teammate).
