# Task file: evaluation, environment and tests (Dhruv, Windows)

Read `HANDOFF.md` (the project overview, 10 minutes) first, then this file. Everything you need is in the repo.
Questions about the core: ask Neeraja. About the transport: Vandan. Decisions that change a header: tell everyone first.

## Your job in one paragraph

You make sure everything **runs on your machine (WSL2 on Windows)**, then you build everything that **measures and checks** the library: a benchmark harness, baselines to compare against, tests derived from the OpenSHMEM rules, and scripts that run it all with one command. The assignment is graded on quantitative evidence with causes, so your results are what the report and the poster are built from. Optional extras: the work-claim demo app and a gRPC transport.

## What you can rely on

- The finished core: public API in `work/include/shmem.h` and `work/include/pgasnet/pgx.h`. **Write against these headers only.**
- **`pgasnet/loopback.h`**: `RunLoopback(n, options, fn)` runs `n` PEs as threads of one process. Everything you write can be developed and debugged on it before the real transport exists. `options.delay_nbi_puts = true` holds non-blocking puts until `quiet`, which is what you need for ordering tests. `ctl.Kill(pe)` simulates a crash.
- **`work/apps/config_table.cpp`** is the pattern for a program that runs on loopback by default and as separate processes with `--real`. Copy its structure for benchmarks and apps.
- **`work/tests/test_util.h`**: the test harness (`TEST`, `CHECK`, `CHECK_ERR`). New `work/tests/*.cpp` files are picked up automatically.
- `work/bench/*.cpp` and `work/apps/*.cpp` become executables of the same name automatically. No CMake edits needed.
- Vandan is writing the TCP transport at the same time. Until it exists, real-network numbers do not exist; loopback numbers are **co-located** and must be labelled that way.

## Files you will create

| File | What |
|---|---|
| `work/bench/*.cpp` | benchmark harness and one program per experiment, plus the baselines |
| `work/tests/test_litmus.cpp`, `test_veracity.cpp` | ordering and correctness-at-scale tests |
| `handoff/RULES-TABLE.md` | the rules table (below) |
| `work/scripts/run_tests.sh`, `run_bench.sh`, `plot.py` | one-command runners and plotting |
| `work/apps/workclaim.cpp` | the work-claim demo app |
| `work/data/*.csv` | raw results (tracked by git on purpose) |
| `handoff/HANDOFF-eval.md` | your handoff, from `HANDOFF-TEMPLATE.md`, when done |

## Steps

**Step 0: read and build (1 hour).** Read `HANDOFF.md`, the assignment `mini2-dist-memory.md`, `handoff/HANDOFF-core.md`, `shmem.h`, `pgx.h`. Then do Step 1 and run the tests.

**Step 1: WSL2 and the core on your machine (W1). Do this first: everything else depends on it.**
1. Windows 11 22H2 or later. In PowerShell: `wsl --install -d Ubuntu`.
2. Turn on mirrored networking so other laptops can reach WSL2: put this in `%UserProfile%\.wslconfig`, then run `wsl --shutdown` and reopen Ubuntu:
   ```
   [wsl2]
   networkingMode=mirrored
   ```
3. Allow inbound connections for the port you will use in Windows Firewall, **and** in the Hyper-V firewall (see Microsoft's WSL networking documentation). Set the Ethernet network profile to **Private**.
4. In Ubuntu: `sudo apt install build-essential cmake g++-13 iperf3 netcat-openbsd`.
5. Build and test the core exactly as in `HANDOFF.md` section 3, but with `-DCMAKE_CXX_COMPILER=g++-13`. Expect `60 tests, 0 failed checks`. **Tell Neeraja at once about any warning, error or failure**, with the exact output; the code has only been built on macOS so far.
6. Build again with `-DPGASNET_SANITIZE=thread` in a separate folder and run it. **This is the check that matters most for you:** on macOS, ThreadSanitizer cannot see races inside `memcpy`, so your Linux run is the real test for data races. (The seqlock torn-read test is skipped under TSan on purpose.) Report the result.
7. Check the network between laptops: `nc -l 5000` on one, `nc <ip> 5000` on another. Note that Windows blocks `ping` by default; that does not mean the network is broken. Use `iperf3 -s` / `iperf3 -c <ip>` for bandwidth.

**Step 2: benchmark harness (W3).** In `work/bench/`. Requirements (from `PLAN.md` section 8.4):
- Warm-up iterations discarded; at least 30 trials or 10-second runs; report **median, p95, p99, mean, standard deviation and a 95% confidence interval**, never only the mean.
- Every run writes a CSV row set to `work/data/` with: experiment id, operation, transport, message size, number of PEs, host names, trial number, value, unit. Record machine info beside it (CPU, RAM, OS, compiler, git commit).
- **No hand-edited numbers**: plots come from the CSVs by script. Every figure in the report must trace to a CSV.
- Programs run under loopback by default and as separate processes with `--real`, like `config_table`.
- Experiments to implement (full list in `PLAN.md` section 8.3): **E1** put/get latency by size (8 B to 16 MB); **E2** throughput with `put_nbi` + `quiet` by pipeline depth; **E3** atomics, contended and uncontended; **E4** barrier time by number of PEs; **E5** PGAS versus the central-server baseline (below); **E10** one-sided operation versus remote procedure call, for the same job, swept over payload size (where does the RPC win?).
- Start with E1, E3 and E4 on loopback to debug the harness. Numbers that go in the report are taken on the router network only.

**Step 3: baselines (W4).** Small programs in `work/bench/` that give the comparison points:
- A raw TCP echo server and client (latency floor), and later a gRPC echo.
- A **central-server "cache model"**: one process holds key-value data in memory; clients `set` and `get` over TCP. It is a measurement tool we write ourselves, not a dependency, and it must not use any cache, queue or database product. E5 measures how long a write by A takes to be seen by B in our design (A puts into B's memory, B waits locally) versus through the server (A sets, B polls).
- `iperf3` numbers for each pair of laptops (bandwidth ceiling).

**Step 4: the rules table (W10).** `handoff/RULES-TABLE.md`, one row per rule, columns: **rule | source | how our code enforces it (file and function) | which test checks it**. Sources are the OpenSHMEM specification and the OpenMPI/OSHMEM man pages the assignment links (`https://docs.open-mpi.org/en/main/man-openshmem/`), read for concepts and rules only (never copy their code). Cite the exact section or page. Seed list in `PLAN.md` section 5.6: init once; `shmem_malloc` is collective and ends in a barrier; PE and address bounds; alignment of atomics; what `wait_until` means; what the spec leaves undefined. This table feeds step 5 and an appendix of the report.

**Step 5: tests derived from the rules (W5).** New files in `work/tests/`:
- `test_litmus.cpp`: message passing (data, `fence`, flag; reader waits for the flag, then sees all the data), run many times; **negative cases** that show what *can* go wrong without `quiet` or `fence` (use `delay_nbi_puts` on loopback now, the TCP transport later).
- `test_veracity.cpp`: correctness at scale: checksums and counters across 2, 3 and 6 PEs, repeated runs, no lost updates.
- Each test says in a comment which rule from the table it checks.

**Step 6: scripts (W7).** In `work/scripts/`: `run_tests.sh` builds and runs all tests (release, and sanitizers if asked) with one command; `run_bench.sh` runs every benchmark and writes the CSVs and the machine-info file with one command; `plot.py` makes the figures from the CSVs only. (Python and matplotlib are measurement tools, not part of the shipped library.) Dry-run both scripts on loopback before the router session, because there will be little time on the real network.

**Step 7: work-claim app (W6).** `work/apps/workclaim.cpp`: a table of jobs in shared memory; every PE claims jobs with `shmem_long_atomic_compare_swap`; the program checks every job was claimed exactly once. Model it on `config_table.cpp`. This shows the "no message queue needed" point of the assignment.

**Step 8 (optional, only if the rest is done): gRPC backend (W2).** `work/proto/pgasnet.proto` and `work/src/transport_grpc*.cpp`, built only with `-DPGASNET_WITH_GRPC=ON`, implementing the same `Transport` interface (`work/src/transport.h`, rules in its comments) and calling the same `OpHandler`. It must never become a required dependency. It enables experiments E7 and E11 (TCP versus gRPC: speed and footprint).

**Later: the report parts you own (W8).** Methodology, results, scaling and correctness at scale, footprint comparison, adoption cost, limitations. You also merge everyone's cause-analysis entries (**observation, cause, evidence, verdict, reference**, see `PLAN.md` section 8.5) into one table and keep the claims ledger (every claim in the report points to a CSV and a source).

## Honesty rules for results (the greensheet is strict here)

- Report negative results. If PGAS loses somewhere, say so and explain why.
- Label every number: **co-located (loopback or one machine)** or **cross-host (router)**.
- Record the hardware: the Macs are fanless (thermal throttling is possible), WSL2 adds overhead, USB Ethernet adapters vary. These are threats to validity and belong in the report.
- WiFi must be off during router measurements; check which interface is in use.
- Never alter a number by hand. If a result looks wrong, find out why and write the explanation down.

## Done means

- [ ] Core builds and passes 60/60 on WSL2 with g++ 13+, and under ThreadSanitizer and AddressSanitizer; results reported to Neeraja.
- [ ] Network between the three laptops checked (`nc`, `iperf3`).
- [x] Harness, baselines, rules table, litmus and veracity tests, scripts, work-claim app written and committed; exact rules-table citations remain to be verified.
- [ ] `run_tests.sh` and `run_bench.sh` run end to end with one command on loopback.
- [ ] `HANDOFF-eval.md` written and another person has run its checklist.
- [ ] Hours logged in `handoff/CONTRIBUTIONS.md`.
