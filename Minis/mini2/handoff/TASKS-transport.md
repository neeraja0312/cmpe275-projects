# Task file: the TCP transport (Vandan, Mac)

Read `HANDOFF.md` (the project overview) first, 10 minutes, then this file. Everything you need is in the repo; you should not have to ask for context.
Questions about the core: ask Neeraja. About evaluation or WSL2: ask Dhruv. Decisions that change a header: tell everyone first.

## Your job in one paragraph

The core library is finished but can only run PEs inside one process. You write the **transport**: the code that carries requests between processes (and computers) over **TCP sockets**, keeps them in order, and notices when a peer dies. When you are done, `shmem_init()` works with several PEs started as separate processes, and the same core tests and demo app run over real sockets. **No libraries**: only the C++ standard library and POSIX sockets/threads (the assignment makes a small footprint the top grading priority).

## What you can rely on

- The core calls your code through **`work/src/transport.h`**. It lists every method, with the rules in the comments. Read the whole file (90 lines).
- **`work/src/loopback.cpp`** is a complete, working `Transport` (it just calls the other PE directly). Use it as the reference for what each method must do and which errors to return.
- **`work/tests/test_contract.cpp`** shows how to install a `Transport` into a `Runtime` and drive it.
- The target side is already written: when a request arrives you call the matching `OpHandler` method (`ApplyPut`, `ApplyGet`, `ApplyAtomic`, `ApplyCall`, `OnBarrierSignal`, `HeapSlice`) and send its result back.
- Error codes are `pgx_err` in `work/include/pgasnet/pgx.h` (`PGX_ERR_UNREACHABLE`, `PGX_ERR_TIMEOUT`, `PGX_ERR_PROTO`, ...).

## Files you will create

| File | What |
|---|---|
| `work/src/transport_tcp.cpp` (and `.h` files next to it) | the transport, `ConfigFromEnv`, `MakeTransport` |
| `work/tests/test_tcp*.cpp` | your tests |
| `work/apps/ratelimit.cpp` | the rate-limiter demo app |
| `handoff/HANDOFF-transport.md` | your handoff, from `HANDOFF-TEMPLATE.md`, when done |

**Naming matters:** any file `work/src/transport_<something>.cpp` makes CMake drop the single-PE stub automatically. Do not edit `CMakeLists.txt` for this. Do not edit the core files (`runtime.cpp`, `api.cpp`, ...); if you believe the core must change, tell Neeraja with the reason.

## Rules your code must obey (from `transport.h`)

1. **Order:** all requests from one PE to one other PE (puts, gets, atomics, calls, barrier signals) are applied at the target **in the order they were sent**. One TCP connection per ordered pair, served by one thread at the target, gives you this for free. The barrier and `shmem_fence` depend on it.
2. **`Put(blocking=true)`** returns after the target applied the data. **`Put(blocking=false)`** may return earlier but must not need `src` afterwards. **`Quiet()`** returns when every earlier put to every PE has been applied (count outstanding acks), or with the first error.
3. **`Atomic`:** `old` is never null. Widths are 4 or 8 bytes. Operations are `FetchAdd`, `CompareSwap`, `Fetch`, `Swap` (operand meanings are in the comment in `transport.h`).
4. **`Call`:** returns the handler's reply in `out`. If the reply is longer than `out_cap`, the target returns `PGX_ERR_TRUNCATED`; send back at most `out_cap` bytes plus the full length.
5. **Deadlines are yours:** the core enforces `Config.timeout_ms` only for barriers and `wait_until`. `Put`, `Get`, `Atomic`, `Call` and `Quiet` must return `PGX_ERR_TIMEOUT` or `PGX_ERR_UNREACHABLE` on their own, never hang.
6. **`PeerAlive(pe)`:** non-blocking and cheap (the barrier calls it in a loop). It must not call back into the runtime.
7. **`Start()`** is called once, right after the core installs your transport. Hold back incoming requests until then. **`Shutdown()`** may be called more than once and must stop every thread that calls into the `OpHandler`.
8. **Bulk data:** for large puts use `OpHandler::HeapSlice(off, n, &err)` and `recv()` straight into the heap; for large gets `send()` straight from it. For `n <= 8` use `ApplyPut`/`ApplyGet`: they keep aligned 4- and 8-byte accesses atomic, which flag-style messaging needs.
9. **Handshake:** when two PEs connect, check version, rank, number of PEs, heap size, byte order and architecture. Mismatch gives `PGX_ERR_PROTO`.
10. **Single PE:** `MakeTransport` is only called when `npes > 1`, and `ConfigFromEnv` must return a single-PE configuration when `PGASNET_PEERS` is not set (see `work/stub/init_stub.cpp`, which you are replacing).

## Steps, in order

**Step 0: set up (30 min).** Pull the branch, build and run the tests (commands in `HANDOFF.md` section 3). Read `transport.h`, `loopback.cpp`, `test_contract.cpp`. Write down anything in the contract you disagree with and tell everyone **before** you build on it.

**Step 1: wire format (package M1).** Design the messages. A suggestion (see `PLAN.md` D4): a fixed header with `{magic, version, op, flags, request_id, offset, length}`, then the payload; all integers fixed width and **little-endian**. Message kinds you need: `Hello`, `Put`, `Get`, `Atomic`, `Call`, `BarrierSignal`, `Heartbeat`, and their replies (carrying a `pgx_err`). Put the encode/decode in one small module and unit-test it (round trips, bad input).

**Step 2: connections (M2).** Each PE listens on its own port and opens one outgoing connection to every other PE. Requests go out on your outgoing connection and replies come back on it; at the target one reader thread per inbound connection applies requests in order. Turn on `TCP_NODELAY`. A blocking `Put` waits for its ack. A non-blocking `Put` sends and counts an outstanding ack; `Quiet` waits for the count to reach zero. Split transfers larger than a chunk size (start with 1 MiB; make it a parameter) into several ordered messages. Retry connecting until the deadline, because peers start at different times.

**Step 3: the other operations (M3).** `Get`, `Atomic`, `Call`, `SignalBarrier`, all as request/reply on the same connections. Decision to make and justify in your handoff: run `ApplyCall` inline in the reader thread (keeps ordering, but a slow handler blocks that connection) or on a worker pool (`PLAN.md` D4 suggests a pool, which then needs care to keep order).

**Step 4: configuration and start-up (M4).** `ConfigFromEnv` reads `PGASNET_PEERS` (a file of lines `rank host:port`), `PGASNET_RANK`, `SHMEM_SYMMETRIC_SIZE` (bytes), `PGASNET_TIMEOUT_MS`; without `PGASNET_PEERS` it returns one PE. `MakeTransport` listens, connects to everyone, runs the handshake, and returns the transport. This is the step that makes `shmem_init()` work for several PEs.

**Step 5: failure detection (M5).** A heartbeat thread (start with every 500 ms; mark a peer dead after a few misses; make both numbers configurable and write down why you picked them). A connection error also marks the peer dead. After that, operations to it return `PGX_ERR_UNREACHABLE`, and anything already waiting on it wakes up with that error. `Quiet` must not hang on a dead peer.

**Step 6: tests (M6), built alongside steps 1 to 5.**
- Unit tests for the wire format.
- **The key acceptance test:** run the existing core tests over TCP. The easiest way is a helper like `RunLoopback` (see `include/pgasnet/loopback.h`) that starts N PEs as threads of one process, each with its own TCP transport on 127.0.0.1. If the existing core tests pass unchanged over it, the transport honours the contract. (Neeraja added `tests/test_tcp.cpp` with 6 process-based tests that check the main contract rules; extend them rather than starting over.)
- Multi-process test: a script that starts N processes with `PGASNET_PEERS` and `PGASNET_RANK` set, each running `shmem_init()`, for example `./build/config_table --real` (see its header comment).
- Failure tests: kill one process mid-run; the others must get `PGX_ERR_UNREACHABLE` within the deadline, not hang.

**Step 7: the rate-limiter app (M8).** `work/apps/ratelimit.cpp`: many PEs increment one shared counter with `shmem_long_atomic_fetch_add` to enforce a global limit. Model it on `work/apps/config_table.cpp`: runs under loopback by default and with `--real` as separate processes, checks its own results, exits non-zero on failure.

**Optional (do after the above):** `PGASNET_TRACE` stage marks in your transport (`PGX_TRACE_MARK()` from `src/trace.h`, M7); a failure-injection demo (M10).

## Practical warnings

- **SIGPIPE:** writing to a closed socket kills the process unless you handle it. Linux: `MSG_NOSIGNAL`. macOS has no such flag: set `SO_NOSIGPIPE` on the socket or ignore `SIGPIPE`.
- Use `SO_REUSEADDR` on the listening socket so quick restarts do not fail with "address in use".
- Never call any `shmem_*` function from your transport threads, and never hold a lock while calling the `OpHandler` that a handler could also need.
- Mac and Windows (WSL2) differ in socket details. Keep to plain POSIX, and ask Dhruv to run your tests on WSL2.
- Compile cleanly: the build uses `-Wall -Wextra -Wpedantic -Werror`.

## Done means

- [x] The core tests and `tests/test_tcp.cpp` pass over TCP; release and ASan/UBSan pass, and WSL2 TSan is documented in `HANDOFF-eval.md`.
- [x] `config_table --real` and `ratelimit --real` run as separate processes and exit 0, including the three-host session.
- [x] Killing a peer gives errors, not hangs, within the deadline.
- [ ] `HANDOFF-transport.md` written (what is done, how to build and test, design decisions with reasons, known limits) and another person has run its checklist.
- [ ] Hours logged in `handoff/CONTRIBUTIONS.md`.

## Report material you own

Write your sections of the report as you go: the transport design, failure handling, the dependency table. For each design choice (message format, one connection per pair, chunk size, heartbeat timing, inline vs pool) say what alternatives you considered and why you chose this one, and cite a source where there is one (`PLAN.md` section 12.1 has a starting list, including the TCP and failure-detection papers). Cause analysis for your subsystem (why is a number what it is, with an experiment that could prove the explanation wrong) is described in `PLAN.md` section 8.5.
