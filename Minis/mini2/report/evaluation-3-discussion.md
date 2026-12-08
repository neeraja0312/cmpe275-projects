# Scaling and correctness at scale

**What we can say.** On one machine over TCP, a single remote atomic stayed at about 16 µs for 2, 3 and 6 PEs, and the barrier grew from 10 µs (2) to 29 µs (3) and 73 µs (6). Across hosts we measured three PEs only, so **we make no claim about scaling across machines.**

**Correctness.** Automated tests check, with 2, 3 and 6 PEs: no lost updates (fetch-add and compare-and-swap), byte-exact all-to-all transfers, large transfers, a token ring, and ordering with and without `quiet`. The ordering tests that show what can go wrong use a mode that deliberately delays non-blocking puts: they show what the model **allows**, not how often it happens on a network.

| Build (WSL2, g++ 13) | Result |
|---|---|
| release | 60/60 |
| AddressSanitizer + UBSan | 60/60 |
| ThreadSanitizer | one run 59/60 with one race report; a later run with a suppression 60/60 |
| fresh clone, built from `INSTALL.md` | 60/60 |

**The ThreadSanitizer report.** A thread sending a large get reply from shared memory was reported against a later put into the same bytes. The sender issues that put only after it has received the whole reply, so the two cannot overlap; the ordering passes through another process, which the tool cannot follow. We therefore suppress it. The report is rare (not reproduced in 14 further runs of that test), so the clean run does not by itself prove that the suppression is what removed it.

# Footprint

| Item | Value (macOS build) |
|---|---|
| static library | 175 KB |
| shared library | 158 KB |
| library source and public headers | about 2,400 lines including comments |
| run-time libraries of an application | the C++ standard library and the system library |
| third-party dependencies | none |

On one machine, an 8-byte put over our transport took 16.5 µs against 13.7 µs for a raw TCP echo: the library adds about 3 µs to the floor of the path.

We did not build the optional gRPC transport, so we have **no measured comparison** between our own transport and a gRPC-based one.

# Cost of adoption and ownership

- **To use it:** include `shmem.h`, link one library, set two environment variables (peer list and rank). No launcher, daemon or server.
- **Familiarity:** the API is a subset of OpenSHMEM. This should lower the cost of moving to or from another implementation, but **we did not test** that existing OpenSHMEM programs compile unchanged.
- **Change:** peers are listed in a static file and the wire protocol is versioned, so all hosts must run the same build.
- **Languages:** C and C++ only; no bindings.

# Limitations and threats to validity

- The cross-host network ran at about 94 Mbit/s. On gigabit or faster links, large transfers would be quicker and the E10 crossover would move to a larger size.
- Mixed hardware and operating systems; one PE ran under WSL2; the Macs are fanless.
- One measurement session, 30 samples per point.
- Samples are batch means, so single-operation tail latency is hidden.
- The `hosts` column in the cross-host files lists all three laptops even for experiments that measured only the two Macs.
- The Windows laptop's cable disconnected once during the session.
- Readers in the cross-host cache and seqlock runs saw no concurrent writes.
- No authentication or encryption; no replication; "one-sided" means the target **application** is not involved, while a library thread on the target still receives and applies each request (this is not RDMA).

# When to use it

| Use shared memory when | Use a remote procedure when |
|---|---|
| a reader needs the data itself | the answer is much smaller than the data |
| a small value must reach one known peer quickly | the work needs several steps at the owner |
| many peers read data that rarely changes (validated cache) | fairness between callers matters more than raw speed |
| you want no broker or server to run | |

---

**To complete before submission:** add citations for the barrier, seqlock, consistency model and benchmarking method (candidates are listed in `PLAN.md` section 12.1; cite only what has been read).
