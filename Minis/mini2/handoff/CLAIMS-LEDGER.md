# Claims ledger

Every quantitative or correctness claim used in the report must point to raw
evidence and a cause/OCE entry. Do not replace these values with hand-edited
numbers.

| ID | Claim | Evidence | Cause/OCE | Status |
|---|---|---|---|---|
| C1 | Cross-host 8 B put/get is about 0.4–0.5 ms; 16 MiB is about 1.43 s. | `work/data/cross-e1.csv`, `report/figures/cross-summary.csv` | O-01 | verified |
| C2 | Large transfers reach about 94 Mbit/s, the measured network ceiling. | `work/data/iperf3-cross-host-2026-12-07.txt`, cross-E1 CSV | O-02 | verified |
| C3 | Deep `put_nbi` pipelines reduce per-put overhead until the link is saturated. | `work/data/cross-e2.csv` | O-03 | verified |
| C4 | Remote atomics cost about one network round trip; the owner is much faster. | `work/data/cross-e3.csv` | O-04 | verified |
| C5 | Three-host barrier median is about 755 µs. | `work/data/cross-e4.csv`, `report/figures/cross-summary.csv` | O-05 | verified |
| C6 | Co-located central-server visibility is about 2.1× slower than PGAS visibility. | co-located `summary.csv`, `baseline-tcp.csv` | O-06 | verified |
| C7 | Cross-host central-server E5 is not directly ratio-comparable with PGAS E5 because the server run uses the WSL2 reader. | `work/data/cross-e5-server.csv`, `cross-e5.csv` | O-07 | verified limitation |
| C8 | Remote RPC wins over fetching and summing large tables. | `work/data/cross-e10.csv` | O-08 | verified |
| C9 | E9 accepted exactly 1000 of 2100 requests with zero errors. | `work/data/e9-ratelimit-cross-host-2026-12-07.txt` | O-09 | verified |
| C10 | Cross-host config-table readers saw no torn/backwards/error results. | `work/data/final-cross-config-table-cached-2026-12-08.txt` | O-10 | verified |
| C11 | Release and ASan/UBSan pass 60/60; unsuppressed TSan reported one race, while the suppressed run passed 60/60. | `work/data/wsl2-verification/` | O-11 | verified with caveat |
| C12 | No claim is made about scaling across machines beyond three PEs. | `report/evaluation-3-discussion.md` | O-12 | verified limitation |
