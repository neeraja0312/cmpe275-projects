# Observations, causes, and evidence

| ID | Observation | Hypothesized cause | Refuting test | Evidence | Verdict |
|---|---|---|---|---|---|
| O-01 | E1 latency is flat for tiny payloads and grows linearly for large payloads. | One network round trip dominates small messages; link bandwidth dominates large messages. | Repeat on a faster link and compare the slope. | `cross-e1.csv`, `iperf3-cross-host-2026-12-07.txt` | confirmed for this network |
| O-02 | 16 MiB transfers are about 94 Mbit/s. | The wired path is limited to about 94 Mbit/s. | Replace the path/NIC and rerun `iperf3` and E1. | Pairwise `iperf3`, E1 16 MiB rows | confirmed for this session |
| O-03 | Increasing NBI pipeline depth helps 8 B and 4 KiB puts but not 64 KiB puts. | Batching amortizes round trips until the link is saturated. | Compare with a higher-bandwidth path or packet trace. | `cross-e2.csv` | supported, not isolated |
| O-04 | Remote atomics are hundreds of microseconds; the owner is near-local speed. | Remote callers pay the network round trip; the owner updates its own heap. | Move the counter owner or use a local-only control. | `cross-e3.csv`, E9 output | confirmed |
| O-05 | Three-host barriers are slower than localhost barriers. | Barrier rounds include network delay and WSL2 path overhead. | Instrument each dissemination round separately. | `cross-e4.csv`, co-located summary | plausible, not isolated |
| O-06 | The co-located central-server visibility path is about twice PGAS. | The server path adds an extra request/poll hop. | Compare equal-hop paths with packet timestamps. | co-located E5 rows | supported |
| O-07 | Cross-host PGAS and central-server E5 values differ substantially. | The central-server run includes a WSL2 reader while PGAS E5 is Mac-to-Mac. | Run both topologies on the same two hosts. | `cross-e5.csv`, `cross-e5-server.csv` | not comparable; do not ratio |
| O-08 | RPC beats get-and-sum for large tables. | RPC returns a small result instead of moving the full table. | Change the returned result size or computation. | `cross-e10.csv` | confirmed for tested sum |
| O-09 | E9 accepted exactly the global limit but distribution was uneven. | The counter owner wins local atomic races before remote requests arrive. | Rotate the counter owner and repeat. | E9 text evidence | confirmed |
| O-10 | Cached config-table reads had no torn/backwards/errors, but readers saw few generations. | The writer completed most updates before readers observed the table. | Start readers concurrently with a slower writer. | final cached config-table text | confirmed limitation |
| O-11 | TSan reported one rare SendAll/heap ordering race; the broad suppression makes the aggregate run pass. | Cross-process happens-before is invisible to TSan; a real transport race is not fully ruled out. | Fix/annotate synchronization or reproduce under a narrower suppression. | raw TSan log and suppressed log | unresolved caveat |
| O-12 | Cross-host evidence covers three PEs only. | Hardware/session availability limited the topology. | Run E6 with 6 PEs across hosts. | `evaluation-3-discussion.md` | explicit scope limit |
