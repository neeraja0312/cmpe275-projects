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

1. **`shmem_finalize` closes a file the application opened** (reproduced with the current transport). `MakeTransport` ends with `CloseFd(&listener)` on its local copy, so `TcpTransport::listener_` still holds the number and `Shutdown()` closes it again. A file opened between `shmem_init` and `shmem_finalize` gets that number, and its buffered data is lost. It truncated benchmark CSVs. Likely fix: set `transport->listener_ = -1` after that close. `bench_pgas` closes its CSV before finalize to avoid it.
2. **`tests/test_init.cpp` did not build with g++ 13** (ignored `freopen` result). Fixed in a separate one-line commit.
3. **g++ 13 sanitizer builds need `-DPGASNET_WERROR=OFF`**: a warning in `tests/test_ops.cpp` (ASan) and `std` fences in `src/seqlock.cpp` (TSan). `run_tests.sh` passes the option.
4. **`tcp_dead_peer_reports_errors_survivors_keep_working` failed once under TSan**, then passed 20 times alone and in the next full run. Cause not investigated.
5. **`run_tests.sh --sanitize` currently exits 1**: in the TSan build, `netcheck` processes exit 66 with a "thread leak" report. The unit tests and ctest pass there. Cause not investigated.

Release and ASan+UBSan: ctest 4/4 and 60/60 tests pass.

The problems first found in the transport's original version (missing `TCP_NODELAY`, failures spreading to healthy peers, lost truncated replies, endless `accept`) are covered by Neeraja's fix, see `REVIEW-transport.md`.
