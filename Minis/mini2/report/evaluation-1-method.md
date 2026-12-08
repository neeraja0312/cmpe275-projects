# Evaluation methodology

## Test beds

| Label | What ran | Machines |
|---|---|---|
| **Cross-host** | one PE per laptop over our TCP transport | rank 0 and rank 1: MacBook Air (macOS); rank 2: Windows laptop, WSL2 (Ubuntu 26.04, g++ 13.4, mirrored networking). D-Link DGS-1005G switch, static addresses |
| **Co-located, network** | separate processes over TCP on 127.0.0.1 | one MacBook Air (Apple M5, Homebrew clang 23.1) |
| **Co-located, loopback** | PEs as threads, operations are direct memory accesses | the same MacBook Air |

The switch is a gigabit switch, but **the cross-host network delivered about 94 Mbit/s between every pair of hosts** (`iperf3`, all six directions). The Windows laptop negotiated 100 Mbps. We did not determine why the path between the two Macs was limited too. All cross-host results must be read with this ceiling.

Loopback results measure the library's own overhead. They say nothing about a network and are never compared with network results.

## Measurement procedure

- One **sample** is the mean time of a batch of back-to-back operations; the batch size is stored with every row (`ops_per_sample`). Percentiles therefore describe batch means, not single operations.
- Warm-up samples are discarded. Cross-host runs record 30 samples, co-located runs 50.
- Programs write raw samples to CSV. `scripts/plot.py` computes median, p95, p99, mean, standard deviation and a 95 % confidence interval. No value is edited by hand.
- One cross-host session was held. We did not repeat it, so between-session variation is unknown.

## Comparison points

- **Echo:** a raw TCP request and reply, the latency floor of a path.
- **Central server:** a small in-memory key-value server we wrote (`bench/baseline.cpp`) to stand for the "put it in a cache" design. It is a measurement tool; no cache, queue or database product is used.

## Experiments

| ID | Question | PEs measured (cross-host) |
|---|---|---|
| E1 | put and get time, 8 B to 16 MiB | rank 0 to rank 1 (Mac to Mac) |
| E2 | non-blocking puts with `quiet` every k puts | Mac to Mac |
| E3 | atomic operations, alone and contended | all three |
| E4 | barrier | all three |
| E5 | time from a write until the other side sees it | Mac to Mac (shared memory); see E5 for the server path |
| E9 | global rate limiter | all three |
| E10 | one-sided operation against remote procedure | Mac to Mac |

E6 (scaling across hosts), E7 (design ablations), E11 (TCP against gRPC), E12 (coherence cost under writes) and E13 (another OpenSHMEM implementation) were not run.
