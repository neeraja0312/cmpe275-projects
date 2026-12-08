# Handoff: evaluation (Dhruv to Neeraja and Vandan)

Not accepted yet. State on Mon Dec 7, tested on WSL2 (Ubuntu, g++ 13) on one machine.

## 1. What is done and what is not

| Item | State |
|---|---|
| Benchmark harness and experiments E1, E2, E3, E4, E5, E10 (`work/bench/bench_pgas.cpp`, `harness.h`) | written; **no result set recorded yet** |
| TCP echo and central-server baselines (`work/bench/baseline.cpp`) | written; **not yet run** |
| Ordering and correctness tests (`work/tests/test_litmus.cpp`, `test_veracity.cpp`) | done, passing |
| Work-claim app (`work/apps/workclaim.cpp`) | done, passes on loopback and as separate processes |
| Network correctness checks (`work/apps/netcheck.cpp`) | done |
| Scripts (`work/scripts/`) | `run_tests.sh`, `run_local.sh` run; `run_bench.sh` and `plot.py` **not yet run end to end** |
| Rules table (`RULES-TABLE.md`) | **not written**; the `R-...` names in the two new test files refer to it |
| Report sections, hours log, three-laptop run, gRPC | **not done** |

## 2. Run

```bash
cd Minis/mini2/work
bash scripts/run_tests.sh              # add --sanitize for ASan+UBSan and TSan
bash scripts/run_local.sh 3 build/workclaim --real      # 3 processes over 127.0.0.1
bash scripts/run_bench.sh              # co-located results into data/<host>-<date>/
```

## 3. For integration: open problems

*Status after Neeraja's check on Mon Dec 7, 16:40: problems 1, 2, 3, 5 are fixed, 4 is a test timing flake that was hardened; see the notes in italics below. Also fixed: the scripts now run on macOS (no `timeout` command and no `date -Is` there).*

1. **`shmem_finalize` closes a file the application opened** (reproduced with the current transport). `MakeTransport` ends with `CloseFd(&listener)` on its local copy, so `TcpTransport::listener_` still holds the number and `Shutdown()` closes it again. A file opened between `shmem_init` and `shmem_finalize` gets that number, and its buffered data is lost. It truncated benchmark CSVs. Likely fix: set `transport->listener_ = -1` after that close. `bench_pgas` closes its CSV before finalize to avoid it. *Fixed in `transport_tcp.cpp` (the transport owns the listener and closes it once); `tests/test_tcp.cpp` now checks that finalize leaves the application's descriptors open.*
2. **`tests/test_init.cpp` did not build with g++ 13** (ignored `freopen` result). Fixed in a separate one-line commit.
3. **g++ 13 sanitizer builds need `-DPGASNET_WERROR=OFF`**: a warning in `tests/test_ops.cpp` (ASan) and `std` fences in `src/seqlock.cpp` (TSan). `run_tests.sh` passes the option. *The ASan warning was a GCC false positive on a `std::vector` in the test (now a plain array; GCC 16 + ASan builds with -Werror). For TSan, CMake now adds `-Wno-tsan` with GCC. `-DPGASNET_WERROR=OFF` in the script can stay as a precaution.*
4. **`tcp_dead_peer_reports_errors_survivors_keep_working` failed once under TSan**, then passed 20 times alone and in the next full run. Cause not investigated. *Likely cause: the test slept a fixed 200 ms and then assumed PE2 was already dead, which a slow sanitizer run can miss. The test now waits until the death is noticed before asserting.*
5. **`run_tests.sh --sanitize` currently exits 1**: in the TSan build, `netcheck` processes exit 66 with a "thread leak" report. The unit tests and ctest pass there. Cause not investigated. *Cause: in the `death` check the survivors called `_exit` without `shmem_finalize`, and TSan intercepts `_exit` and checks for unjoined threads. They now call `shmem_finalize` first (it fails at once because the dead PE is known). Zero leak reports in 3 runs.*

Release and ASan+UBSan: ctest 4/4 and 60/60 tests pass.

The problems first found in the transport's original version (missing `TCP_NODELAY`, failures spreading to healthy peers, lost truncated replies, endless `accept`) are covered by Neeraja's fix, see `REVIEW-transport.md`.
