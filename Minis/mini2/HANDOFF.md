# Mini 2 handoff: start here

This is the working document for the team. It says what the project is, what is already built, what is left, who does what, and in what order. Read it first (about 10 minutes), then your own task file. The project description for the instructor is in [README.md](README.md).

## Who does what

| Person | Role | Your task file |
|---|---|---|
| **Neeraja** | Core library (done), then report sections on the core, poster, demo lead, `INSTALL.md`. Answers questions about the core. | [handoff/HANDOFF-core.md](handoff/HANDOFF-core.md) |
| [handoff/ROUTER-SESSION.md](handoff/ROUTER-SESSION.md) | The ordered checklist for the three-laptop session: connect, first run, failure demo, cross-host benchmarks, what to record | Everyone, at the session |
| [INSTALL.md](INSTALL.md) | Setup reference: same commit everywhere, build, static IPs on our switch, peer file, launcher | Everyone, before the session |
| [handoff/REVIEW-transport.md](handoff/REVIEW-transport.md) | What was found and fixed in the TCP transport, and what is still Vandan's to do | Vandan, then everyone |
| **Vandan** (Mac) | **Transport**: send requests between computers over TCP, keep them in order, detect dead peers. Then the rate-limiter app. | [handoff/TASKS-transport.md](handoff/TASKS-transport.md) |
| **Dhruv** (Windows) | **Evaluation**: get everything running on WSL2, then benchmarks, baselines, tests, the rules table and scripts. Optional gRPC backend and the work-claim app. | [handoff/TASKS-eval.md](handoff/TASKS-eval.md) |

## 1. The project in two minutes

We build a C++ library (`libpgasnet`) that lets processes on several computers share memory the way OpenSHMEM does (PGAS: partitioned global address space). Each process, called a **PE**, owns a slice of memory. Any PE can **write** (`put`), **read** (`get`) or run an **atomic** operation on another PE's slice, and the other PE's application code is not involved. There is no central server, broker, database or cache.

The assignment is [mini2-dist-memory.md](mini2-dist-memory.md). Read it once; it is short. The research question is: *how practical is PGAS-style shared memory in a service environment, compared with caches and remote procedure calls?* We answer it with a library plus measurements on our three laptops.

## 2. The rules that decide our grade

From the assignment and the course greensheet:
- **Languages:** C or C++ (we use C++17), or Python. Never Java, JavaScript, C#, Swift. **No UI.**
- **Communication:** not JSON or web stacks (no REST, no WebSockets). gRPC is allowed as an option.
- **Not allowed anywhere:** message queues, databases, cache servers (Redis and the like), licensed software.
- **No OpenMPI.** We may read how it works (concepts), never use or copy its code.
- **Peer-based, no single point of failure.**
- **The smallest possible dependency footprint is the top grading priority.** The core uses only the C++ standard library and POSIX. Do not add libraries.
- **Test on two or more real computers** on a network (our three laptops, wired through the router, WiFi off). WiFi ad hoc networks are not allowed.
- **Deliverables:** the library (`.a` and `.so`) with tests, a report with citations and a reason for every design decision, a one-slide poster, and a live demo.
- **Graded on** quality, originality, edge cases and honest reporting, **individually**. Embellished or falsified results, copied code, and not taking part in the group work all cost points. Everyone must be able to explain the code they present.

## 3. What is already built

The **core** is finished, tested on one machine, and pushed on the branch `mini2-handoff`. It is everything that does not need a network:

- The public OpenSHMEM-style API (`work/include/shmem.h`): allocate shared memory, `put`, `get`, atomics, `fence`, `quiet`, barrier, `wait_until`.
- Extensions (`work/include/pgasnet/pgx.h`): remote procedure calls, consistent reads of shared blocks (`pgx_seq_*`), error handling, tracing.
- A **loopback fabric** that runs several PEs as threads of one process, so the whole thing can be tested without a network.
- 60 automated tests (44 on the loopback, 6 over real TCP sockets, 10 ordering and correctness tests by Dhruv), the demo apps `config_table`, `workclaim` and `netcheck`, and a benchmark and baseline kit in `work/bench/`.

What is **missing is the network**: no code yet sends a request from one computer to another. That piece is the **transport**. The core talks to it through one header, `work/src/transport.h` (the "contract").

Try it (about 15 seconds to build):

```bash
cd Minis/mini2/work
cmake -S . -B build -DCMAKE_CXX_COMPILER="$(brew --prefix llvm)/bin/clang++"   # macOS; WSL2: see section 7
cmake --build build -j
./build/pgasnet_tests                              # expect: 60 tests, 0 failed checks
./build/config_table --loopback 4 --mode cached    # demo: 4 PEs as threads, every read self-checked
```

## 4. What is left, and the order

Vandan and Dhruv work **in parallel**: neither needs the other to start. Inside each list, the first items come first.

- **Vandan:** wire format, then connections, then the other operations (get, atomics, calls, barrier), then peer-file parsing and start-up. Failure detection after connections work. Tests alongside. Rate-limiter app last.
- **Dhruv:** WSL2 first (and getting the core to build and pass there). Then, in any order: the benchmark harness, the echo and central-server baselines, the rules table. Then the tests that come from the rules table, the scripts, and the work-claim app. gRPC only if there is time.

They meet at three points:
1. **First end-to-end run:** the core tests and `config_table --real` run as separate processes over TCP. Needs Vandan's transport and Dhruv's working WSL2.
2. **Session on the three laptops over the switch:** cross-host correctness and the cross-host benchmark numbers. Follow [handoff/ROUTER-SESSION.md](handoff/ROUTER-SESSION.md); setup details are in [INSTALL.md](INSTALL.md).
3. **Benchmarks:** Dhruv's harness measures Vandan's transport (Saturday in the plan).

Vandan's transport is the critical path: nothing cross-host or measured exists without it. Dependencies, estimated hours and the day-by-day schedule are in [PLAN.md](PLAN.md) sections 6 and 18.

## 5. Words you will see

| Word | Meaning |
|---|---|
| **PE** | A process taking part in the shared memory (one per laptop, or several on one machine for tests). Numbered from 0. |
| **Symmetric heap** | Each PE's slice of shared memory. A block allocated with `shmem_malloc` sits at the same offset on every PE. |
| **put / get** | Write to / read from another PE's heap. **Atomics** (`fetch_add`, `compare_swap`) update a value in one indivisible step. |
| **quiet / fence / barrier** | `quiet`: wait until all my earlier puts have been applied. `fence`: order my puts to one PE. `barrier`: wait until all PEs arrive. |
| **Transport** | The code that carries requests between computers. Ours: TCP (default, no dependencies) and gRPC (optional). |
| **Loopback** | A fake transport that connects PEs inside one process, for tests. |
| **Contract** | The three headers the core and the transports agree on: `shmem.h`, `pgx.h`, `src/transport.h`. |
| **One-sided** | The target PE's application code does not take part in a put or get. |
| **RPC / handler** | Remote procedure call: run a registered function on another PE. |
| **Seqlock** | A version number around a block, so a reader can tell whether it saw a half-written update. |

## 6. How we work

- Work on the branch `mini2-handoff`. Commit small, with messages like the mini1 ones ("Add ...", "Fix ...").
- **Edit only your own files.** If you must change the contract (`shmem.h`, `pgx.h`, `src/transport.h`), tell everyone and add a line to [handoff/CHANGELOG-contract.md](handoff/CHANGELOG-contract.md). The contract is currently **draft v2, not frozen**: the freeze happens when Vandan and Dhruv have read it and agreed.
- Keep the code small: no dead code, no duplicated logic, no new dependencies. The build treats warnings as errors.
- Every feature needs a test or an app that exercises it.
- Raw benchmark data goes in `work/data/` as CSV (git tracks these on purpose). No build outputs and no third-party libraries in git.
- Log your hours in [handoff/CONTRIBUTIONS.md](handoff/CONTRIBUTIONS.md). It becomes the contribution appendix of the report.
- When your part is done, write your handoff from [handoff/HANDOFF-TEMPLATE.md](handoff/HANDOFF-TEMPLATE.md) and have another person run its checklist.
- Use AI as a tool, not a substitute: you must understand and be able to explain what you submit, and the report discloses AI use honestly (PLAN.md section 17).
- Report numbers must come from real runs with the raw data saved. For every result we also say **why** it is what it is (PLAN.md section 8.5).

## 7. Setup

macOS (Apple's clang is rejected on purpose; use Homebrew LLVM):
```bash
brew install cmake llvm
brew install iperf3                 # network baselines (measurement only)
brew install grpc protobuf          # only for the optional gRPC backend
```
Windows: install WSL2 with Ubuntu and turn on **mirrored networking**, then
`sudo apt install build-essential cmake g++-13 iperf3` (needs g++ 13+ or clang 16+). Steps are in [handoff/TASKS-eval.md](handoff/TASKS-eval.md).

Build options (use a separate build folder for each): `-DPGASNET_SANITIZE=address|thread`, `-DPGASNET_TRACE=ON`, `-DPGASNET_WERROR=OFF`, `-DPGASNET_WITH_GRPC=ON`.
Every `work/tests/*.cpp`, `work/apps/*.cpp` and `work/bench/*.cpp` is picked up automatically. A backend named `work/src/transport_<name>.cpp` replaces the single-PE stub by itself.

## 8. Where to read what

| File | What it is | Read it if |
|---|---|---|
| This file | Overview, status, who does what | Everyone, first |
| [handoff/TASKS-transport.md](handoff/TASKS-transport.md) | Step-by-step instructions for the transport | You are Vandan |
| [handoff/TASKS-eval.md](handoff/TASKS-eval.md) | Step-by-step instructions for evaluation | You are Dhruv |
| [handoff/HANDOFF-core.md](handoff/HANDOFF-core.md) | What the core does, how to build and test it, known limits, code map, acceptance checklist | Everyone, second |
| [work/src/transport.h](work/src/transport.h) | The contract between core and transports, rules in comments | Vandan |
| [mini2-dist-memory.md](mini2-dist-memory.md) | The assignment | Everyone, once |
| [PLAN.md](PLAN.md) | Interpretation of the assignment, decisions with reasons, experiments, schedule, report plan | When you need the *why*, or for your report sections |
| [handoff/CHANGELOG-contract.md](handoff/CHANGELOG-contract.md) | Every change to the contract | Before changing a header |
| [handoff/CONTRIBUTIONS.md](handoff/CONTRIBUTIONS.md) | Hours log | Every work session |
| [handoff/HANDOFF-TEMPLATE.md](handoff/HANDOFF-TEMPLATE.md) | Template for your own handoff | When your part is done |

## 9. Status and checklist (update as things change)

Status on Mon Dec 7, 2026 (late afternoon): the core is done. Vandan's TCP transport is in (`work/src/transport_tcp.cpp`) and has been reviewed and fixed (see [handoff/REVIEW-transport.md](handoff/REVIEW-transport.md)). Dhruv's evaluation kit is in (benchmarks, baselines, litmus and correctness tests, work-claim app, scripts; see [handoff/HANDOFF-eval.md](handoff/HANDOFF-eval.md)) and was checked on macOS: `scripts/run_tests.sh` passes, `scripts/run_bench.sh` runs end to end and writes CSVs and figures. Everything so far ran on **one machine**; **nothing has yet run across the laptops**, and no result set for the report has been recorded.

- [x] Core (API, heap, put/get/atomics, barrier, RPC, loopback, 44 tests) and coherent reads
- [x] TCP transport written (Vandan, Dec 7), reviewed, fixed and covered by 6 tests over real sockets (see [handoff/REVIEW-transport.md](handoff/REVIEW-transport.md))
- [x] Config-table demo app (runs on loopback)
- [x] Core handoff written
- [ ] Contract v2 read and agreed by Vandan and Dhruv (this freezes it)
- [ ] Core handoff accepted by both (they run its checklist, including WSL2 and ThreadSanitizer)
- [x] TCP transport and failure detection (Vandan), tested on one machine
- [ ] TCP transport run across the three laptops
- [x] Benchmark harness, baselines, litmus and veracity tests, scripts (Dhruv), checked on macOS
- [ ] Rules table (Dhruv), WSL2 results and the three-device run
- [x] Work-claim app (Dhruv)
- [ ] Rate-limiter app (Vandan)
- [ ] First end-to-end run over TCP on one machine
- [ ] Router session: all three laptops
- [ ] Benchmarks run for the report (cross-host and co-located, labelled), results with causes (PLAN.md section 8.5)
- [ ] Report, poster, demo
- [ ] `INSTALL.md` written and verified on a clean machine; zip built and uploaded to Canvas
