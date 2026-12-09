# Transport review pointer

The reviewed transport fixes, design decisions, test results, cross-host
evidence, and known limitations are consolidated in
[`HANDOFF-transport.md`](HANDOFF-transport.md).

This file remains as a compatibility pointer for older references. Do not add
new transport status here.

<!-- Historical review content follows for provenance. -->

Neeraja reviewed `work/src/transport_tcp.cpp` (your commit `7ad5b7f`) on Mon Dec 7 and fixed the problems below in the same file. This note says what changed and why, so nothing in your own file is a surprise. Your structure, names and wire layout are kept. **The wire version is now 2, so all devices must be rebuilt from the same commit.**

## What was good

- Compiles cleanly (clang and GCC 16, `-Werror`), passes under AddressSanitizer.
- Over real sockets: data intact between all pairs up to 4 MiB, atomics exact, 300 barriers, non-blocking puts followed by `quiet`, the data-fence-flag ordering test, a 16 MiB transfer.
- A killed process is noticed immediately. The launcher script and `INSTALL.md` work.

## What was wrong, and the fix

| # | Problem (how it was shown) | Fix |
|---|---|---|
| 1 | `FailPeer` failed every waiting operation, not just those to the dead peer. A healthy call from PE0 to PE1 returned "unreachable" when PE2 died. It also overwrote operations that had already completed. | Each pending operation records its peer. `FailPending(rank)` only fails that peer's unfinished operations. |
| 2 | An RPC handler that called back into the PE that called it deadlocked until the timeout: both directions share one socket and handlers ran inside the reader thread. | Calls run on a worker pool (idle workers are reused, a new one is started when none is idle). They still *start* in request order. |
| 3 | Two PEs fetching large blocks from each other at the same moment deadlocked: each reader thread blocked in `send()` for its 4 MiB reply and neither read. Found by a stress test (about 1 failure in 25 runs once the code got faster; the original code had the same flaw). | Large `Get` replies (above 4 KiB) are sent from a worker, so the reader thread always keeps reading. |
| 4 | A truncated RPC reply reported `PGX_ERR_TRUNCATED` but `out_len` was 0; the contract says the full length. | The reply carries the handler's full output length (`WireHeader::a`) plus at most `out_cap` bytes. |
| 5 | The socket receive timeout equalled `PGASNET_TIMEOUT_MS`, so with a deadline below about 1 s every idle connection was declared dead (heartbeats come every 500 ms). | No receive timeout after the handshake. A send timeout stays. A peer is declared dead after `max(timeout, 1.5 s)` of silence. |
| 6 | The accepting side of a connection never set `TCP_NODELAY` or a timeout. | Both sides finish in `InstallPeerAfterHandshake`. Latency is now the same in both directions (about 18 us on loopback; it was 19 to 39 us and uneven). |
| 7 | ThreadSanitizer reported a data race on the socket descriptor (`CloseFd` wrote it while the reader read it), and closing a descriptor that another thread still uses can hit a reused descriptor number. | `fd` is atomic. Failures only `shutdown()` the socket. `Shutdown()` closes descriptors after the threads are joined, under the send lock. The descriptor race is fixed; a separate cross-process heap-ordering report remains documented and suppressed for the final WSL2 run. |
| 8 | A large put that the target refused left its payload unread on the stream. | The payload is drained. |
| 9 | Barrier signals waited for an acknowledgement. | They are one-way: one round trip fewer per barrier round, and no shutdown race on the last acknowledgement. |
| 10 | The accept loop in `MakeTransport` waited for ever for a missing peer. | It stops at the deadline with `PGX_ERR_UNREACHABLE`. A stray connection is ignored. |
| 11 | The heartbeat waited for each ping reply in turn (one silent peer delayed the rest) and `Shutdown` could wait a full sleep. | Pings are one-way; a peer's last-heard time decides. The heartbeat sleeps on a condition variable and stops at once. |
| 12 | Every `Put` copied its data, and header and small payload went out in two `send()` calls. | No copy (`send()` has copied the data into the kernel when it returns, which is all the contract needs). Header and payload up to 4 KiB leave in one `send()`. |
| 14 | `shmem_finalize` closed a file descriptor the application had opened: the listening socket was closed once in `MakeTransport` and a second time in `Shutdown`, and by then the number belonged to another file (found by Dhruv, it truncated a benchmark CSV). | The transport owns the listener and closes it once. Every process-based test now opens a file after `shmem_init` and checks it is still open after `shmem_finalize`. |
| 13 | The handshake did not check byte order or word size. A missing `PGASNET_RANK` was reported as "unreachable". | Both are in the Hello and checked. A missing rank is `PGX_ERR_ARG`. |

## Tests

`work/tests/test_tcp.cpp` has six tests, each starting one process per PE over TCP on 127.0.0.1. Against your original file, three of them fail (RPC truncation and the re-entrant handler, the dead peer failing a healthy call, the idle connection with a short deadline); against the fixed file all six pass. The full test suite passes in release, under AddressSanitizer + UBSan and ThreadSanitizer, and with GCC 16.

## Still true (limits, not bugs)

- A frozen (not dead) peer is noticed after about one deadline: `max(PGASNET_TIMEOUT_MS, 1.5 s)`; 30 s by default. A killed process is noticed at once.
- A call's handler may still be running when a later request from the same PE is applied: calls start in order but run concurrently.
- Only IPv4 listening; both ends must be little-endian.
- Not yet run across the three laptops, on WSL2, or with g++ 13 (GCC 16 was tried).

## What is still yours

`HANDOFF-transport.md` (use `HANDOFF-TEMPLATE.md`), your own hours in `CONTRIBUTIONS.md`, the rate-limiter app, and the optional trace marks and failure demo. Please read the diff of `transport_tcp.cpp` once so you can explain it: `git diff 7ad5b7f -- Minis/mini2/work/src/transport_tcp.cpp`.
