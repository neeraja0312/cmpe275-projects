# Peer-to-peer distributed shared memory across hosts

## CMPE 275 Mini 2 report

**Team members:**

Neeraja Buch (018178238)\
Vandan Shah (018521672)\
Dhruv Jain (019150859)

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
1.43 s and reached the measured 94 Mbit/s path ceiling. Pipelining reduced the
measured cost of an 8-byte non-blocking put from 468 µs to 30 µs. The 64 KiB
samples contained one put each, so those measurements did not exercise
multi-put batches. A remote procedure that returned an 8-byte sum beat
fetching a 16 MiB table by about 850 times.

The work also exposed the cost of ownership and topology. A contended atomic
owned by the local PE completed in under 0.1 µs, while remote callers took 534
and 606 µs. The three-host barrier median was 755 µs. In a controlled
co-located comparison, the median E5 visibility estimate was 23.9 µs for the
central server and 11.4 µs for direct PGAS. The cross-host server run used a WSL2
reader, so it is not used to form a cross-host ratio. We report one rare,
unresolved ThreadSanitizer warning rather than calling the implementation
race-free.

## 2. Question and design constraints

The assignment asks whether an OpenSHMEM/PGAS-style shared-memory layer is
practical for service processes, how it compares with server-mediated designs,
and what the dependency and adoption costs are [1]. The project therefore had
four constraints:

1. Build a library with tests, not a UI or a standalone service product.
2. Use peer-to-peer communication without a central coordinator.
3. Test on at least two real computers using a real network.
4. Keep the dependency footprint small and justify every design decision.

OpenSHMEM 1.5 is our semantic blueprint, not a code source [2], [3]. Its PGAS
and one-sided communication model provides the conceptual background [4]. We
implement a deliberate subset and document deviations. The public API includes initialization
and finalization, symmetric allocation, put/get, non-blocking puts and quiet,
atomics, fence, barriers, synchronization, waits, accessibility queries, and
`pgx_` extensions for RPC, coherent reads, errors, and tracing. The report maps
the relevant OpenSHMEM rules to the enforcing functions, tests, and exact
specification sections in the design discussion below.

The specification mapping is explicit. Symmetric memory uses collective
`shmem_malloc`/`calloc`/`free`; only the symmetric heap is remotely accessible,
so static/global data and unequal allocation sizes are outside the contract
[2, §§3, 3.1, 9.3]. One-sided RMA includes typed put/get, non-blocking put,
`quiet`, `fence`, bounds checks, and accessibility checks. Blocking put waits
for target application and acknowledgement, while `fence` orders but does not
complete [2, §§9.6, 9.11].

The atomic subset includes fetch-add, increment, compare-swap, swap, and typed
variants on tested aligned integer widths [2, §§3.2, 9.7]. `barrier_all`
completes outstanding updates before synchronizing, while `sync_all` only
synchronizes the PEs. The library also supports waits, timeouts, and dead-peer
errors [2, §§9.9.1, 9.9.4, 9.10.1].
RPC, validated/seqlock reads, return-mode errors, and tracing are `pgx_`
extensions outside the OpenSHMEM standard API [2].

![Peer-to-peer PGAS architecture](figures/fig-architecture.png)

*Figure 1. Each PE owns memory and participates in the transport. The arrows
represent ordered peer connections, not a central server.*

## 3. Design and justification

### 3.1 One-sided memory with an explicit symmetric heap

Each PE reserves its own heap. Matching collective allocations give
corresponding objects the same offset within their respective heaps, even when
the heaps have different base addresses. Operations identify the target PE and
heap offset. This gives the runtime a region it can validate without treating
a caller's virtual address as valid at the target. Only the reserved heap is
remotely accessible in this implementation [2, §§3, 3.1, 9.3.1].

The allocator also differs from OpenSHMEM 1.5 in two cases. A zero-size
allocation returns a minimum-size block, and `shmem_free` releases the local
block before the collective barrier. The specification returns null for a
zero-size allocation and places the free barrier on entry [2, §9.3.1].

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
distinction between ordering and completion in [2, §§9.6, 9.9, 9.11]. TCP's
ordered byte stream and buffering behavior provide the transport mechanism, but
do not by themselves provide application-level completion [5]–[7].

The barrier uses the dissemination pattern of Hensgen, Finkel, and Manber [8].
Each PE signals a partner and waits for another partner in each round. The
partner distance doubles each round, so arrival information reaches the group
in ⌈log₂ P⌉ rounds for P peers. This avoids a dedicated coordinator and its
concentration of traffic. Each round still requires communication, so network
latency and peer placement affect the total barrier time.

### 3.3 Failure and peer symmetry

Each PE is both a client and a receiver. Heartbeats and socket failures mark
only the affected peer as unreachable. Pending operations to that peer fail;
operations to healthy peers remain usable. A killed PE's data is not replicated
and is therefore lost. The failure detector is a practical timeout mechanism,
not a proof of failure, consistent with the failure-detector distinction in [9].

### 3.4 RPC and coherent reads

`pgx_call` lets the computation run at the owner and return a compact result.
This follows the classic RPC trade-off of moving a small answer instead of the
entire data set [10].
The config-table application also has cached, seqlock, and RPC modes. Seqlock
reads are an extension because OpenSHMEM's base memory model does not by itself
promise an application-level consistent multiword snapshot. The extension uses
version validation and is discussed separately from the base RMA rules [11].

### 3.5 Dependency and ownership choices

The default TCP backend adds no third-party dependency. The code builds with
CMake and uses POSIX sockets/threads plus the standard library. The optional
gRPC direction was not built, so this report makes no measured claim about
gRPC performance. This is an intentional scope boundary: adding a framework
without a completed, controlled comparison would make the dependency argument
weaker, not stronger.

The handshake validates rank, peer count, heap size, byte order, and word size
before application traffic begins. Large transfers use heap slices to avoid a
second full-size copy; small aligned operations use the compact operation path.
RPC callbacks run on workers so a callback cannot block the reader that must
deliver its completion. These choices trade implementation complexity for
bounded memory use, interoperability checks, and freedom from callback-induced
deadlock.

The benchmarks support two choices. For updates the reader needs to inspect
locally, a direct write targets the reader's symmetric heap and removes the
server polling step. In the co-located E5 test with an 8-byte value, the median
visibility estimate was 11.4 µs for direct PGAS and 23.9 µs for the
polling TCP server. For workloads that need a compact result, the library also
offers owner-side RPC. In the cross-host E10 test, computing the sum of a
16 MiB table at its owner and returning the result took a median of 1.684 ms,
compared with 1.428 s to fetch the table and sum it at the caller.

## 4. Implementation

The implementation is split into a public API, runtime, transport interface,
loopback transport, TCP transport, tests, applications, and benchmark tools.
The TCP wire handshake checks rank, PE count, heap size, byte order, and word
size. Large transfers stream through heap slices; small aligned operations use
the operation protocol. Calls run on workers so a callback cannot block the
reader that must deliver its completion. Shutdown joins readers and workers
before descriptors are closed, preventing descriptor reuse from corrupting
application files.

For a developer, the common path is intentionally small: initialize the PE,
collectively allocate a symmetric object, use a typed put/get or atomic on a
known peer, call `quiet` or a barrier when completion is required, and finalize.
The following is the minimal shape of a one-sided update:

```cpp
shmem_init();
long *value = static_cast<long *>(shmem_malloc(sizeof(long)));
if (shmem_my_pe() == 0) {
    long next = 42;
    shmem_long_p(value, next, 1);
    shmem_quiet();
}
shmem_barrier_all();
shmem_free(value);
shmem_finalize();
```

The allocation, communication, completion, and cleanup calls are collective
where required; the typed put itself is one-sided. This distinction is the
main usability rule a developer must understand before adopting the library.

The shipped test suite covers allocation, bounds, alignment, all-pair put/get,
atomics, barriers, ordering litmus tests, RPC, coherent reads, initialization,
timeouts, and dead peers. The real TCP suite contains six process-based tests.
The example and verification programs include `config_table`, `workclaim`,
`netcheck`, and the E9 rate limiter.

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
spread, and summary method stated explicitly [12].

Only one full cross-host router session was available. We therefore report
within-session uncertainty and do not claim between-session reproducibility.

E5 estimates write-to-read visibility by timing repeated 8-byte exchanges. The
reader observes a sequence number and sends it back through the same design.
Each sample divides the elapsed time by the number of exchanges and then by
two. The resulting half-round-trip estimate includes the return path and
avoids requiring synchronized clocks across hosts. In the co-located run,
direct PGAS used two PE processes on one Mac. The server baseline used writer
and reader threads with separate connections to a local TCP server. Both used
the same payload size and timing normalization. The comparison measures the
two implemented paths, including their polling and scheduling behavior.

### 5.3 Experiments

| Experiment | Question | Evidence |
|---|---|---|
| E1 | How do put/get costs grow from 8 B to 16 MiB? | Results and Figure 2 |
| E2 | Does non-blocking pipeline depth amortize round trips? | Results and Figure 3 |
| E3 | What do remote and contended atomics cost? | Results and Figure 4 |
| E4 | What does a barrier cost as topology changes? | Results and Figure 5 |
| E5 | When does a write become visible through PGAS or a server? | Results and Figure 6 |
| E8 | Do dead peers fail while survivors continue? | Correctness results below |
| E9 | Does a distributed rate limit enforce a global limit? | Correctness results and Figure 7 |
| E10 | Is it cheaper to move data or move computation? | Results and Figure 8 |

The tables and figures in this report contain the values used for every claim.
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

### E2: pipelining reduces small-write cost

| Configured maximum puts between `quiet` calls | 8 B | 4 KiB | 64 KiB |
|---:|---:|---:|---:|
| 1 | 468 µs | 807 µs | 6.1 ms |
| 16 | 52 µs | 442 µs | 6.1 ms |
| 256 | 30 µs | 408 µs | 6.1 ms |

![E2](figures/fig-e2.png)

*Figure 3. E2 timing by configured pipeline depth. The number of puts in a
sample can be smaller than the configured depth.*

The benchmark calls `quiet` at the end of every sample as well as at the
configured depth. At depth 256, the samples contained 64 puts for 8 B, eight
puts for 4 KiB, and one put for 64 KiB. For 8 B, the measured cost fell about
15 times as multiple puts could be in flight before the caller waited. Each
put still received an acknowledgment. For 4 KiB, the measured cost roughly
halved. The 64 KiB samples stayed near 6.1 ms, with one operation per sample at
every depth. This run leaves multi-put batching at 64 KiB unmeasured.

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

| Setting | Median visibility estimate |
|---|---:|
| Co-located PGAS visibility | 11.4 µs |
| Co-located central-server visibility | 23.9 µs |
| Cross-host PGAS visibility | 232 µs |
| Cross-host central-server visibility | 846 µs |

![E5](figures/fig-e5.png)

*Figure 6. E5 median half-round-trip visibility estimates. The starred
cross-host server run used a WSL2 reader on a different path.*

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

### Cross-result optimization implications

The measurements support the following optimizations, with explicit limits:

- E1/E2: pipeline small non-blocking operations to overlap completion waits.
  Use the observed bandwidth ceiling from E1 to set expectations for large
  transfers. E2 did not vary the actual batch size at 64 KiB.
- E3/E9: avoid a single hot atomic owner when fairness matters; shard the
  counter or allocate leases/reservations. This adds coordination and may
  weaken the simplicity of one shared counter.
- E4: reduce global barriers, batch synchronization, or replace dissemination
  with a topology-aware tree. This can reduce rounds but complicates failure
  handling and membership changes.
- E5: use direct peer memory when the reader needs the data; it removes the
  server hop. A server remains useful when managed discovery, authentication,
  or replication is more important than latency.
- E10: execute reductions at the owner and return only the compact answer. This
  saves bandwidth but requires the operation to be expressible as an owner-side
  procedure.
- Footprint: keep the bespoke TCP path dependency-free. Adding gRPC could
  improve integration options, but would increase build and deployment cost and
  would require a controlled measurement before making a performance claim.

## 7. Correctness, scaling, and veracity

The release and ASan/UBSan WSL2 runs passed 60/60 tests. The fresh-clone build
from the documented build procedure also passed 60/60. The unsuppressed TSan run reported one race
warning in a large-get reply path and returned 59/60. A later run with the
documented `race:SendAll` suppression passed 60/60, but the broad suppression
does not prove that all races are absent. The warning was not reproduced in 14
further runs of the test. We leave it as an unresolved verification caveat,
consistent with what a dynamic detector can observe when synchronization crosses
process boundaries [13].

Correctness tests cover no-lost-update atomics, byte-exact transfers, barriers,
token passing, ordering, RPC, coherent reads, and dead-peer behavior. The final
cross-host config-table cached run reported zero torn reads, zero backwards
generations, zero errors, and `final_generation_ok=1` on both readers. However,
the writer completed most generations before the readers observed them, so this
is evidence of snapshot integrity under that schedule, not a stress result for
concurrent writes.

The cross-host run used three physical machines. Co-located TCP benchmarks
exercised 2, 3, and 6 PE processes. The in-process loopback sweep exercised
2, 3, 4, 6, and 8 PEs. These runs establish behavior at the tested sizes and
leave cross-machine scaling beyond three PEs unmeasured.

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
Changing the system requires coordinating the wire-compatible build and peer
configuration across hosts. Retiring it is comparatively simple because there
is no broker or persistent service state to migrate: stop the processes, remove
the library dependency, and replace the calls with local storage or RPC.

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
same Release build flags and local test commands were used before and after,
with Homebrew Clang 23.1.3. Both library file sizes stayed the same and the full
local test suite passed. The refactor targeted shared argument validation, so
the before-and-after check focused on local behavior and binary size.

| Snapshot | Commit | Source lines* | Static library | Shared library | Tests |
|---|---|---:|---:|---:|---|
| Before | `657d942` | 2,346 | 174,528 B | 158,224 B | 60/60; CTest 5/5 |
| After | `378084a` | 2,348 | 174,528 B | 158,224 B | 60/60; CTest 5/5 |

\*Physical lines across `include/*.h`, `include/pgasnet/*.h`, `src/*.h`, and
`src/*.cpp`, counted with `wc -l`. The two-line increase reflects the shared
helper declaration; the binary size is unchanged. The before/after values are
shown in the table above and were measured with the same Release build and
test procedure.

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

Use direct PGAS access when the reader needs the data itself and the target
peer is known. Use owner-side RPC when a procedure can return a compact result
from a much larger object. Fair allocation, authentication, replication, and
managed discovery are separate design requirements. For example, E9 reached
the global cap, but equal access would require an explicit allocation policy.

## 11. Conclusion

The three-host run shows that a TCP PGAS library can support one-sided
operations with OpenSHMEM-style ordering and atomics without deploying a
central broker. The measurements show where it fits. Direct writes remove the
server polling path when the reader needs the value. Batching helps small
writes, and owner-side RPC saves transfer time when a large object can be
reduced to a compact answer. The results also expose the costs that remain:
network round trips, link bandwidth, and uneven access to a hot atomic owner.

## Appendix A. Reproduction procedure

Run the following from the repository root. Use CMake 3.20 or newer, Homebrew
LLVM on macOS, or GCC 13 on Linux/WSL2. Python 3 is used by the benchmark
summarizer. The test script builds the static and shared libraries.

```bash
cd Minis/mini2/work
# macOS: after installing CMake and LLVM with Homebrew
export CXX="$(brew --prefix llvm)/bin/clang++"
# On Linux/WSL2, use this line instead: export CXX=g++-13
bash scripts/run_tests.sh
bash scripts/run_bench.sh
```

The release test procedure runs the 60-test executable, the five CTest targets,
workclaim, all three config-table modes, and the truncate, bulk, and dead-peer
network checks. The benchmark script runs the co-located suite and writes new
CSV files and summary statistics under `work/data/`. It defaults to 50 samples
per point. The separate cross-host runs used 30 samples per point under the
conditions in Section 5.

## References

[1] CMPE 275, “Multi-process shared memory coherency (v0.1),” assignment
handout, 2026.

[2] OpenSHMEM Consortium, *OpenSHMEM Specification*, Version 1.5, sections 3,
3.1, 3.2, 9.1.1, 9.1.4, 9.3.1, 9.6.1.1, 9.7, 9.9.1, 9.9.4, 9.10.1,
9.11.1, and 9.11.2, pp. 3–4, 16, 18, 27, 50, 60, 89, 94, 111, 132, 134.
[Online]. Available: https://github.com/openshmem-org/specification/releases/tag/v1.5

[3] Open MPI Project, “OpenSHMEM.3 manual page.” [Online]. Available:
https://docs.open-mpi.org/en/main/man-openshmem/man3/OpenSHMEM.3.html

[4] B. Chapman *et al.*, “Introducing OpenSHMEM: SHMEM for the PGAS
community,” in *Proc. 4th Conf. Partitioned Global Address Space Programming
Models*, 2010, doi: 10.1145/2020373.2020375.

[5] J. Nagle, “Congestion control in IP/TCP internetworks,” RFC 896, Jan. 1984. [Online].
Available: https://www.rfc-editor.org/rfc/rfc896

[6] R. Braden, ed., “Requirements for Internet hosts—Communication layers,”
RFC 1122, Oct. 1989. [Online]. Available: https://www.rfc-editor.org/rfc/rfc1122

[7] W. Eddy, Ed., “Transmission control protocol (TCP),” RFC 9293, Aug. 2022. [Online].
Available: https://www.rfc-editor.org/rfc/rfc9293

[8] D. Hensgen, R. Finkel, and U. Manber, “Two algorithms for barrier
synchronization,” *Int. J. Parallel Program.*, vol. 17, no. 1, pp. 1–17,
Feb. 1988, doi: 10.1007/BF01379320.

[9] T. D. Chandra and S. Toueg, “Unreliable failure detectors for reliable
distributed systems,” *J. ACM*, vol. 43, no. 2, pp. 225–267, Mar. 1996,
doi: 10.1145/226643.226647.

[10] A. D. Birrell and B. J. Nelson, “Implementing remote procedure calls,”
*ACM Trans. Comput. Syst.*, vol. 2, no. 1, pp. 39–59, Feb. 1984,
doi: 10.1145/2080.357392.

[11] H.-J. Boehm, “Can seqlocks get along with programming language memory
models?,” in *Proc. ACM SIGPLAN Workshop on Memory Systems Performance and
Correctness (MSPC)*, 2012, doi: 10.1145/2258996.2259014.

[12] T. Hoefler and R. Belli, “Scientific benchmarking of parallel computing
systems: Twelve ways to tell the masses when reporting performance results,”
in *Proc. Int. Conf. High Performance Computing, Networking, Storage and
Analysis (SC)*, 2015, doi: 10.1145/2807591.2807644.

[13] K. Serebryany and T. Iskhodzhanov, “ThreadSanitizer: Data race detection
in practice,” in *Proc. Workshop on Binary Instrumentation and Application*,
2009, doi: 10.1145/1791194.1791203.
