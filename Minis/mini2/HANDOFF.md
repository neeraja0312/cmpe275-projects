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

The **core** is finished, tested on one machine and across the three-laptop TCP session, and pushed on the branch `mini2-handoff`. It is everything that does not need a network plus the TCP-backed runtime:

- The public OpenSHMEM-style API (`work/include/shmem.h`): allocate shared memory, `put`, `get`, atomics, `fence`, `quiet`, barrier, `wait_until`.
- Extensions (`work/include/pgasnet/pgx.h`): remote procedure calls, consistent reads of shared blocks (`pgx_seq_*`), error handling, tracing.
- A **loopback fabric** that runs several PEs as threads of one process, so the whole thing can be tested without a network.
- 60 automated tests (44 on the loopback, 6 over real TCP sockets, 10 ordering and correctness tests by Dhruv), the demo apps `config_table`, `workclaim` and `netcheck`, and a benchmark and baseline kit in `work/bench/`.

The TCP transport is implemented in `work/src/transport_tcp.cpp`, and the three-laptop run is complete. The remaining uncertainty is the documented WSL2 TSan race; it must not be described as a clean sanitizer pass.

Try it (about 15 seconds to build):

```bash
cd Minis/mini2/work
cmake -S . -B build -DCMAKE_CXX_COMPILER="$(brew --prefix llvm)/bin/clang++"   # macOS; WSL2: see section 7
cmake --build build -j
./build/pgasnet_tests                              # expect: 60 tests, 0 failed checks
./build/config_table --loopback 4 --mode cached    # demo: 4 PEs as threads, every read self-checked
```

## 4. What is left, and the order

The implementation and router-session work are complete. Remaining work is submission and evidence hygiene:

1. Push the latest commit and verify all team members have the same `git log -1`.
2. Complete `RULES-TABLE.md`, `CONTRIBUTIONS.md`, the claims ledger, OCE entries, citations, and AI-use disclosure.
3. Refresh the individual handoffs so they no longer describe the network, E9, baseline, or rules-table work as pending.
4. Decide how to present the known WSL2 TSan 59/60 result: investigate if time permits; otherwise document the exact race and the cross-process ordering limitation as unresolved.
5. Run the final packaging checks from `INSTALL.md`; exclude build directories and third-party libraries.

No additional router session is required for E1-E10, E9, `config_table`, `workclaim`, `netcheck`, or `iperf3`. Optional work is gRPC, SOS, E6/E7/E11/E12/E13, and a TSan investigation.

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

Status on Dec 8, 2026: the core, TCP transport, evaluation kit, three-laptop correctness session, cross-host benchmarks, E9, central-server E5, pairwise network baselines, co-located benchmark run, WSL2 verification, and fresh-clone smoke test are recorded. The remaining work is documentation, final packaging, and the known TSan disposition.

- [x] Core (API, heap, put/get/atomics, barrier, RPC, loopback, 44 tests) and coherent reads
- [x] TCP transport written (Vandan, Dec 7), reviewed, fixed and covered by 6 tests over real sockets (see [handoff/REVIEW-transport.md](handoff/REVIEW-transport.md))
- [x] Config-table demo app (runs on loopback)
- [x] Core handoff written
- [ ] Contract v2 acceptance explicitly recorded by Vandan and Dhruv (implementation is frozen; record the sign-off)
- [ ] Core handoff acceptance explicitly recorded by both (tests are run; record the sign-off and TSan exception)
- [x] TCP transport and failure detection (Vandan), tested on one machine
- [x] TCP transport run across the three laptops
- [x] Benchmark harness, baselines, litmus and veracity tests, scripts (Dhruv), checked on macOS
- [ ] Rules table (WSL2 results and the three-device run are recorded; rules table document still needs completion)
- [x] Work-claim app (Dhruv)
- [x] Rate-limiter app (Vandan), including cross-host E9 run
- [x] First end-to-end run over TCP on one machine
- [x] Router session: all three laptops
- [x] Benchmarks run for the report (cross-host and co-located, labelled); cause analysis and claims ledger remain
- [ ] Report, poster, demo
- [x] `INSTALL.md` written and verified on a clean machine
- [ ] Final zip built, inspected, and uploaded to Canvas
