# TCP transport handoff

**Owner:** Vandan (transport)  
**Receivers:** Neeraja and Dhruv  
**State:** implemented, reviewed, and exercised locally and across the three-laptop router session

This is the canonical transport reference. The older task/review files point here.

## Scope and implementation

The default backend is the dependency-free IPv4 TCP transport in
`work/src/transport_tcp.cpp`. It implements `work/src/transport.h` and dispatches
target-side operations through `OpHandler`.

It provides:

- one ordered TCP connection per PE pair;
- blocking and non-blocking puts, with `Quiet()` waiting for outstanding puts;
- gets, atomics, remote calls, and barrier signals;
- direct large transfers through the symmetric heap;
- a versioned handshake checking rank, PE count, heap size, byte order, and word size;
- `TCP_NODELAY`, deadlines, heartbeat failure detection, and peer-specific errors;
- worker dispatch for large get replies and calls so reader threads continue receiving;
- shutdown that joins readers/workers before closing descriptors.

The wire version is 2. All PEs must use the same commit and compatible heap/timeout settings.

## Design decisions

| Area | Decision | Consequence |
|---|---|---|
| Ordering | One connection and ordered reader per source/target pair | Preserves issue order required by the transport contract. |
| Blocking put | Waits for target application and acknowledgement | Stronger completion than the minimum source-copy guarantee. |
| Non-blocking put | Does not retain the caller's source pointer; counts an acknowledgement | Makes `Quiet()` precise and safe. |
| Large put/get | Streams through `HeapSlice` above the small-operation threshold | Avoids a second full-size copy; small aligned operations remain atomic. |
| Calls | Start in order on a worker pool | Prevents callback deadlock and keeps the reader available; handler bodies may overlap. |
| Failure | Heartbeats and socket errors mark only the affected peer dead | Waiting operations to healthy peers continue; dead-peer operations return `PGX_ERR_UNREACHABLE`. |
| Shutdown | Stop and join threads before closing descriptors | Avoids descriptor reuse and application-file corruption. |
| Dependencies | POSIX sockets/threads and the C++ standard library | Keeps the TCP MVP small and portable. |

## Fixes and known limits

The reviewed implementation fixed peer-specific pending-operation failure,
re-entrant RPC deadlock, large bidirectional get deadlock, truncated reply
lengths, short-deadline false failures, missing `TCP_NODELAY`, listener
double-close, incomplete payload draining, barrier reply overhead, handshake
validation, and missing-rank diagnostics.

Known limits:

- IPv4 only; both ends must use the supported byte order/word size.
- A frozen peer is detected after approximately `max(timeout, 1.5 s)`; a killed peer is normally detected immediately.
- Calls start in order but handler bodies may run concurrently.
- Only the symmetric heap is remotely accessible; static data is not.
- No authentication, encryption, replication, or recovery of data owned by a dead PE.
- The final WSL2 TSan run passes with `work/scripts/tsan.supp`. The unsuppressed run reported one rare cross-process heap-ordering warning at `SendAll`; the broad suppression is documented and is not proof that all `SendAll` races are impossible.

## Build and local acceptance

From `Minis/mini2/work`:

```bash
cmake -S . -B build
cmake --build build -j2
ctest --test-dir build --output-on-failure
./build/pgasnet_tests
```

The WSL2 release, ASan/UBSan, and suppressed TSan verification is recorded in
`work/data/wsl2-verification/run_tests-sanitize-after-suppression.txt`; each
reports 60/60 checks. The fresh-clone default build from `INSTALL.md` also
passed 60/60.

## Cross-host acceptance evidence

The three-host setup is rank 0 Neeraja (`192.168.50.11`), rank 1 Vandan
(`192.168.50.12`), and rank 2 Dhruv/WSL2 (`192.168.50.13`). The complete
results are in `ROUTER-SESSION-RESULTS.md` and the raw files under `work/data/`.

Completed checks include:

- `config_table --real`: cached, seqlock, and RPC modes; final cached run has zero torn/backwards/error results and `final_generation_ok=1`.
- `workclaim --real --jobs 600`: 600 jobs claimed exactly once.
- `netcheck truncate`, `bulk`, and `death`: passed; survivors continue after the dead PE.
- E1, E2, E3, E4, E5, and E10 cross-host CSVs.
- Central-server E5: `work/data/cross-e5-server.csv`, with Mac writer, Mac server, and WSL2 reader.
- E9 rate limiter: `work/data/e9-ratelimit-cross-host-2026-12-07.txt`, accepted totals 700+241+59=1000, errors 0.
- Pairwise `iperf3`: `work/data/iperf3-cross-host-2026-12-07.txt`, all six directions approximately 94 Mbit/s.

## Acceptance checklist

- [x] TCP tests pass locally and across the three-host session.
- [x] Release and ASan/UBSan verification pass; TSan caveat is recorded.
- [x] `config_table`, `workclaim`, `netcheck`, E1-E5, E9, and E10 evidence is committed.
- [x] Raw evidence is labelled cross-host or co-located.
- Optional internal record: receiver acknowledgement and transport hours may be confirmed by the receivers in `CONTRIBUTIONS.md`; the evidence is already complete and this is not an assignment submission requirement.

### Receiver acknowledgement

Vandan (owner): ____________________  Date: __________

Neeraja (receiver): __________________  Date: __________

Dhruv (receiver): ____________________  Date: __________

The evidence above is complete. These blank fields are intentional: only the
named teammate can provide their own formal acknowledgement.

## Related files

- `work/src/transport.h` — transport contract.
- `work/src/transport_tcp.cpp` — implementation.
- `work/tests/test_tcp.cpp` — TCP contract tests.
- `work/scripts/run_pe.sh` — multi-process launcher.
- `work/scripts/tsan.supp` — documented sanitizer suppression.
- `ROUTER-SESSION-RESULTS.md` — results index; unchanged by this handoff.

