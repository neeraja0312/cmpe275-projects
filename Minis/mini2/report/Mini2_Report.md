# Peer-to-peer distributed shared memory across hosts

## CMPE 275 Mini 2 report

**Team:** Neeraja Buch, Vandan Shah, Dhruv Jain
**Date:** December 2026
**Implementation:** C++17, OpenSHMEM-style API, dependency-free TCP transport

## 1. Summary

We built `pgasnet`, a peer-to-peer shared-memory service layer for processes on
multiple computers. Each processing element (PE) owns a symmetric heap. Other
PEs can put, get, or apply an atomic operation to that heap without the target
application issuing a matching receive. A decentralized barrier, explicit
ordering operations, remote procedures, failure detection, and error-return
modes complete the service-facing interface. The default transport uses only
POSIX sockets, threads, and the C++ standard library. The design has no broker,
cache server, message queue, database, or single coordinator.

The main result is conditional rather than universal. PGAS is practical when an
application needs a small value or the data itself at a known peer and can
accept network round-trip latency. It is not a replacement for an RPC when the
answer is much smaller than the remote data. In our single cross-host session,
an 8-byte put or get cost about 0.4-0.5 ms, while a 16 MiB transfer took about
1.43 s and reached the measured 94 Mbit/s path ceiling. Batching reduced the
cost of an 8-byte non-blocking put from 468 µs to 30 µs, but did not improve a
64 KiB put because the link was already saturated. A remote procedure that
returned an 8-byte sum beat fetching a 16 MiB table by about 850 times.

The work also exposed the cost of ownership and topology. A contended atomic
owned by the local PE completed in under 0.1 µs, while remote callers took 534
and 606 µs. The three-host barrier median was 755 µs. In a controlled
co-located comparison, a central-server visibility path took 23.9 µs versus
11.4 µs for direct PGAS visibility. The cross-host server run used a WSL2
reader, so it is not used to form a cross-host ratio. We report one rare,
unresolved ThreadSanitizer warning rather than calling the implementation
race-free.

## 2. Question and design constraints

The assignment asks whether an OpenSHMEM/PGAS-style shared-memory layer is
practical for service processes, how it compares with server-mediated designs,
and what the dependency and adoption costs are [1]. The project therefore had
four constraints:

1. Build a library with tests, not a UI or a standalone service product.
2. Use peer-to-peer communication with no single point of failure.
3. Test on at least two real computers using a real network.
4. Keep the dependency footprint small and justify every design decision.

OpenSHMEM 1.5 is our semantic blueprint, not a code source [2]. We implement a
deliberate subset and document deviations. The public API includes initialization
and finalization, symmetric allocation, put/get, non-blocking puts and quiet,
atomics, fence, barriers, synchronization, waits, accessibility queries, and
`pgx_` extensions for RPC, coherent reads, errors, and tracing. The rules table
in `handoff/RULES-TABLE.md` maps each rule to the exact OpenSHMEM section/page,
the enforcing function, and its test.

![Peer-to-peer PGAS architecture](figures/fig-architecture.png)

*Figure 1. Each PE owns memory and participates in the transport. The arrows
represent ordered peer connections, not a central server.*

## 3. Design and justification

### 3.1 One-sided memory with an explicit symmetric heap

The heap is reserved at the same logical offset on every PE. Operations carry a
remote PE and an offset, so the wire protocol never sends an uncontrolled host
pointer. Bounds, PE, alignment, initialization, timeout, and peer-liveness
checks are performed in the runtime. Only the symmetric heap is remotely
accessible. Static application data is rejected. This is a deliberate narrower
contract than a full OpenSHMEM implementation and avoids pretending that a
normal process pointer is universally meaningful [2, §3, §§3.1-3.2].

### 3.2 Ordering and completion

One bidirectional TCP connection exists for each unordered PE pair. Each
endpoint serializes sends and has one reader, so requests in each direction
preserve issue order. A blocking put waits for target application and
acknowledgement, which is stronger than the minimum source-copy guarantee in
the OpenSHMEM model. `quiet` waits for outstanding
non-blocking put acknowledgements. `fence` is intentionally minimal because
the transport already preserves per-pair issue order; it does not claim to
provide completion. `barrier_all` performs completion before dissemination,
while `sync_all` does not complete remote updates. These choices follow the
distinction between ordering and completion in [2, §§9.6, 9.9, 9.11].

### 3.3 Failure and peer symmetry

Each PE is both a client and a receiver. Heartbeats and socket failures mark
only the affected peer as unreachable. Pending operations to that peer fail;
operations to healthy peers remain usable. A killed PE's data is not replicated
and is therefore lost. The failure detector is a practical timeout mechanism,
not a proof of failure, consistent with the failure-detector distinction in [9].

### 3.4 RPC and coherent reads

`pgx_call` lets the computation run at the owner and return a compact result.
The config-table application also has cached, seqlock, and RPC modes. Seqlock
reads are an extension because OpenSHMEM's base memory model does not by itself
promise an application-level consistent multiword snapshot. The extension uses
version validation and is discussed separately from the base RMA rules [10].

### 3.5 Dependency and ownership choices

The default TCP backend adds no third-party dependency. The code builds with
CMake and uses POSIX sockets/threads plus the standard library. The optional
gRPC direction was not built, so this report makes no measured claim about
gRPC performance. This is an intentional scope boundary: adding a framework
without a completed, controlled comparison would make the dependency argument
weaker, not stronger.

## 4. Implementation

The implementation is split into a public API, runtime, transport interface,
loopback transport, TCP transport, tests, applications, and benchmark tools.
The TCP wire handshake checks rank, PE count, heap size, byte order, and word
size. Large transfers stream through heap slices; small aligned operations use
the operation protocol. Calls run on workers so a callback cannot block the
reader that must deliver its completion. Shutdown joins readers and workers
before descriptors are closed, preventing descriptor reuse from corrupting
application files.

The shipped test suite covers allocation, bounds, alignment, all-pair put/get,
atomics, barriers, ordering litmus tests, RPC, coherent reads, initialization,
timeouts, and dead peers. The real TCP suite contains six process-based tests.
The three applications are `config_table`, `workclaim`, and `netcheck`; the
rate limiter is the E9 application.

## 5. Methodology

### 5.1 Test beds

The cross-host run used two MacBook Air PEs and one Windows laptop running
Ubuntu under WSL2 with mirrored networking. The hosts were connected through a
D-Link DGS-1005G switch with Wi-Fi off and static addresses. `iperf3` measured
approximately 94 Mbit/s in all six directed pairwise tests. The switch is
gigabit-capable, but the experiment must be interpreted as a roughly 100 Mbps
network experiment.

Co-located network measurements used separate processes over TCP on one Mac.
Loopback measurements used several PEs as threads and therefore measure library
overhead without a network. We never merge loopback and network values in one
performance claim.

### 5.2 Measurement procedure

Each CSV row records the experiment, operation, scope, payload size, PE count,
trial, operations per sample, value, and unit. Warm-up samples were discarded.
Cross-host runs used 30 samples per point; co-located runs used 50. A sample is
the mean time of a batch, so the reported percentiles describe batch means,
not isolated single-operation tails. The plotting script reports medians, p95,
p99, standard deviation, and a 95% confidence interval. This presentation
follows the caution that parallel measurements need their synchronization,
spread, and summary method stated explicitly [5].

Only one full cross-host router session was available. We therefore report
within-session uncertainty and do not claim between-session reproducibility.

### 5.3 Experiments

| Experiment | Question | Evidence |
|---|---|---|
| E1 | How do put/get costs grow from 8 B to 16 MiB? | `work/data/cross-e1.csv` |
| E2 | Does non-blocking pipeline depth amortize round trips? | `work/data/cross-e2.csv` |
| E3 | What do remote and contended atomics cost? | `work/data/cross-e3.csv` |
| E4 | What does a barrier cost as topology changes? | `work/data/cross-e4.csv` and co-located summary |
| E5 | When does a write become visible through PGAS or a server? | `cross-e5.csv`, `cross-e5-server.csv`, co-located summary |
| E8 | Do dead peers fail while survivors continue? | `ROUTER-SESSION-RESULTS.md`, `run_tests-release.txt` |
| E9 | Does a distributed rate limit enforce a global limit? | `e9-ratelimit-cross-host-2026-12-07.txt` |
| E10 | Is it cheaper to move data or move computation? | `work/data/cross-e10.csv` |

E6, E7, E11, E12, and E13 were not run. We do not substitute a claim for a
missing experiment.

## 6. Results and cause analysis

### E1: transfer size changes the limiting mechanism

| Payload | Put median | Get median |
|---:|---:|---:|
| 8 B | 0.477 ms | 0.410 ms |
| 4 KiB | 0.820 ms | 0.805 ms |
| 256 KiB | 22.8 ms | 22.8 ms |
| 16 MiB | 1.426 s | 1.428 s |

![E1](figures/fig-e1.png)

*Figure 2. E1 medians with the median-to-p95 band.*

For small messages, the blocking operation is round-trip bound. For large
messages, transfer time grows approximately linearly and reaches the same
94 Mbit/s ceiling measured by `iperf3`. The evidence supports a network-floor
explanation, not a claim that the C++ API itself imposes a universal 1.4 s
cost. A faster path should move the large-message slope.

### E2: batching helps until the link is full

| Puts between `quiet` | 8 B | 4 KiB | 64 KiB |
|---:|---:|---:|---:|
| 1 | 468 µs | 807 µs | 6.1 ms |
| 16 | 52 µs | 442 µs | 6.1 ms |
| 256 | 30 µs | 408 µs | 6.1 ms |

![E2](figures/fig-e2.png)

*Figure 3. E2 batching effect.*

The 8-byte cost falls about 15 times because one completion round trip is shared
over many puts. The 4 KiB cost falls about two times and approaches the path
throughput limit. The 64 KiB cost does not fall because the link is already
busy. This is an optimization with a boundary: pipeline depth improves latency
amortization, not a saturated physical link.

### E3: remote atomics expose ownership unfairness

![E3](figures/fig-e3.png)

*Figure 4. E3 contended fetch-add medians.*

The local owner completed its contended update in under 0.1 µs, while remote PE1
and PE2 took 534 and 606 µs. The result is not an atomic instruction benchmark;
it is an ownership/topology benchmark. The remote callers pay a network round
trip. The owner does not. This is why a distributed counter can be correct yet
unfair in who gets fast service.

### E4: barriers compound communication rounds

![E4](figures/fig-e4.png)

*Figure 5. E4 barrier medians.*

The three-host barrier median was 755 µs, compared with 10 µs for two
co-located TCP PEs, 29 µs for three, and 73 µs for six. The likely cause is the
network and the dissemination rounds, with additional WSL2 path overhead. We
did not instrument each round separately, so this is a plausible cause, not an
isolated causal proof.

### E5: direct visibility versus a server

| Setting | Median |
|---|---:|
| Co-located PGAS visibility | 11.4 µs |
| Co-located central-server visibility | 23.9 µs |
| Cross-host PGAS visibility | 232 µs |
| Cross-host central-server visibility | 846 µs |

![E5](figures/fig-e5.png)

*Figure 6. E5 visibility measurements. The starred cross-host server result is
not ratio-comparable because its reader was the WSL2 laptop.*

The controlled co-located comparison supports the extra-hop explanation: the
server path adds a request/poll path, while direct PGAS writes target the
reader's symmetric memory. The cross-host values are shown for completeness,
but the different reader topology prevents a fair ratio.

### E9: correctness is not fairness

The three PEs issued 700 requests each against a global limit of 1,000. The
accepted counts were 700, 241, and 59, totaling exactly 1,000 with zero errors.
The global invariant is correct. Distribution is uneven because the PE owning
the counter wins local races before remote requests arrive.

![E9](figures/fig-e9.png)

*Figure 7. E9 accepted requests by PE.*

The rate limiter therefore demonstrates both the usefulness and a limitation
of remote atomics. It enforces a shared invariant without a central service,
but an application that requires fairness needs a different allocation policy.

### E8: failure behavior

The release verification run passed `netcheck death`: the two surviving ranks
continued operating after the third rank exited, with zero failed survivor
operations. The dead peer's heap is not recovered; the transport reports it as
unreachable. This verifies survivor behavior, not fault-tolerant data storage.

### E10: move the answer, not the table

| Table size | Get then sum | Remote procedure |
|---:|---:|---:|
| 8 B | 0.402 ms | 0.392 ms |
| 4 KiB | 0.819 ms | 0.384 ms |
| 256 KiB | 22.8 ms | 0.506 ms |
| 16 MiB | 1.428 s | 1.684 ms |

![E10](figures/fig-e10.png)

*Figure 8. E10: fetching a table versus asking its owner to sum it.*

The RPC returns a small result and performs the reduction where the data lives.
At 16 MiB it is about 850 times faster than transferring the table. At 8 B the
two paths are similar because both pay a round trip. PGAS and RPC are therefore
complementary: use one-sided access when the consumer needs the data, and RPC
when the consumer needs a compact answer.

## 7. Correctness, scaling, and veracity

The release and ASan/UBSan WSL2 runs passed 60/60 tests. The fresh-clone build
from `INSTALL.md` also passed 60/60. The unsuppressed TSan run reported one race
warning in a large-get reply path and returned 59/60. A later run with the
documented `race:SendAll` suppression passed 60/60, but the broad suppression
does not prove that all races are absent. The warning was not reproduced in 14
further runs of the test. We leave it as an unresolved verification caveat,
consistent with what a dynamic detector can observe when synchronization crosses
process boundaries [6].

Correctness tests cover no-lost-update atomics, byte-exact transfers, barriers,
token passing, ordering, RPC, coherent reads, and dead-peer behavior. The final
cross-host config-table cached run reported zero torn reads, zero backwards
generations, zero errors, and `final_generation_ok=1` on both readers. However,
the writer completed most generations before the readers observed them, so this
is evidence of snapshot integrity under that schedule, not a stress result for
concurrent writes.

The cross-host run had three PEs. Co-located TCP tests exercised 2, 3, 4, 6,
and 8 PEs. We make no cross-machine scaling claim beyond three PEs.

## 8. Footprint, adoption, and optimization

![Footprint](figures/fig-footprint.png)

*Figure 9. macOS library footprint and source inventory.*

The release build produced a 175 KB static library and a 158 KB shared library.
The core and public headers contain about 2,178 lines including comments, with
433 application lines, 595 benchmark lines, and 1,547 test lines. Runtime
dependencies are the C++ standard library and system libraries. No measured
gRPC comparison exists because that optional backend was not built.

Adoption requires including `shmem.h`, linking the library, setting the peer
file and rank, and running a process on each host. The benefit is no broker or
server to deploy. The costs are C/C++ only, a static peer configuration, one
compatible build across hosts, no authentication/encryption, no replication,
and an application-level rather than RDMA-level interpretation of one-sidedness.

The main optimization decisions were evidence-driven:

- blocking completion is explicit because the benchmark and API need a clear
  completion point;
- non-blocking puts amortize round trips, but `quiet` keeps completion visible;
- large data moves use heap slices rather than an additional full-size copy;
- RPC is retained because E10 shows that moving computation can dominate moving
  data;
- zero dependencies are retained because the assignment makes footprint a top
  grading priority [1].

### Refactoring evidence

We refactored the duplicated PE, zero-length, pointer-range, and buffer checks
in `Runtime::Put` and `Runtime::Get` into one shared validation helper. The
same Release compiler, build flags, and local test commands were used before
and after. The refactor changed no library binary bytes and passed the full
local test suite. It does not require another cross-host run because it changes
shared argument validation only; the existing cross-host evidence remains the
network evidence for the unchanged transport.

| Snapshot | Commit | Source lines* | Static library | Shared library | Tests |
|---|---|---:|---:|---:|---|
| Before | `657d942` | 2,346 | 174,528 B | 158,224 B | 60/60; CTest 5/5 |
| After | `378084a` | 2,348 | 174,528 B | 158,224 B | 60/60; CTest 5/5 |

\*Physical lines across `include/*.h`, `include/pgasnet/*.h`, `src/*.h`, and
`src/*.cpp`, counted with `wc -l`. The two-line increase reflects the shared
helper declaration; the binary size is unchanged. Raw evidence is in
`work/data/refactor-evidence.csv`.

## 9. Limitations and threats to validity

1. The cross-host path was about 94 Mbit/s, not gigabit. Large-transfer results
   and the E10 crossover are path-specific.
2. Only one full cross-host session was available.
3. Samples are batch means; single-operation tail behavior is not isolated.
4. The hosts differ in CPU, OS, and runtime environment. One PE used WSL2.
5. The Windows cable disconnected once during the session.
6. The central-server cross-host E5 topology is not matched to the PGAS path.
7. No cross-machine scaling beyond three PEs was measured.
8. The optional gRPC, ablation, footprint-comparison, and alternate-implementation
   experiments were not run.
9. The TSan warning remains unresolved under the broad suppression.
10. There is no security, encryption, authentication, or replication layer.

These limitations narrow the conclusions. They do not invalidate the observed
within-session mechanisms, but they prevent universal throughput, fairness, or
scaling claims.

## 10. When to use the system

| Prefer PGAS when | Prefer RPC when |
|---|---|
| the reader needs the remote data itself | the answer is much smaller than the data |
| a small value must reach one known peer | computation should remain at the owner |
| several peers read a rarely changing block | fairness matters more than owner locality |
| a brokerless peer topology is valuable | authentication, replication, or managed discovery is required |

## 11. Conclusion

The implementation answers the assignment's practical question with a boundary,
not a slogan. A dependency-free TCP PGAS layer can provide useful one-sided
access across hosts, preserve important OpenSHMEM-style ordering and atomic
rules, and support service applications without a central broker. Its cost is
the network: small operations pay a round trip, large operations pay the link
bandwidth, and ownership can make atomics unfair. A remote procedure is often
the better interface when the computation can stay beside the data. The most
credible conclusion is therefore a selection rule: use PGAS for direct data
access and small known-peer updates; use RPC for compact answers and multi-step
owner-side work.

## Appendix A. Reproduction map

Build and test instructions are in `INSTALL.md`. Raw evidence is in
`work/data/`. The benchmark summary and existing plots are in `report/figures/`.
The reproducible generated figures are produced by:

```bash
cd Minis/mini2
python3 report/generate_figures.py
```

The command reads committed summaries and raw evidence only and writes PNGs to
`report/figures/`.

## Appendix B. Rules, claims, and cause evidence

The complete rule mapping is in `handoff/RULES-TABLE.md`, the claims-to-data
mapping is in `handoff/CLAIMS-LEDGER.md`, and the observation-cause-evidence
records are in `handoff/OCE.md`. The report uses those files as its audit trail
instead of duplicating every raw row.

## Appendix C. Contributions

The confirmed contribution hours are recorded in
`handoff/CONTRIBUTIONS.md`: Neeraja 46 hours, Vandan 44 hours, and Dhruv 42
hours.

## References

See `citations.md` for the full citation register and exact OpenSHMEM section
and page map.
