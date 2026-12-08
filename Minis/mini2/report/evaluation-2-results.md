# Results

Medians unless stated. Cross-host source: `work/data/cross-*.csv` and `report/figures/cross-summary.csv`.

## E1: put and get

| Size | put | get |
|---|---|---|
| 8 B | 0.48 ms | 0.41 ms |
| 4 KiB | 0.82 ms | 0.81 ms |
| 256 KiB | 22.8 ms | 22.8 ms |
| 16 MiB | 1.43 s | 1.43 s |

![E1](figures/fig-e1.png)

**Observation.** Small operations take about 0.4 ms; from a few tens of KiB the time grows in proportion to size. Put and get cost the same.
**Cause.** Small operations are bound by one round trip (a blocking put returns only after the target applied it, so it needs a reply, as a get does). Large ones are bound by bandwidth.
**Evidence.** 16 MiB in 1.426 s is 94 Mbit/s, the same rate `iperf3` measured. The library reaches the link's ceiling for large transfers.

## E2: non-blocking puts

| Puts between `quiet` | 8 B, per put | 4 KiB | 64 KiB |
|---|---|---|---|
| 1 | 468 µs | 807 µs | 6.1 ms |
| 16 | 52 µs | 442 µs | 6.1 ms |
| 256 | 30 µs | 408 µs | 6.1 ms |

**Observation.** Waiting less often makes 8-byte puts about 15 times cheaper, 4 KiB puts about 2 times, and 64 KiB puts not at all.
**Cause.** With depth 1 each put pays a round trip. With a deep pipeline the round trip is shared, until the link is full.
**Evidence.** 4 KiB per 408 µs is about 80 Mbit/s and 64 KiB per 6.1 ms about 85 Mbit/s, both close to the 94 Mbit/s ceiling.

## E3: atomic operations

| Case | Time per operation |
|---|---|
| fetch-add, rank 0 to rank 1, alone | 488 µs |
| compare-and-swap, alone | 469 µs |
| contended, rank 1 (Mac) | 534 µs |
| contended, rank 2 (WSL2) | 607 µs |
| contended, rank 0 (owner of the counter) | under 0.1 µs |

**Observation.** A remote atomic costs one round trip. Contention from three PEs added little for remote callers. The owner is thousands of times faster than the others.
**Cause.** The owner updates its own memory directly; remote PEs cross the network. At this rate the counter itself is nearly idle, so the network, not the atomic, sets the pace.
**Consequence.** Shared counters are **not fair**: whoever holds the memory wins (see E9).

## E4: barrier

Three hosts: **755 µs** (95 % CI 751 to 767). On one machine over TCP: 10 µs for 2 PEs, 29 µs for 3, 73 µs for 6.
**Cause (likely, not isolated).** The dissemination barrier needs two rounds for three PEs, each at least a one-way network delay, and one of the paths goes through WSL2. We did not time the rounds separately.

## E5: when does a write become visible?

| Setting | Shared memory | Central server | Ratio |
|---|---|---|---|
| Co-located, one Mac, same path for both | **11.4 µs** | **23.9 µs** | 2.1 |
| Cross-host | 232 µs (Mac to Mac) | 846 µs (Mac writer, Mac server, WSL2 reader) | not comparable |

**Observation.** On the same machine the server design takes about twice as long.
**Cause.** A write through a server crosses two paths (writer to server, server to reader) and the reader has to ask for it. A put goes straight into the reader's memory, which the reader watches locally.
**Evidence.** The ratio of 2.1 matches one extra hop.
**Limit.** The cross-host ratio (3.6) must **not** be quoted: the server run read from the slower Windows laptop, the shared-memory run did not.

## E10: one-sided operation against remote procedure

Task: sum a table held by another PE, either by fetching it and adding locally, or by asking the owner for the 8-byte answer.

| Table | get, then add | remote procedure |
|---|---|---|
| 8 B | 0.40 ms | 0.39 ms |
| 4 KiB | 0.82 ms | 0.38 ms |
| 256 KiB | 22.8 ms | 0.51 ms |
| 16 MiB | 1.43 s | 1.68 ms |

![E10](figures/fig-e10.png)

**Observation.** Equal for tiny tables; from a few KiB the remote procedure wins, by about 850 times at 16 MiB.
**Cause.** The get moves the whole table across the network; the procedure moves 16 bytes and computes where the data is.
**Also.** For a single counter, an atomic (486 µs) was **not** faster than a remote procedure (434 µs): both are one round trip.
**Conclusion.** One-sided access does not replace remote procedures. Move data when you need the data; move the computation when you need a small answer about much data.

## Application results

**Configuration table** (4 KiB table, 10,000 reads, time per read):

| Read method | rank 1 (Mac) | rank 2 (WSL2) |
|---|---|---|
| validated cache | 0.48 ms | 0.71 ms |
| remote procedure | 0.84 ms | 0.96 ms |
| seqlock | 1.69 ms | 2.33 ms |

The Mac figures match E1 and E3: a cache hit is one 8-byte round trip (about 0.4 to 0.5 ms), a procedure moves 4 KiB in one round trip (about 0.8 ms), and a seqlock read is version, data, version (about 0.4 + 0.8 + 0.4 ms). No torn, backwards or failed reads occurred.
**Limit.** In the cached and seqlock runs the readers saw only one generation: the writer had finished before they started. These runs show correctness and cost on **unchanging** data only.

**Rate limiter (E9).** Limit 1000, 700 requests per host: accepted 700 + 241 + 59 = exactly 1000, no errors. The owner of the counter got all 700 of its requests accepted. The limit is enforced correctly but shared very unevenly.

**Work claiming.** 600 jobs: 200 + 218 + 182 claimed, none twice and none missed, with no queue or coordinator.

**Failure.** When the last rank exited, the two survivors completed 4,525 and 4,520 operations with each other with no failure, and got an error, not a hang, for the dead PE. Data held by a dead PE is lost; there is no replication.
