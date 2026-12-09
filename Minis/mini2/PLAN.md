# Mini 2 Project Plan: Peer-to-Peer Distributed Shared Memory for Service Fabrics

**Course:** CMPE 275, Fall 2026 (Prof. Gash)
**Team:** Neeraja (Mac, core), Vandan (Mac, transport), Dhruv (Windows, evaluation). Below, "Mac teammate" means Vandan and "Windows teammate" means Dhruv.
**Start with `HANDOFF.md`.** This file is the reference: interpretation of the assignment, decisions with their reasons, experiments, schedule and report plan. You do not need to read it front to back.
**Due:** Mon Dec 7, 2026. Upload to Canvas *before presentations start* (late = 25-50% off).
**Plan status:** v0.4 (Dec 8, 2026). Updated after the completed three-laptop router session. Historical schedule entries remain for provenance; the current state is in §0.1 and the handoff files.

> Working title: **pgasnet**, a small OpenSHMEM-compatible PGAS library for service processes, with a dependency-free TCP transport and an optional gRPC transport.

---

## 0. TL;DR

- We build a **C++17 library** (`libpgasnet.a` / `.so`) that gives peer processes (PEs) an OpenSHMEM-compatible **symmetric heap** they can `put`, `get`, and run atomics on across hosts, plus a small **remote procedure** facility. There is **no central server, broker, database or cache**.
- Two interchangeable transports: a **bespoke TCP** one (zero dependencies, the default) and an **optional gRPC** one. We measure the footprint vs performance trade-off, because the md says footprint is the top grading priority and asks "dependency complexity versus bespoke, what will you do?"
- We answer the md's research questions with data from 3 real laptops: *Is PGAS practical in a service fabric? When does one-sided memory beat a remote procedure or a server-mediated cache? What does coherency cost? Does it scale, and is it still correct at scale?*

### 0.1 Where we are (Dec 8, 2026, after the router session)
- **Core and TCP transport:** implemented, reviewed, and exercised by the local test suite and real TCP processes. The WSL2 release and ASan/UBSan runs pass 60/60; WSL2 TSan remains 59/60 because of one unresolved cross-process race report.
- **Cross-host correctness:** the three-laptop session passed `config_table`, `workclaim`, `netcheck truncate`, `netcheck bulk`, and the survivor/death check. The final cached `config_table` run is recorded in `work/data/final-cross-config-table-cached-2026-12-08.txt`.
- **Cross-host measurements:** E1, E2, E3, E4, E5, and E10 CSVs are committed. The central-server E5 comparison is in `work/data/cross-e5-server.csv`; E9 rate limiting is in `work/data/e9-ratelimit-cross-host-2026-12-07.txt`; pairwise `iperf3` results are in `work/data/iperf3-cross-host-2026-12-07.txt`.
- **Co-located measurements:** the full `run_bench.sh` output and CSVs are committed under `work/data/Neerajas-MacBook-Air.local-20261207-2316/`.
- **Submission mechanics:** a fresh-clone `INSTALL.md` smoke test passed; the rules table, claims ledger, OCE records, and citation map are written. Remaining evidence work is formal handoff acknowledgement, actual-hours entry, report, poster, and Canvas packaging. gRPC, SOS, E6/E7/E11/E12/E13 are optional/stretch unless the greensheet explicitly requires them.

---

## 1. Interpretation of the md (how we read it, and why)

| Phrase in `mini2-dist-memory.md` | Our interpretation |
|---|---|
| "how it can span multiple hosts, and how we can use it in modern back-office architectures" | The deliverable works **across hosts** and its applications are **back-office services**, not HPC kernels. |
| "we are not looking to recreate MemCached, Redis, Ignite … rather … distributed shared memory" | No server-centered key-value design. Memory is **owned by peers** and addressed by `(PE, address)`. |
| "PGAS' one-way communication, a client updates memory without the server receiving a message" | We implement and **measure** one-sidedness (target *application code* is not involved). We honestly note a library thread on the target still receives bytes: this is *application-level* one-sidedness, not RDMA. |
| "Using an implementation of PGAS/OpenSHMEM and a non-json/web communication package … explore the practical aspect of using PGAS along with remote procedures" | We use OpenSHMEM semantics (and, if it builds, an existing non-OpenMPI implementation as a **baseline**) and a lightweight RPC stack. "Along with remote procedures" means **remote procedures are themselves studied**: when is a one-sided op better than calling a procedure on the owner? |
| "You cannot use OpenMPI … you can reverse engineer it or investigate functionality" and "Help: a blueprint. Concepts certainly. Actual code, unlikely. Consider … error checking and rules." | OpenMPI/OSHMEM and SOS are **reading material**. We extract their **rules and error checking** into a documented table (§5.6) and write our own code. |
| "Interpreting existing code, building anew whilst accounting for corner cases and assumptions of the former environment" | We rebuild the semantics in a new environment (heterogeneous hosts, no launcher, TCP/RPC). **Assumptions of the original environment** that break here are listed and handled (§5.7). |
| "Creating a back-end communication stack … Dependency complexity versus bespoke. What will you do?" | Explicit decision D3: both a bespoke and a gRPC transport, compared on footprint and performance. |
| "Peer-based, no single point of failure" | Full-mesh static peers, decentralized barrier, no coordinator. |
| "Library (.a, .so) … test cases to understand practical applications of PGAS. What types of application(s) do you need? How can you determine worth?" | Library plus tests, plus small back-office-style apps, plus a defined "worth" metric (§8.6). |
| Title "**coherency**" | The consistency/coherence model is a first-class result: defined precisely, litmus-tested, and (stretch) an optional coherent cache with measured cost. |
| "Scaling and **veracity**. How can you verify scaling?" | We verify scaling **and correctness at scale** (checksums, invariants), and report only data we can trace to raw files. |
| "Cost of adoption/ownership … cost of change … cost to sunset? Multi-language support?" | Adoption metrics (§8.7): API compatibility with OpenSHMEM, LoC to use, deps, bindings. |
| "smaller footprint and dependency chain is of highest priority (grade)" | Zero-dependency core. gRPC is an optional adapter. Footprint is measured and reported. |
| "No MQ, databases, caches, licensed software, JS, Java, C#, Swift, UI" | None used. Our "cache-model" baseline server is a measurement tool we write, not a dependency. |
| "Two or more computers … no WiFi ad hoc" | 3 laptops via Ethernet and the router. WiFi off. |
| "Report with citations … presentation and demonstration (single slide + live demo)" | §12-14. |

**Interpretation stance.** The md is open to interpretation, and we are not relying on any clarification from the instructor. So the report will state our reading as an explicit assumption, and we **cover the alternative readings with evidence instead of guessing which one is right**:
- *"Using an implementation of PGAS/OpenSHMEM"* → we build an OpenSHMEM-compatible library (the "building anew" and "blueprint" lines), **and** study SOS and optionally benchmark against it, so the "use an implementation" wording is also addressed (D1, D13).
- *"A non-JSON/web communication package (gRPC, Thrift)"* → gRPC is supported as an optional backend, and a bespoke TCP backend is the zero-dependency default. We **report the footprint with and without gRPC** (E11), so the result holds whichever way the footprint rule is read (D3).
- *"Remote procedures"* → both studied (D11, E10) and used as the transport.
- Each of these is recorded in the decision log with its justification, so the reasoning is auditable.

---

## 2. Decision log (each with options, choice, and justification)

Status: **[USER]** = decided by the team lead (Neeraja). **[DEFAULT]** = recommended default, not yet confirmed by the team. To change a decision, edit it here and, if it touches a header, add a line to `handoff/CHANGELOG-contract.md`.

### D1. Overall approach: build our own library, with SOS/OpenSHMEM as blueprint **[USER, via D13]**
- **Options:** (A) build our own PGAS runtime; (B) use an existing OpenSHMEM (SOS) and wrap it with gRPC; (C) hybrid.
- **Choice:** A, with SOS used for study and as an optional baseline.
- **Why:** "building anew", "blueprint", "Not-Invented-Here", "back-end communication stack" and the footprint rule all point to building. SOS runs over Portals4/OFI/UCX, not gRPC, and would bring a heavy dependency chain (libfabric or UCX and a process launcher) that cuts against the footprint priority. Using SOS only as a *baseline* still honors the literal "using an implementation" wording.

### D2. Language: C++17 core with a C ABI **[DEFAULT]**
- **Options:** C++, Python, C.
- **Choice:** C++17 internally, exported through a C header (OpenSHMEM is a C API).
- **Why:** performance-first (the team's stated priority). Course toolchain is clang/gcc/CMake. A C ABI allows zero-dependency bindings (`ctypes`) and matches the spec.

### D3. Transport: two backends behind one interface **[USER]**
- **Options:** gRPC only, bespoke TCP only, both.
- **Choice:** both. `Transport` is an abstract interface. **TCP backend** (default, zero dependencies). **gRPC backend** (optional CMake flag `-DPGASNET_WITH_GRPC=ON`).
- **Why:** The md names gRPC but also asks "dependency complexity versus bespoke, what will you do?" and rates footprint highest. Having both lets us **answer that question with measurements** (binary size, dependency count, build time, install steps, latency, throughput) instead of an opinion. TCP-first also de-risks the project: it works on all three laptops with no installs. It guarantees an MVP even if the gRPC build misbehaves.
- **Risk:** double transport work. **Mitigation:** the TCP backend is the MVP, and the gRPC adapter is implemented against the frozen interface after MVP operations work.

### D4. TCP protocol and threading (bespoke backend) **[DEFAULT]**
- Framed binary protocol: fixed header `{magic, version, op, flags, request_id, offset, length}` followed by payload, all **little-endian**, fixed-width integers. Handshake verifies version, heap size, endianness and arch.
- **One persistent TCP connection per (source→target) PE pair**, `TCP_NODELAY` on. The target applies requests from one connection **in order**, which gives per-pair ordering for free. `fence` is then nearly free, and `quiet` waits for outstanding acks.
- Threads: one acceptor, one reader thread per inbound connection, a small worker pool for RPC handlers. Simple blocking I/O first. `epoll`/`kqueue` readiness loops are an ablation (E7), not an assumption.
- **Why:** with N≤6 peers a thread-per-connection design is simple, debuggable and fast enough. We justify it with measurements.

### D5. Public API: OpenSHMEM-compatible subset **[USER]**
- **Options:** OpenSHMEM-compatible (pointer-based symmetric heap) vs our own offset API.
- **Choice:** compatible subset, so existing OpenSHMEM-style C programs compile against our library with little or no change.
- **Why:**
  - It is the "transferring concepts" goal made concrete.
  - It lowers **cost of adoption** and **cost of sunset**: migrating to or from real OpenSHMEM is nearly free.
  - It lets us compile **the same test and benchmark source** against SOS (if built) for a fair baseline.
- **Subset (verify exact names/signatures against the spec, v1.5):** `shmem_init`, `shmem_finalize`, `shmem_my_pe`, `shmem_n_pes`, `shmem_malloc`/`shmem_calloc`/`shmem_free`, `shmem_putmem`/`shmem_getmem` (`_nbi` for puts only; gets are always blocking), typed `shmem_long_put/get/p/g` plus `put_nbi` for `long`, `int` and `long long`, `shmem_long_atomic_fetch_add`, `_compare_swap`, `_fetch`, `_set`, `shmem_fence`, `shmem_quiet`, `shmem_barrier_all`, `shmem_sync_all`, `shmem_long_wait_until` (takes `volatile T*`), `shmem_pe_accessible`, `shmem_addr_accessible`, plus the older atomic names used in the OpenMPI man pages (`fadd`, `finc`, `cswap`, `swap`; decided by the team lead). Stretch: `shmem_set_lock`/`clear_lock`, `broadcast`, `reduce`.
- **Extensions** (clearly separated by the `pgx_` prefix): remote procedures (D11), error handling (D10), coherent reads (D12).
- **Deliberate deviations (documented in the report):** see §5.7.

### D6. Launch and discovery: static peer file and environment **[DEFAULT]**
- **Choice:** `shmem_init()` reads `PGASNET_PEERS=<file>` (`rank host:port` lines) and `PGASNET_RANK`. Heap size from `SHMEM_SYMMETRIC_SIZE` (the OpenMPI man pages the assignment links use other names, `SMA_SYMMETRIC_SIZE` and `SHMEM_SYMMETRIC_HEAP_SIZE`; we keep the single 1.5-style name).
- **Why:** real OpenSHMEM needs a launcher (PMI/`oshrun`), which would be an external dependency and a coordination point. A static file keeps **no single point of failure** and no extra footprint. Gossip discovery is a documented stretch. Without `PGASNET_PEERS` the process runs as a **single PE**: `stub/init_stub.cpp` does this today, and the real `ConfigFromEnv` must keep it.

### D7. Memory model: symmetric heap only, offsets on the wire **[DEFAULT]**
- The heap is one contiguous aligned region per PE, sized at init. Callers use ordinary pointers (spec-compatible). On the wire we send **`offset = ptr - local_heap_base`**, so ASLR and differing base addresses don't matter.
- The heap size is rounded up to a fixed 64 KiB on every host, so mixed hosts (4 KiB and 16 KiB pages) agree on what fits.
- **No symmetric static/global data** (the spec allows it). See §5.7.
- **Why:** pointers differ across hosts, and our PEs run different binaries on different OSes and architectures.

### D8. Consistency model: spec-derived, precisely stated and tested **[DEFAULT]**
See §5.3. We adopt OpenSHMEM's weak model (ordering only via `fence`/`quiet`/`barrier`/atomics) and **state it as rules, each with a litmus test**. Why not stronger (sequential consistency)? It would cost round trips on every op, defeating the performance goal. We *measure* what weaker semantics buy.

### D9. Barrier: dissemination **[DEFAULT]**
Decentralized, ⌈log₂N⌉ rounds, no coordinator (Hensgen, Finkel, Manber 1988). Alternatives considered: central counter (SPOF, rejected), tree (more complex, no benefit at N≤6).

### D10. Errors and failure handling **[DEFAULT]**
- The spec has essentially no error returns and aborts on failure. A **service library cannot abort the host process** when a peer dies.
- **Choice:** two modes: `abort` (spec-like, default for compatibility) and `return` (`pgx_set_error_mode`). The mode applies to the `shmem_*` calls; functions that return a `pgx_err` (`pgx_call`, `pgx_register_handler`, `pgx_seq_*`) never abort. In return mode, operations set a thread-local `pgx_errno()` (`PGX_ERR_UNREACHABLE`, `TIMEOUT`, `BOUNDS`, ...). All blocking waits have deadlines. Heartbeats detect dead peers. Barrier returns an error instead of hanging.
- **Limit (stated in report):** no replication, so data on a dead PE is lost.

### D11. Remote procedures: small extension **[USER]**
- API: `pgx_register_handler(id, fn)`, `pgx_call(pe, id, in, in_len, out, out_cap)`. Handlers run on the target's worker pool.
- **Why:** the md says to explore "PGAS **along with** remote procedures". The research question becomes concrete: *for the same job, what are the cost and crossover points of a one-sided op vs an RPC?* (Example: reading a 1 MB table vs asking the owner to sum it and return 8 bytes.) The same handler mechanism is also how the gRPC backend carries calls.

### D12. Coherent reads and optional cache **[USER, implemented]**
- **Seqlock-style versioned regions:** a writer takes the block with a compare-and-swap on the version (even to odd), puts the data, then adds 1 (odd to even), so several writers take turns. A reader reads the version v1 (retrying while it is odd), then the data, then the version again as v2, and retries if v1≠v2. This gives **torn-read-free** reads with no lock and no involvement of the owner's application. API: `pgx_seq_write`, `pgx_seq_read`, `pgx_seq_read_cached` (`src/seqlock.cpp`).
- **Optional validated cache:** the reader keeps a local copy plus its version and revalidates by reading *only the 8-byte version*. Wins when data is large and changes rarely.
- **Why:** the project title is "coherency". Pull-based validation keeps writers one-sided (push invalidation would require owner participation). We *measure* the coherence cost: hit rate, validation latency vs full get, behavior under write rates.
- Implemented. Its measured cost is experiment E12, still to run. The consistency model (D8) stays regardless.

### D13. Role of SOS **[USER]**
- **Required:** read SOS source and docs for semantics and error rules (§5.6), and cite them.
- **Optional:** build SOS on Linux/WSL2 (timebox 2 h, decide by Thu Dec 3) and run the same compiled-from-source benchmark programs as a baseline.
- **Why:** SOS is the non-OpenMPI implementation the md points to. Its build requirements (libfabric/UCX, launcher) may not work on macOS arm64, so it can't be on the critical path.

### D14. Demo and evaluation applications **[DEFAULT, one per person, see §6]**
- **Rate limiter / shared counter** (atomics): many service processes increment one remote counter.
- **Shared config / feature-flag table** (one writer, many readers): exercises D12 coherent reads. Implemented: `work/apps/config_table.cpp`.
- **Work-claim job table** (compare-and-swap): claim jobs with no message queue, which aligns with the md's "MQ is out".
- **Optional:** 1-D stencil for a scaling benchmark.
- **Why:** the md targets "modern back-office architectures". These are typical service-fabric patterns. Each directly demonstrates an advantage of one-sided ops or atomics. The stencil is only a conventional scaling benchmark.

### D15. Tooling: own tiny test and benchmark harness **[DEFAULT]**
No GoogleTest, Catch2, Boost. **Why:** footprint is the top grading priority, and we control the benchmark methodology (warm-up, percentiles, CSV output).

### D16. Windows teammate: WSL2 with mirrored networking **[USER]**
One POSIX codebase for all three laptops. **Fallback:** Linux VM with bridged networking or a cloud Linux VM. **Cutoff:** Tue Dec 1 evening.

### D17. Bindings: Python via `ctypes` over the C ABI **[DEFAULT, stretch]**
Zero new dependencies. Answers "multi-language support" and lets us measure binding overhead.

### D18. Build: CMake with optional gRPC **[DEFAULT]**
Core builds with only a C++17 compiler and CMake. `-DPGASNET_WITH_GRPC=ON` pulls gRPC/protobuf. **Note:** gRPC is wire-compatible across versions, so exact version pinning is less critical. Still record versions in `INSTALL.md`. All three laptops need gRPC installed to run cross-host gRPC tests (all PEs must use the same transport).

### D19. Every decision and observation carries a specific reference **[USER requirement]**
- **Choice:** every design decision (D1-D22) and every experimental claim is tied to a **specific source** (document, section or paper, with the exact page, section or figure when quoting) in the reference map (§12.1). The report's design chapter has a "Basis" line under each decision, and the claims ledger (§8.4) links each result to a reference *and* to raw data.
- **Why:** the project is graded on research with "proper backing and justification". A reference proves why we chose something, while data proves that it behaves as claimed. We need both.
- **Rule:** if a decision has no supporting source, we say so and treat it as a hypothesis we tested (with the experiment ID), not as an established fact.

### D20. Observations always come with causes (root-cause method) **[USER requirement]**
- **Choice:** no number goes into the report without an **Observation → Cause → Evidence** entry (protocol in §8.5). We instrument the library so latency can be **decomposed by stage**, and we confirm each cause with a **controlled experiment that changes one variable**, not by guessing.
- **Why:** the greensheet says "your research and quantitative support can win the day" and penalizes superficial work. "p99 is 3 ms" is an observation. "p99 is 3 ms because a delayed-ACK interaction stalls small writes, confirmed by the 40 ms stall disappearing when `TCP_NODELAY` is set and packet traces showing the pause" is understanding.
- **Applies to negative results too:** where PGAS loses, or a litmus test is violated, we explain the mechanism.

### D21. Code economy: refactor to remove extra code **[USER requirement]**
- **Choice:** a deliberate, scheduled refactoring effort (§5.9), with lines of code tracked per module and reported before and after.
- **Why:** the md ranks a small footprint highest, and the greensheet grades quality, not LoC. Less code means fewer bugs, a lower review burden, a smaller binary, and an easier story for "cost of ownership". It also guards against bloat from AI-generated code, which the greensheet calls out.
- **Key tactics:** one definition expands to the many typed `shmem_*` variants (templates/X-macros). A single shared op-handler is used by both transports. No duplicated encode/decode. No dead code. A minimal Transport interface.

### D22. Division of work: equal, finishable alone, handed off in writing **[USER requirement]**
- **Options:** (a) split by layer with continuous integration between people (the earlier version), or (b) split so each person finishes a self-contained part with its own test setup and hands it off in writing.
- **Choice:** (b). Detail in §6: three work-package lists of 52 h each, 20 h of identical common work each, handoffs H1-H4, a contract freeze on Tue noon, and an equality check at every gate.
- **Why:**
  - Hardware access is limited (two router sessions), and the team can't predict when the three laptops can be together. Each part therefore has its own **no-router test setup**: a loopback fabric (core), localhost TCP with a fake handler (transport), and localhost plus loopback (eval and gRPC).
  - The finished part and the handoff document let the next person start without waiting for a meeting, and they make each person's contribution visible. The greensheet grades contribution individually.
  - Equality is explicit and checkable with estimated and logged hours, not assumed. The rebalancing rule (§6.4) says what moves if the gRPC adapter is cut.

---

## 3. Requirements checklist (traceable)

### 3.1 Hard constraints from the md

| # | Constraint | Our compliance |
|---|---|---|
| C1 | Python or C/C++ only. No Java/JS/C#/Swift/UI | C++17 core. Optional Python via `ctypes`. |
| C2 | No OpenMPI | Not used. Concepts only. |
| C3 | Non-JSON/web comms | Binary TCP framing and gRPC/protobuf. |
| C4 | No MQ, DB, cache, licensed software | None. |
| C5 | Peer-based, no SPOF | Full mesh, static peers, dissemination barrier. |
| C6 | **Minimal dependencies (top grade priority)** | Zero-dependency core. gRPC optional. Footprint measured (E11). |
| C7 | Library `.a`/`.so` with test cases | CMake builds both. |
| C8 | 2+ hosts on a real network, no WiFi ad hoc | 3 laptops, Ethernet via router. |
| C9 | Report with citations and design justification | §12. |
| C10 | One-slide poster + live demo | §13, §14. |
| C11 | **Specific references for the solution** (stated by team lead) | Reference map by decision and experiment (§12.1), basis line under every decision (D19). |
| C12 | **Focus on cause along with observations** (stated by team lead) | Observation-Cause-Evidence protocol (§8.5), built-in tracing, controlled experiments (D20). |
| C13 | **Code refactoring to reduce extra code** (stated by team lead) | Code economy plan (§5.9), refactor passes in the schedule, before/after LoC in the report (D21). |

### 3.2 Greensheet
- Graded on quality, originality and effort, not LoC or "AI-ness". Penalties for excessive AI, de-tuning, falsified results, copying, non-participation.
- Submission: one per group. Folder includes the team name. Report with members on the cover and a **contribution appendix**. Install notes `.md`. Source and test data only (no libs/jars/build output). Zip, upload to Canvas, **no email**.
- Mini = 10 of 80 points. Grades are individual and curved.

---

## 4. Architecture

```
 Laptop 1 (PE0)              Laptop 2 (PE1)              Laptop 3 (PE2)
┌───────────────────┐      ┌───────────────────┐      ┌───────────────────┐
│ App (service)     │      │ App (service)     │      │ App (service)     │
│  shmem_* / pgx_*  │      │  shmem_* / pgx_*  │      │  shmem_* / pgx_*  │
│ Core: heap, alloc │      │ Core: heap, alloc │      │ Core: heap, alloc │
│  atomics, fence,  │◄────►│  atomics, fence,  │◄────►│  atomics, fence,  │
│  quiet, barrier,  │      │  quiet, barrier,  │      │  quiet, barrier,  │
│  RPC handlers     │      │  RPC handlers     │      │  RPC handlers     │
│ Transport iface   │      │ Transport iface   │      │ Transport iface   │
│  ├ TCP (default)  │      │  ├ TCP (default)  │      │  ├ TCP (default)  │
│  └ gRPC (option)  │      │  └ gRPC (option)  │      │  └ gRPC (option)  │
│ Failure detector  │      │ Failure detector  │      │ Failure detector  │
└───────────────────┘      └───────────────────┘      └───────────────────┘
        └────────── full mesh, wired Ethernet via router (WiFi off) ──────────┘
```

- Every PE is both server (applies incoming ops to its heap slice) and client.
- Local accesses use direct memory (fast path, no I/O).
- **Caveat stated in the report:** a library thread on the target applies each op. We achieve application-level one-sidedness, not RDMA.

### 4.1 Internal Transport interface (draft v2, freeze pending, see §6.6)

```cpp
// Initiator side, implemented by each backend. Target side (OpHandler) is implemented by the core.
class Transport {
  virtual Err Put(int pe, uint64_t off, const void*, size_t, bool blocking);
  virtual Err Get(int pe, uint64_t off, void*, size_t);
  virtual Err Atomic(int pe, AtomicOp, uint64_t off, uint32_t width, int64_t a, int64_t b, int64_t* old);
  virtual Err Call(int pe, uint32_t id, const void* in, size_t, void* out, size_t cap, size_t* outlen);
  virtual Err SignalBarrier(int pe, uint64_t epoch, int round);
  virtual Err Quiet();                      // wait for outstanding puts
  virtual bool PeerAlive(int pe);           // non-blocking
  virtual void Start();                     // once, after install; hold incoming requests until then
  virtual void Shutdown();                  // may repeat
};
class OpHandler {                           // called by transports when a request arrives
  virtual Err ApplyPut / ApplyGet / ApplyAtomic / ApplyCall;
  virtual void OnBarrierSignal(int from, uint64_t epoch, int round);
  virtual void* HeapSlice(uint64_t off, size_t n, Err* err);   // zero-copy bulk access
};
Config ConfigFromEnv(Err*);  std::unique_ptr<Transport> MakeTransport(const Config&, OpHandler*, Err*);  // M4
```
The authoritative version, with the full contract comments, is `work/src/transport.h`.
A **loopback fake transport** (in-process) is written first so Core, tests and benchmarks can progress before any network code works.

---

## 5. Technical design

### 5.1 Operations

| Op | Behavior |
|---|---|
| `shmem_putmem` | Returns when the source buffer is reusable (spec). We apply the stronger rule: *blocking put returns after the target applied it*, simpler to reason about. Documented as a deliberate choice. |
| `*_nbi` | Copies source internally. Completion only guaranteed after `shmem_quiet` or a barrier. |
| `shmem_getmem` | Blocking round trip. |
| Atomics | Executed on the target with hardware atomics on 4/8-byte aligned locations. |
| `shmem_fence` | Orders puts to the **same** PE. Free when one in-order connection exists. |
| `shmem_quiet` | Waits for acknowledgement of all outstanding puts to all PEs. |
| `shmem_barrier_all` | `quiet` then dissemination barrier. |
| `pgx_call` | RPC to a registered handler on the target. |

Large transfers are **chunked**. Chunk size is a measured parameter (E7).

### 5.2 Threading
- Per-PE: acceptor thread, one reader per inbound connection, worker pool for handlers.
- Client side: a send queue per peer, an outstanding-ops counter for `quiet`.
- gRPC backend: callback API with bounded thread pool, one bidirectional stream per source→target pair for puts (to preserve ordering).

### 5.3 Consistency model (the "coherency" result)
1. **Per-pair order:** all requests from PE *i* to PE *j* (puts, gets, atomics, calls, barrier signals) are applied in issue order. This is a transport requirement; the loopback fabric, including its delayed mode, obeys it.
2. **No cross-target ordering** without `quiet`/`barrier`.
3. Blocking put returns after the target applies it. `_nbi` has no guarantee until `quiet`.
4. `put`/`get` are **not atomic** vs concurrent access (torn reads possible). Atomics are atomic **only with respect to other atomics**.
5. After `barrier_all`, all prior puts by all PEs are visible to all PEs. `sync_all` synchronizes but does not complete outstanding puts.
6. `pgx` seqlock reads (D12, implemented) provide **torn-read-free** reads of versioned regions.
7. Nothing stronger. No sequential consistency, no automatic cache coherence.

Each rule has a litmus test (§7), and the report states for each whether it held over N runs and where we saw violations of the *negative* tests (for instance, intentionally omitting `fence` across two targets).

### 5.4 Barrier
Round *k*: PE *i* signals PE *(i + 2^k) mod N* and waits for the signal from *(i − 2^k) mod N*. Epoch numbers guard against stale or early signals. Fails with an error if a peer is dead (`PeerAlive`) or the deadline passes (one deadline for the whole barrier). A failure is not propagated: PEs not adjacent to the dead one find out only when the deadline passes, and the PE group is then considered broken.

### 5.5 Failure detection
Heartbeat about every 500 ms, suspect after K misses (parameters justified by experiment E8). Deadlines on every wait. No data recovery (stated).

### 5.6 Rules and error checks extracted from the blueprint (report table)
From reading the OpenSHMEM spec, SOS, and OSHMEM concepts, we build a table: **rule → source (citation) → how we enforce it → test**. Seed list to verify against the spec:
- `shmem_init` before any call, once only. Calls after `finalize` are errors.
- `shmem_malloc` is collective: all PEs, same sizes, same order. The spec includes synchronization, so verify the exact wording.
- PE index must be in range. Remote address must lie in the symmetric heap.
- Alignment and size rules for typed ops and atomics.
- Behavior on overlapping or concurrent accesses.
- `wait_until` semantics (local memory only, comparison constants).
- What the spec leaves undefined, so we know what we must define ourselves.

### 5.7 Assumptions of the original environment that don't hold here (handled and documented)

| Original assumption | Why it breaks | Our handling |
|---|---|---|
| Launcher (PMI/`oshrun`) provides ranks and wiring | No launcher, no extra dependency | Peer file and environment variables (D6) |
| Same binary and OS on all nodes, so symmetric **static data** works | Our laptops run different OSes and architectures | Heap-only symmetric memory (D7) |
| HPC fabric with RDMA | Commodity Ethernet | Application-level one-sidedness (stated honestly) |
| Failures abort the whole job | A service must survive | Error mode and failure detection (D10) |
| Homogeneous hardware | arm64 and x86-64, mixed OS | Handshake checks endianness and arch. Fixed-width wire formats. |
| Trusted closed network | Not necessarily | **Out of scope**: no authentication or encryption. Stated in limitations. |

### 5.8 Corner cases to test explicitly
Out-of-range PE, out-of-bounds offset/length, zero-length ops, misaligned atomics, self-target (local path), message larger than chunk size, heap exhaustion, malloc order mismatch, late or absent peer at init, peer death mid-barrier, slow peer, duplicate init, use before init, version/heap-size/arch mismatch, concurrent puts to overlapping ranges, handler not registered, handler exceeding output capacity.

### 5.9 Code economy and refactoring plan (D21)

**Design for less code from the start** (cheaper than cleaning up later):

| Source of duplication | Tactic |
|---|---|
| OpenSHMEM has dozens of typed variants (`shmem_long_put`, `shmem_int_put`, `shmem_long_atomic_fetch_add`, ...) | Write each operation **once** as a template, and expand to the typed C names with a single X-macro list. No hand-copied variants. |
| Two transports apply the same operations to the heap | One shared **`OpHandler`** (apply put/get/atomic/call to the local heap, with bounds and alignment checks). TCP and gRPC servers only decode and forward to it. |
| Encode/decode of requests | One wire-format module. The gRPC backend maps protobuf messages to the same internal request struct, so there is a single code path for semantics. |
| Error checking repeated in every API call | One `Report()`/`With()` pair in `report.h` and one error path (D10); argument checks live once in `Runtime`, driven by the rules table (§5.6). |
| Tests and benchmarks re-implementing setup | One shared harness (init, timing, stats, CSV) used by tests, benchmarks and apps. |
| Apps repeating boilerplate | Apps are short clients of the public API. Common launch and peer-config code lives in one place. |
| Transport interface growth | Keep it at the minimal methods in §4.1. Add a method only if two callers need it. |

**Rules (self-check before handing off; the receiver re-checks them, §6.5):**
- No dead code, no commented-out code, no unused parameters or functions. The build uses `-Wall -Wextra -Wpedantic -Werror` (`PGASNET_WERROR=ON` is the default).
- Remove unreferenced symbols: build with `-ffunction-sections -fdata-sections` and link with dead-strip (`--gc-sections` on Linux, `-dead_strip` on macOS), then list symbols with `nm` to confirm nothing unused remains. *(Not set up yet: part of refactor pass 2.)*
- Prefer the standard library over new helpers. No hand-written container or string utilities when `std::` has them.
- A function that exceeds roughly one screen, or a block copied twice, is refactored before merge.
- A feature that is not exercised by a test, an app, or an experiment is cut (this is also how we keep scope honest).

**Measure it:**
- Track lines of code per module (`cloc`, a measurement tool only, not shipped) at G1, G3 and final. Record in `data/loc.csv`.
- Report **before/after LoC for each refactor** and the reason. Also report binary and library size, because that links code economy to the footprint priority (E11).
- Report the share of the code that is shared between transports, which is the evidence for the `OpHandler` design.

**Scheduled refactor passes:**
1. **At H1 (Wed):** consolidate wire format and op-handler before the gRPC backend gets far, so the adapter reuses them.
2. **Fri night at feature freeze (G3):** a full pass on the whole repo: dedupe, delete unused paths, simplify APIs.
3. **Sun Dec 6, before packaging:** final cleanup, `nm`/warning check, LoC and size recorded.

Each owner refactors their own module and runs the checklist above before handing it off. The receiver of the handoff re-checks it (§6.5).

---

## 6. Division of work: equal, hardware-independent, handoff-based (D22)

### 6.1 Design goals of the split
1. **Equal.** Each person owns about **52 h of estimated work** plus the same **20 h of common work** (§6.3). Totals are checked in §6.4 and re-checked at every gate.
2. **Finish and test your part alone, with no router.** Nobody waits for hardware or for another person:
   - **Neeraja (Core):** tests on a **loopback fabric** (several PEs as threads in one process). Nothing else is needed.
   - **Mac teammate (Transport):** tests the TCP backend on **127.0.0.1 with several processes**, using a tiny fake handler until the real core is handed off.
   - **Windows teammate (Eval/gRPC):** builds harness, baselines and tests against the frozen headers and the loopback fabric once handed off, and tests gRPC on localhost.
   - The router is only needed for **Sessions A and B**.
3. **Each part ends in a written handoff** (template §6.5). The receiver runs the checklist in it and signs off. This is how work moves between people, and it makes contribution visible.
4. **Parity:** each person owns a subsystem (code), its tests, one app, report sections, one poster or demo item, cause analysis (OCE), a refactor pass, and one stretch item.

### 6.2 Work packages (estimated hours, rough)

Tags: **[M]** must ship, **[S]** should (cut after the musts if time runs short). Stretch items are listed separately and are not counted.

#### Neeraja (Mac): Core, API and handoff. Total 52 h

| ID | Package | h | Tag |
|---|---|---|---|
| N1 | Contract headers: `shmem.h`, `pgx.h`, `transport.h` (Transport and OpHandler interfaces, Config) | 3 | M |
| N2 | Symmetric heap, collective allocator, pointer-offset conversion, argument and bounds checks | 4 | M |
| N3 | API layer: typed `shmem_*` generated from one X-macro list, error modes, `pgx_errno` | 4 | M |
| N4 | Target-side `OpHandler` (apply put/get/atomics, alignment, atomic-safe small stores), initiator routing and local fast path, `PGASNET_TRACE` hooks | 6 | M |
| N5 | `fence`/`quiet`, dissemination barrier, `wait_until` | 5 | M |
| N6 | Remote procedure registry and `pgx_call` | 3 | M |
| N7 | **Loopback fabric** and runner (the in-process test transport, with a "kill a PE" switch) | 4 | M |
| N8 | Core unit tests: allocator, bounds, atomics contention, barrier, RPC, error paths | 5 | M |
| N9 | **`HANDOFF-core.md`** and the receiver's acceptance checklist | 2 | M |
| N11 | Config-table app (a coherent-read use case) | 4 | M |
| N12 | Report sections: background, API and semantics, consistency, barrier, RPC and coherence | 6 | M |
| N13 | Demo lead (runs the live demo, owns the run-of-show) | 3 | M |
| N14 | Poster layout and story (uses the plots from the Windows teammate) | 3 | M |
| | *Extra, done:* seqlock coherent read and validated cache (D12). Still to run: E12, its measurement. | | |

#### Mac teammate: Transport and fault handling. Total 52 h

| ID | Package | h | Tag |
|---|---|---|---|
| M1 | Wire format, framing, `Hello` handshake (version, rank, heap size, endianness, arch) | 6 | M |
| M2 | Connections, ordered puts, acks, `quiet`, chunking, worker pool | 10 | M |
| M3 | get / atomics / call / barrier-signal over the wire, hooked to the `OpHandler` | 6 | M |
| M4 | Peer-file parser, `ConfigFromEnv`, `MakeTransport` glue (init path) | 3 | M |
| M5 | Heartbeat failure detector and deadlines, `PeerAlive` | 6 | M |
| M6 | Transport tests (multi-process on localhost, fake handler first) and failure tests | 6 | M |
| M7 | `PGASNET_TRACE` hooks in the transport | 2 | S |
| M8 | Rate-limiter app (atomics) | 4 | M |
| M9 | Report sections: transport design, failure handling, dependency table | 6 | M |
| M10 | Failure-injection demo | 3 | S |
| | *Stretch:* epoll/kqueue ablation, gossip discovery | | |

#### Windows teammate: gRPC backend, evaluation and environment. Total 52 h

| ID | Package | h | Tag |
|---|---|---|---|
| W1 | Environment: WSL2 mirrored networking, firewall, `iperf3`, network scripts | 4 | M |
| W2 | gRPC backend (proto and adapter reusing the shared `OpHandler`) | 12 | S |
| W3 | Benchmark harness (timing, stats, CSV) and echo baselines (raw TCP, gRPC) | 6 | M |
| W4 | Central-server "cache model" baseline (for E5) | 4 | M |
| W5 | Litmus and veracity tests (derived from the rules table) | 5 | M |
| W6 | Work-claim app (compare-and-swap) | 4 | M |
| W7 | `run_tests.sh` / `run_bench.sh`, plot scripts, LoC and size tracking | 5 | M |
| W8 | Report: methodology, results, scaling, footprint, adoption cost, limitations. Merges OCE table, claims ledger and `citations.md` | 8 | M |
| W10 | **Rules table** (spec rules to enforcement to test, §5.6), feeding W5 | 4 | M |
| | *Stretch:* SOS baseline (E13), `ctypes` binding | | |

### 6.3 Common work (the same 20 h each)

| Item | h |
|---|---|
| Read and freeze the contract headers (Day 1) | 1 |
| Cause-analysis (OCE) entries for your own subsystem (§8.5) and Basis lines for your own decisions | 3 |
| Refactor pass on your own module, with LoC and size recorded (§5.9) | 3 |
| Router sessions A and B (3 h + 5 h) | 8 |
| Receive and verify the handoffs you get: run the acceptance checklist, take a short walkthrough from the author, read the code you will depend on, log issues (§6.5) | 3 |
| Final proofreading, packaging, claim checks | 2 |
| **Total** | **20** |

**No assigned code reviewer.** Quality control is built into the process instead: the author's self-check (tests, §5.9 checklist), the receiver's acceptance checklist and walkthrough at each handoff (§6.5), the claims-ledger check at G5, and everyone's obligation to be able to explain all code at the demo. The cost is that nobody is formally assigned to catch another person's mistakes, so keep tests thorough and ask the author whenever something in a handoff is unclear.

### 6.4 Equality check (estimate vs actual)

| | Owned | Common | **Total** | Must-ship part of owned | Optional (stretch, not counted) |
|---|---|---|---|---|---|
| Neeraja | 52 | 20 | **72** | 52 | seqlock/cache (done) |
| Mac teammate | 52 | 20 | **72** | 47 | epoll ablation, gossip |
| Windows teammate | 52 | 20 | **72** | 40 | SOS baseline, `ctypes` |

#### Hours by teammate

The original 72-hour figures were planning targets, not a course requirement.
The table below gives a more realistic **commit-based allocation estimate**
from the authored implementation, integration, evaluation, and documentation
work. Git history cannot establish elapsed time, so these are not claimed as
actual timesheets; actual totals remain for each teammate to confirm in
`handoff/CONTRIBUTIONS.md`.

| Teammate | Commit-based estimate | Actual hours | Commit evidence |
|---|---:|---:|---|
| Neeraja | **40 h** | **TO CONFIRM** | Core/runtime, config-table, TCP integration fixes, router evidence, and documentation commits |
| Vandan | **18 h** | **TO CONFIRM** | Initial TCP transport, peer setup, and three-device transport commit |
| Dhruv | **27 h** | **TO CONFIRM** | Evaluation kit, benchmarks, correctness apps, WSL2 verification, report figures, and rules-table commits |

- **These are rough estimates, not measurements.** Everyone keeps a short time log (`CONTRIBUTIONS.md`: date, package ID, hours). **At gates G-contract, H1, G2 and G3, compare actual to estimate and move work** so totals stay within about 2 h of each other.
- **72 h per person is above the greensheet's ~45 h guideline per assignment.** Treat the **[S]** items and stretch items as the first cuts (see §16 for the cutting order).
- **Rebalancing rule if the gRPC adapter (W2, 12 h) is cut:** Neeraja's config-table app (N11, 4 h) and poster layout (N14, 3 h) move to the Windows teammate. The result for must-ship owned work is Neeraja 45 h, Mac teammate 47 h, Windows teammate 47 h (40 + 7).
- **If a stretch item is taken on,** it goes to whoever has the fewest hours left.

### 6.5 Handoff protocol

Each person produces `handoff/HANDOFF-<part>.md` when their part is ready: **core** (Neeraja), **transport** (Mac teammate), **eval** (Windows teammate). A handoff is complete only when the receiver runs the checklist and writes "accepted on <date>, by <name>" at the bottom. If anything fails, the owner fixes it and the receiver re-runs.

**Template (every handoff has these sections):**
1. **What is done:** feature list with status (done / partial / not done).
2. **Build and run:** exact commands, expected output, tested platforms (macOS arm64, WSL2).
3. **Interfaces:** headers and functions, who calls whom, threading and locking rules, ownership and lifetime rules, anything a caller must **not** do (for example, "`PeerAlive` must be non-blocking and must not call back into the runtime").
4. **Tests:** what exists, how to run it, current results, and what is **not** tested.
5. **Decisions and references:** decision IDs (D1-D22) with their Basis lines.
6. **Known issues, limits, gotchas.**
7. **What the receiver does next:** specific tasks, in order.
8. **Acceptance checklist:** a short list of commands the receiver runs to prove it works.
9. **Hours log** for the part.

**Handoff chain (who receives what):**

| Handoff | From → To | Content | Receiver's acceptance check |
|---|---|---|---|
| **H1: Core** | Neeraja → Mac teammate and Windows teammate | Contract headers, core library, loopback fabric, core tests, `HANDOFF-core.md` | Build and run the core tests on a Mac (Mac teammate) and on WSL2 (Windows teammate). This also proves portability across your hardware **without the router**. |
| **H2: Transport** | Mac teammate → Neeraja and Windows teammate | TCP backend, peer parser, init glue, localhost/cross-host tests, canonical `HANDOFF-transport.md` | Run the core tests over TCP on 127.0.0.1 and WSL2; record formal sign-off. |
| **H3: Eval kit** | Windows teammate → Neeraja and Mac teammate | Harness, baselines, scripts, litmus tests, rules table, `HANDOFF-eval.md` | Run `run_tests.sh` and a short dry-run of `run_bench.sh` on localhost (Neeraja, Mac teammate). |
| **H4: gRPC** | Windows teammate → all | gRPC backend and addendum to `HANDOFF-eval.md` | Run the same tests on the gRPC backend on localhost. |

### 6.6 Contract freeze
- `include/shmem.h`, `include/pgasnet/pgx.h` and `src/transport.h` (Transport and OpHandler interfaces, `Config`) are drafted by Neeraja (N1). The plan was to freeze them at Tue Dec 1, noon. **That did not happen:** the review after H1 changed the contract (v2, see the 2026-12-01 entries in `handoff/CHANGELOG-contract.md`), and the teammates have not confirmed it yet. **The freeze takes effect when both teammates have read v2 and said yes.**
- After the freeze, any change needs agreement from all three and a one-line entry in `handoff/CHANGELOG-contract.md`.
- Why this makes the split work: Mac teammate builds the TCP backend against `transport.h`, Windows teammate builds the harness against `shmem.h`, and Neeraja builds the core against both, **all in parallel**.

### 6.7 Parity check (what each person owns)

| | Code subsystem | Tests | App | Report | Poster / demo | OCE + Basis | Refactor | Stretch | Handoff |
|---|---|---|---|---|---|---|---|---|---|
| Neeraja | Core, API, loopback | Core | Config table | 6 h | Demo lead, poster | Yes | Yes | Seqlock/cache | H1 |
| Mac teammate | TCP, failure detection | Transport | Rate limiter | 6 h | Failure demo | Yes | Yes | epoll ablation | H2 |
| Windows teammate | gRPC, harness, baselines | Litmus, veracity | Work-claim | 8 h | Results demo, plots for poster | Yes | Yes | SOS, `ctypes` | H3, H4 |

Roles can still be swapped at meeting #1. If so, swap whole rows and re-check §6.4.

### 6.8 Status board (update at every gate)

| Packages | Status (Tue Dec 1, evening) |
|---|---|
| N1 to N9 (core, loopback, tests, handoff) | Done and pushed. 44 loopback tests plus 6 TCP tests and Dhruv's 10. Contract is v2, freeze pending. |
| D12 (coherent reads, extra) | Done, tested. E12 (its measurement) not run. |
| N11 (config-table app) | Done on loopback and over the three-laptop TCP transport; cached, seqlock and RPC modes passed. |
| N12 to N14 (report sections, demo lead, poster) | Evaluation report sections and figures drafted; full report merge, poster, and demo rehearsal remain. |
| M1 to M5 (wire format, connections, operations, start-up, failure detection) | Done (Dec 7), reviewed and fixed, works across processes and across the three laptops. |
| M6 (transport tests) | Covered by `tests/test_tcp.cpp` (6 tests). Vandan's own tests: none yet. |
| M7 to M10 (trace marks, rate-limiter app, failure demo, handoff) | Rate limiter, failure demo and handoff are complete; trace/optional ablation work is not required for MVP. |
| W2 (gRPC) | Not started (optional). |
| W3, W4, W5, W6, W7 (harness, baselines, litmus and veracity tests, work-claim app, scripts) | Done (Dec 7, Dhruv); co-located and cross-host result sets are recorded and labelled. |
| W1, W10 (WSL2 results, rules table) | WSL2 release/ASan/UBSan/TSan results reported in `HANDOFF-eval.md`; `RULES-TABLE.md` and the exact PDF section/page citation map are complete. |
| H1 (core handoff) | Written. Acceptance by both teammates pending. |
| Router sessions A and B | Completed; results and final cached-mode evidence are in `handoff/ROUTER-SESSION-RESULTS.md`. |

---

## 7. Test plan

| Level | What |
|---|---|
| Unit | Allocator, bounds, alignment, offset math, peer-file parsing, wire encoding/decoding |
| Loopback | N PEs as processes on localhost, over TCP and gRPC |
| Litmus | **Message passing:** `put data; fence; put flag` vs `wait_until flag; read data`, 10⁶ iterations. **Negative:** omit `fence` across two *different* targets and record violations. Seqlock torn-read test. |
| Atomics | N PEs × M increments on one counter must equal N·M exactly. CAS-based lock mutual exclusion. |
| Barrier | No PE leaves before all arrive. Many epochs. Late joiner. |
| RPC | Handler registration, large payloads, error propagation, timeouts |
| Failure | Kill a PE mid-run: barrier errors out within the timeout, puts to the dead PE report errors, survivors continue |
| Cross-host | Same suites on 3 laptops (arm64 + x86-64, macOS + WSL2) |
| Large data | 1 MB to 64 MB transfers with checksums |
| **Veracity at scale** | Invariants (checksums, counters, no lost updates) at N = 2, 3, 6, repeated runs. Logs retained. |

One command (`scripts/run_tests.sh`) runs everything. Pass rates and flaky tests go in the report.

**Status:** the core's 44 loopback tests and 6 TCP tests (`tests/test_tcp.cpp`, one process per PE over real sockets) cover the Unit, Loopback, Litmus, Atomics, Barrier, RPC and Failure rows; `ctest --test-dir work/build` runs them plus the config-table app. The three-laptop session covered the required cross-host correctness and benchmark rows, with raw evidence in `work/data/` and `handoff/ROUTER-SESSION-RESULTS.md`. WSL2 release and ASan/UBSan pass 60/60; TSan remains 59/60 with one documented cross-process race warning. gRPC and stretch experiments remain optional.

---

## 8. Evaluation plan

### 8.1 Hardware (documented in the report)
2× MacBook Air M5 (arm64, fanless), 1× Windows laptop (x86-64, WSL2), USB Ethernet adapters, a D-Link DGS-1005G (unmanaged 5-port Gigabit switch; no DHCP, so static IPs), WiFi **off**, laptops plugged in. Record CPU, RAM, OS, kernel, compiler, adapter speed. Threats to validity: thermal throttling on fanless Macs, WSL2 overhead, USB NIC variation. Label cross-host vs co-located results.

### 8.2 Floors and ceilings (normalization)
- `ping` and `iperf3` for each host pair (Windows blocks ICMP by default: use TCP tests).
- Raw TCP echo and gRPC unary echo as **latency floors**.
- **Efficiency** = measured ÷ floor (latency) and measured ÷ `iperf3` (bandwidth).

### 8.3 Experiments

| ID | Experiment | Variables | Metrics |
|---|---|---|---|
| E1 | Put/get latency | 8 B → 16 MB, blocking | median, p95, p99, CI |
| E2 | Throughput | `put_nbi` + `quiet`, pipeline depth 1…512 | ops/s, MB/s, % of iperf3 |
| E3 | Atomics | fetch_add, CAS, contended and uncontended | ops/s, latency, fairness |
| E4 | Barrier | N = 2, 3 (cross-host), 6 (2 PEs per host, labeled) | µs/barrier |
| E5 | **PGAS vs central server ("cache model")** | A writes → B observes. PGAS: put into B's heap, B `wait_until` locally. Baseline: A sets on a central server, B polls get. | end-to-end visibility latency, CPU, hops |
| E6 | Scaling | Aggregate throughput for N = 2, 3, 6, and weak scaling of apps | speed-up, efficiency |
| E7 | Design ablations | TCP vs gRPC, threads vs poll, channels, pool size, chunk size | deltas |
| E8 | Failure | Kill a PE. Detection time, blocked-op return time, false positives under load | ms |
| E9 | Applications | Rate limiter, config table, work-claim (optional stencil) vs naive RPC-only versions | runtime, scaling, LoC |
| **E10** | **One-sided vs remote procedure** | Same task two ways: remote counter increment via atomic vs `pgx_call`. Read-and-reduce a table via `get` vs `pgx_call` returning 8 B. Sweep payload size. | latency, bytes moved, **crossover size** |
| **E11** | **Footprint vs performance** | TCP-only vs +gRPC: dependency count and tree, binary/library size, build time, install steps, plus E1/E2 results | the "dependency vs bespoke" answer |
| **E12** | **Coherence cost** (stretch) | Plain get vs seqlock read vs validated cache, sweeping size and write rate | validation latency, hit rate, retries |
| E13 | Optional SOS baseline | Same source programs compiled against SOS | relative latency/throughput |

### 8.4 Methodology rules
- Warm-up discarded. At least 30 trials or 10-second runs. Report **median and p99 with 95% CIs**, not only means.
- Mention coordinated omission when discussing tail latency.
- Raw CSV for every run in `data/`. Plots generated by script. **No hand-edited numbers.** Keep a **claims ledger**: every claim in the report → the data file or citation that supports it.
- State hypotheses *before* looking at results. Report negative results.
- Every claim in the ledger carries three links: **data file**, **cause evidence** (§8.5), and **reference** (§12.1).

### 8.5 Cause analysis protocol: observations with causes (D20)

**Principle:** an observation is only a result once we can say *why*, with evidence that would have come out differently if the cause were wrong.

**Step 1. Instrument for decomposition.** Add a compile-time `PGASNET_TRACE` option (off in release, no cost when off) that timestamps each operation at fixed stages using `steady_clock`:

```
t0 app call → t1 request built → t2 send() returned → t3 target received
→ t4 target applied → t5 ack sent → t6 ack received → t7 app call returned
```
Cross-host stages use a measured clock offset (ping-pong half-RTT estimate), or we only report stages measured on a single host's clock (t0, t1, t2, t6, t7 on the client, t3-t5 on the target). This yields a **latency breakdown**: client overhead, serialization, kernel and network, target apply, ack path. The "network floor" from the raw echo baseline (§8.2) tells us what the transport itself costs.

**Step 2. Record each finding in an OCE table** (report appendix and `data/oce.csv`):

| ID | Observation (with data file) | Hypothesized cause | Test that could refute it | Evidence | Verdict | Reference |
|---|---|---|---|---|---|---|
| e.g. O-07 | p99 put latency far above the median at 64 B | *(a hypothesis, not a conclusion)* | Toggle the suspected setting. Compare packet trace timing. | plot + trace | confirmed / refuted / unresolved | cited source |

**Step 3. Confirm by a controlled change of one variable** (ablation, E7). Examples of cause candidates to test, **not** to assume:
- **Small-message stalls:** Nagle's algorithm and delayed ACKs (toggle `TCP_NODELAY`).
- **Wake-up latency:** thread hand-off and context switches (compare blocking, spinning and worker-pool designs).
- **Copy cost:** extra `memcpy`s and protobuf serialization copies (vary payload size and watch the slope).
- **Framing overhead:** HTTP/2 framing and gRPC thread pool vs bare TCP (E7, E11).
- **Network limits:** USB Ethernet adapter, offloads, and any WiFi leakage (compare `iperf3` ceilings, check the active interface).
- **Hardware effects:** thermal throttling on fanless Macs, WSL2 virtualization overhead, CPU frequency (repeat runs, cool-down, compare a native Linux run if available).
- **Contention:** the atomic path, a lock on the heap, or the worker pool (E3 with varied contention).
- **Ordering anomalies in litmus tests:** which mechanism allowed the reorder (different connections to different targets, no `quiet`). Verify by adding `fence`/`quiet`.

**Step 4. Use tools to see, not guess:**
- Packet-level view: `tcpdump` or Wireshark (works on macOS and Linux/WSL2).
- Syscall and CPU view: `strace -T` and `perf` on Linux/WSL2 (WSL2 may need a matching `perf` build, so treat it as optional). On macOS: `sample` or Instruments Time Profiler.
- Built-in stage timing from Step 1 is the primary, portable source because it works identically on all three laptops.

**Step 5. Link the cause to a reference.** Where a known mechanism explains the cause (for example Nagle/delayed ACK, HTTP/2 flow control, memory-model reordering), cite it (§12.1). Where we find something *not* explained in the literature, say so and show the experiment.

**Ownership:** each person writes the OCE entries for the subsystem they own (Neeraja: core, atomics, barrier, RPC and coherence. Mac teammate: TCP, failure detection. Windows teammate: gRPC, baselines, scaling, network and hardware effects). The Windows teammate merges them into the single table, and each entry is checked at merge time for whether its evidence actually rules out the alternatives.

### 8.6 "Worth" criteria for applications
An app is worth it if the PGAS approach shows a measurable advantage on at least one metric (latency, bytes on the wire, owner CPU, lines of code, dependencies) vs the naive RPC or central-server version. Report where it **doesn't**.

### 8.7 Adoption and ownership
- LoC and API calls to write each app, with and without our library (and vs plain gRPC).
- **OpenSHMEM source compatibility** (what percentage of a sample of OpenSHMEM programs compile unchanged).
- Dependency tree, build time, binary size, time-to-first-run for a teammate using `INSTALL.md` only.
- Cost of change (API stability, versioned handshake) and sunset (compatibility makes migration mostly a re-link).
- **Multi-language:** C/C++ native, Python through `ctypes` (measure overhead).

---

## 9. Dependency justification

| Dependency | Needed for | Required? | Alternative |
|---|---|---|---|
| C++17 stdlib, POSIX sockets, pthreads | Core, TCP backend | Yes | none |
| CMake | Build | Yes (course standard) | Make |
| gRPC and protobuf (+ abseil, c-ares, ...) | Optional gRPC backend | **No**: opt-in | The TCP backend |
| `iperf3` | Measurement only. Not shipped. | No | |
| ~~GoogleTest, Boost, pybind11~~ | | **Not used** | Own harness, `ctypes` |

Report the **actual** measured dependency tree and sizes (E11).

---

## 10. Environment setup (by end of Tue Dec 1)

- **Git:** private repo, `.gitignore` for builds and third-party libs. Branch per feature, merged by its owner after the tests pass. There is no assigned reviewer.
- **macOS (both Macs):** Homebrew `cmake`, `llvm`, `iperf3`. Core needs only the compiler. For gRPC: `brew install grpc protobuf`. USB Ethernet adapter, WiFi off for tests, allow incoming connections.
- **Windows:** Win 11 22H2+, `wsl --install -d Ubuntu`, `%UserProfile%\.wslconfig` with:
  ```
  [wsl2]
  networkingMode=mirrored
  ```
  `wsl --shutdown`, restart. Allow the app through Windows Firewall and Hyper-V firewall. Ethernet profile set to **Private**. In Ubuntu: `build-essential`/`clang`, `cmake`, `iperf3`, gRPC (apt or source).
- **Network:** each laptop to a router **LAN** port, static IPs on one subnet (for example `192.168.50.11/.12/.13`) if no DHCP. `config/peers.example.conf`:
  ```
  0 192.168.50.11:50051
  1 192.168.50.12:50051
  2 192.168.50.13:50051
  ```
- **Gate G0 (pre-check, no router needed):** TCP connectivity (`nc`) and a minimal TCP echo between each pair of laptops, tested over **any shared network**. This is a *development check only*: no numbers from it go into the report. It exists mainly to catch the WSL2 mirrored-networking and firewall problems before the router session. The first `iperf3` baselines are taken in Session A on the router.

---

## 11. Repo layout and submission

```
mini2-<teamname>/
├── INSTALL.md
├── mini2-<teamname>-report.pdf
├── poster/
├── handoff/                              (HANDOFF-core/transport/eval.md, CHANGELOG-contract.md, CONTRIBUTIONS.md; internal, may be left out of the zip)
└── work/
    ├── CMakeLists.txt
    ├── include/shmem.h, include/pgasnet/{pgx.h,loopback.h}
    ├── src/                              runtime, api, seqlock, loopback, trace, report.h, backoff.h, transport.h
    │                                     (backends go here as src/transport_<name>.cpp: the stub drops out by itself;
    │                                      src/transport_grpc*.cpp is built only with -DPGASNET_WITH_GRPC=ON)
    ├── stub/init_stub.cpp                single-PE stand-in for ConfigFromEnv/MakeTransport
    ├── proto/pgasnet.proto               (gRPC backend only)
    ├── tests/                            (one executable; every tests/*.cpp is picked up)
    ├── bench/                            (harness, baselines)
    ├── apps/                             (config_table done; ratelimit, workclaim; every apps/*.cpp is built)
    ├── bindings/python/                  (ctypes, stretch)
    ├── config/peers.example.conf
    ├── scripts/                          (run_tests.sh, run_bench.sh, plot.py)
    └── data/                             (raw CSVs)
```
Zip `mini2-<teamname>.zip`. **No build outputs or third-party libraries.** Upload to Canvas.

---

## 12. Report plan

1. Cover (team name, all members, course, date).
2. Abstract (question, approach, 2-3 headline numbers, conclusion).
3. Introduction and motivation (PGAS vs cache vs RPC, hypotheses stated up front).
4. Background and related work (PGAS, OpenSHMEM, SOS, MPI RMA, gRPC, distributed shared memory).
5. **Interpretation of the assignment** (§1 table, condensed).
6. Design (architecture, API and OpenSHMEM mapping table, memory and consistency model, barrier, failure, RPC, coherence). Each decision gets the options considered, the justification from §2, and a **Basis:** line with its specific references (§12.1).
7. **Rules extracted from the blueprint** and **assumptions that don't carry over** (§5.6, §5.7).
8. Implementation (threads, wire protocol, dependency table, corner cases). **Code economy and refactoring log**: shared components, before/after LoC and size per refactor pass, and the reason for each (§5.9).
9. Evaluation methodology (hardware, floors, metrics, statistics).
10. Results E1-E13 with plots, CIs and discussion, including negative results. **Every result is followed by its cause**: the latency breakdown, the controlled experiment that confirmed it, and the reference that explains the mechanism (OCE table, §8.5).
11. Scaling and veracity.
12. Applications and worth.
13. Adoption and ownership: cost of adoption, change and sunset. Multi-language.
14. Footprint vs bespoke (E11).
15. Limitations and threats to validity (heterogeneous nodes, USB NICs, thermals, WSL2, 3 hosts, no security, no replication, application-level one-sidedness).
16. Conclusion and future work.
17. References.
18. Appendix A: Install and run. B: Contribution list. C: Observation-Cause-Evidence table. D: Rules table (§5.6). E: Claims ledger.

### 12.1 Reference map: specific sources for each decision and experiment (D19)

> **Verification rule:** this list was compiled from memory of the literature and the assignment's own links, and has not been checked source by source. **Whoever cites a source must open it, confirm the exact title, authors, year, venue and the specific section or page used, and record it in `citations.md`.** Section numbers of the OpenSHMEM spec are deliberately left for the reader to fill from the actual PDF. Do not cite anything that wasn't read.

**A. Primary sources named by the assignment**

| Source | Used for |
|---|---|
| `mini2-dist-memory.md` References: Wikipedia, *Partitioned global address space* | Definition and context only. Follow its citations to primary sources. |
| OpenSHMEM man pages (docs.open-mpi.org, OpenSHMEM.3), given in the md | Function behavior as a **blueprint only** (docs, not code). |
| Sandia OpenSHMEM (SOS), github.com/Sandia-OpenSHMEM/SOS | Semantics and rules of a non-OpenMPI implementation (D13, §5.6). Supports Portals 4, OFI and UCX. Concepts and rules, never copied code. |
| OpenSHMEM Specification (openshmem.org), the current version (1.5 at time of writing, verify) | D5 API subset, D7 symmetric heap, D8 consistency rules, §5.6 rules table. Cite the **exact section** for each rule: library setup/query, memory management, RMA, atomic memory operations, ordering (fence/quiet), collectives and barrier, point-to-point synchronization (`wait_until`), and the memory model section. |

**B. Design decisions → specific references**

| Decision / topic | Specific reference | What we take from it |
|---|---|---|
| D1, §3.2 PGAS and OpenSHMEM background | Chapman, B. et al., "Introducing OpenSHMEM: SHMEM for the PGAS community," *PGAS '10* (4th Conf. on Partitioned Global Address Space Programming Model), 2010 | Origin and goals of OpenSHMEM, the one-sided model |
| D1, D3, §1 one-sided vs server-mediated | Mitchell, Geng, Li, "Using one-sided RDMA reads to build a fast, CPU-efficient key-value store" (Pilaf), *USENIX ATC* 2013. Dragojević et al., "FaRM: Fast remote memory," *NSDI* 2014. Nishtala et al., "Scaling Memcache at Facebook," *NSDI* 2013 | What one-sidedness buys over server-mediated access, and what a cache tier costs. Frames E5 and our honest caveat in §3.2 |
| D3, D4 TCP behavior | Nagle, RFC 896. Braden (ed.), RFC 1122 (delayed ACK). RFC 9293 (TCP). Stevens et al., *UNIX Network Programming*, Vol. 1 | Cause analysis of small-message latency (`TCP_NODELAY`, delayed ACKs) in §8.5 |
| D3 gRPC | grpc.io docs: *Performance Best Practices*, *C++ callback API*, *Deadlines*, *Core concepts*. RFC 9113 (HTTP/2). protobuf.dev *Encoding* guide | Transport overhead, streaming ordering, deadlines, serialization cost (E7, E11) |
| D8, §5.3 consistency | Lamport, "How to make a multiprocessor computer that correctly executes multiprocess programs," *IEEE Trans. Computers*, 1979. Lipton and Sandberg, "PRAM: A scalable shared memory," Princeton TR CS-TR-180-88, 1988. Adve and Gharachorloo, "Shared memory consistency models: A tutorial," *IEEE Computer*, 1996 | Vocabulary for what we do and don't guarantee, and the litmus tests |
| D8, D12 coherence | Li and Hudak, "Memory coherence in shared virtual memory systems," *ACM TOCS* 7(4), 1989. Nitzberg and Lo, "Distributed shared memory: A survey of issues and algorithms," *IEEE Computer*, 1991 | Design space of distributed shared memory coherence and why we choose pull-based validation |
| D12 seqlock | Boehm, "Can seqlocks get along with programming language memory models?" *MSPC* 2012. Linux kernel documentation, *Sequence counters and sequential locks* | Correct seqlock reader/writer protocol, pitfalls with the C++ memory model |
| D9 barrier | Hensgen, Finkel, Manber, "Two algorithms for barrier synchronization," *Int. J. Parallel Programming* 17(1), 1988. Mellor-Crummey and Scott, "Algorithms for scalable synchronization on shared-memory multiprocessors," *ACM TOCS* 9(1), 1991 | Dissemination barrier algorithm and rounds |
| D10 failure detection | Chandra and Toueg, "Unreliable failure detectors for reliable distributed systems," *JACM* 43(2), 1996. Hayashibara et al., "The φ accrual failure detector," *SRDS* 2004. Das, Gupta, Motivala, "SWIM," *DSN* 2002 | Timeout design, false-positive trade-off (E8) |
| D11 remote procedures | Birrell and Nelson, "Implementing remote procedure calls," *ACM TOCS* 2(1), 1984. von Eicken et al., "Active messages: A mechanism for integrated communication and computation," *ISCA* 1992 | RPC semantics, and handler-based "run at the data" model. Frames E10 |
| D14 apps | Same sources as above for atomics, plus the OpenSHMEM spec's atomic memory operation and lock sections | Why counters and CAS-based claiming are canonical PGAS uses |
| §8 methodology | Hoefler and Belli, "Scientific benchmarking of parallel computing systems: Twelve ways to tell the masses when reporting performance results," *SC '15*. Jain, *The Art of Computer Systems Performance Analysis*, Wiley, 1991. OSU Micro-Benchmarks (Ohio State University), for put/get benchmark design. Gil Tene, "How NOT to measure latency" (talk), for coordinated omission | Statistical reporting, benchmark design, normalization, tail latency pitfalls |
| §8.2, E2 pipeline depth | Little, "A proof for the queuing formula L = λW," *Operations Research* 9(3), 1961 | Explaining the throughput vs pipeline-depth curve |
| D20 cause analysis | Gregg, *Systems Performance*, 2nd ed., Addison-Wesley, 2020 (USE method, latency analysis, tracing) | Method for decomposing and attributing latency |
| D21 refactoring | Fowler, *Refactoring*, 2nd ed., Addison-Wesley, 2018. Hunt and Thomas, *The Pragmatic Programmer* (DRY principle). C++ Core Guidelines (isocpp.github.io/CppCoreGuidelines) | Refactoring catalog and duplicate elimination rules used in §5.9 |

**C. How the references are used in the report**
- Each decision in §6 of the report ends with a **Basis:** line listing its sources and the exact section or page.
- Each result is tied to a source if a known mechanism explains it (§8.5 step 5).
- `citations.md` columns: *ID, full citation, link, section/page used, claim it supports, who read it, date read*.
- Prefer primary sources (specs and papers) over blogs and marketing pages. The course explicitly steers away from vendor material.

---

## 13. Poster plan (one slide)

Not a summary. It carries the team's **single most significant, shareable finding**. Choose after the data. Candidate headline findings, to fill from real results only:
- The crossover point where a one-sided op stops beating an RPC (E10), or
- PGAS vs central-server visibility latency (E5), or
- What the zero-dependency TCP core costs or gains vs gRPC (E11).

Include one hero chart, a one-sentence takeaway, a "when to use / not use" box, and a small architecture sketch. Draft by Sat Dec 5, final Sun Dec 6.

## 14. Demo plan

- 3 laptops wired to the router running the three apps live (terminal output only, **no UI**).
- **Failure moment:** kill or unplug a PE, show the barrier returning an error and the survivors carrying on.
- **Transport switch:** run the same app on TCP and gRPC, and show the footprint numbers.
- Prepare for: Why not Redis? Is it really one-sided? What about failure? What did you throw away? What would you change?
- Everyone can run every part. Rehearse twice. Keep a recorded fallback.

---

## 15. Risks and mitigations

| ID | Risk | Likelihood | Mitigation |
|---|---|---|---|
| R1 | WSL2 can't reach other laptops | Medium | Mirrored mode and firewall rules. Cutoff Tue eve, then Linux VM or cloud fallback. |
| R2 | Two transports is too much work | Medium-High | TCP is the MVP. The gRPC adapter starts only after MVP ops pass and is cut first among the "should" items. |
| R3 | gRPC build trouble on a laptop | Medium | It is optional. The core never depends on it. |
| R4 | 7-day timeline | **High** | MVP first (§16). Feature freeze Fri night. |
| R5 | One member blocked by another | Medium | Interface freeze and loopback fake transport. |
| R6 | Unequal contribution | Medium | Ownership table, per-person commits, handoff sign-offs, `CONTRIBUTIONS.md`. |
| R7 | Noisy benchmarks | Medium | WiFi off, power on, warm-up, repeats, CIs. |
| R11 | **Only two router sessions: a cross-host or network problem in Session A eats the time, and Session B becomes debugging instead of measuring** | Medium-High | Pairwise pre-checks (G0) before Session A. Everything tested on localhost first. One-command scripts dry-run on localhost. Friday is a fix buffer. If Session A uncovers big problems, add a short extra session on Fri evening rather than compress Session B. |
| R8 | SOS won't build | High | It is optional by design (D13). Timebox 2 h. |
| R9 | Reliance on AI-written code | Medium | Team rules §17. Everyone explains their own code. |
| R10 | Claims without data | Medium | Hypotheses first, CSV-to-plot pipeline, claims ledger checked against the data by all three at G5. |

---

## 16. Scope control

**MVP (must ship):** init/finalize, symmetric heap and malloc, blocking put/get, `_nbi` + quiet, fence, fetch_add and CAS, `barrier_all`, TCP transport, handshake, deadlines and error mode, core tests and litmus tests, `pgx_call`, **heartbeat failure detector and E8** (the md stresses failure design), **rules table**, **three apps (one each)**, E1-E5 and E10 on 3 hosts, report, poster, demo, and the handoffs H1-H3.
**Should:** gRPC backend and E7/E11 (H4), E6, `PGASNET_TRACE` in the transport, failure-injection demo.
**Stretch (cut first):** E12 (the seqlock/validated cache itself is already implemented), SOS baseline E13, Python binding, epoll/kqueue ablation, locks and collectives, stencil, gossip discovery.

---

## 17. Team rules

- **Originality:** all code is ours and we understand it. No OpenMPI, no other team's code, no copying SOS. Concepts only. Cite anything adapted from docs.
- **Honesty:** results only from real runs with raw data saved. No hand edits.
- **References:** nothing is cited without being read. Every decision has a Basis line (D19).
- **Cause with observation:** no result is written up without an OCE entry (D20). "We don't know why yet" is an acceptable entry, marked *unresolved*, and is better than a guess.
- **Code economy:** a PR that adds code must justify it. PRs that delete or merge duplicates are encouraged. Warnings are errors (`PGASNET_WERROR=ON` is the default) (D21).
- **Contribution log:** `CONTRIBUTIONS.md`, updated at every milestone with concrete items per person.
- **Sync:** a daily 10-minute check-in, plus **two router sessions** with all three laptops together: **Session A (Thu Dec 3 evening, 2-3 h): bring-up and cross-host correctness**, and **Session B (Sat Dec 5, 4-6 h): benchmarks, failure test and demo rehearsal**. Between sessions everyone develops and tests on **localhost** (several PEs as processes on one machine), so nobody waits for the hardware. **Measurements for the report are taken only on the router network**, and loopback runs are always labeled as co-located. Because there are only two sessions, scripts (`run_tests.sh`, `run_bench.sh`) must run end to end with one command and be dry-run on localhost beforehand.
- **Definition of done:** tests pass on a Mac (and on WSL2 once relevant), documented in the header, report paragraph drafted, and the relevant `HANDOFF-*.md` updated. A part counts as finished only when the receiver has signed off the handoff (§6.5).
- **Time log:** each person logs hours per package ID in `CONTRIBUTIONS.md` so the equality check (§6.4) uses real numbers.

---

## 18. Schedule (Mon Nov 30 → Mon Dec 7)

Work is ordered so **each person finishes a part, hands it off, and the next person can test it without the router**. Only Sessions A and B need the three laptops together. Package IDs refer to §6.2. Times are targets; the hand-off gates matter more than the hours.

| Day | Neeraja (Core) | Mac teammate (Transport) | Windows teammate (Eval/gRPC/Env) | Gate |
|---|---|---|---|---|
| **Mon Nov 30 (tonight)** | Read the plan. Confirm roles. Start **N1** (contract headers). | Toolchain. Hello-world TCP echo on localhost. | Start WSL2 mirrored networking. Toolchain. | Roles confirmed |
| **Tue Dec 1** | Finish **N1**, then **N2, N3, N4**. | **M1, M2** start. Own tiny fake handler for tests. | **W1** (WSL2, firewall, G0 pairwise pre-check). **W3** harness skeleton and echo baselines. gRPC proto sketch. | **Contract freeze, noon** (§6.6). **G0:** every pair opens a TCP connection (any shared network, dev check only). |
| **Wed Dec 2** | **N5, N6, N7, N8, N9.** Core finished and tested on loopback. | **M2** continues, **M3** starts. | **W4** central-server baseline. **W10** rules table. **W5** tests (against the loopback fabric once available). | **H1: core handoff (target Wed midday).** Mac teammate and Windows teammate run the core tests on a Mac and on WSL2. Refactor pass 1 (shared wire format and `OpHandler`). Record LoC baseline. |
| **Thu Dec 3** | Help integrate TCP: run core tests over TCP localhost. **N11** config-table app. Start **N12**. | Finish **M3, M4**. **M6** transport tests. | **W7** scripts. **W2** gRPC backend in progress. | **H2: transport handoff (target Thu afternoon).** **H3: eval-kit handoff.** **ROUTER SESSION A (evening, 2-3 h, all three):** cabling, IPs, firewall, `ping`/`nc`/`iperf3` for every pair, then 2-PE and 3-PE put/get, atomics, barrier and RPC across the three laptops. **G2:** 3-PE barrier, atomics, RPC pass on the router. |
| **Fri Dec 4** | Fix issues from Session A. Edge-case hardening. Finish **N12**. | **M5** failure detector and deadlines. **M8** rate-limiter app. Fix issues. | **W2** gRPC passes MVP ops (**H4**). **W6** work-claim app. | **G3: feature freeze (night).** Refactor pass 2 (whole repo). Record LoC and sizes. |
| **Sat Dec 5** | **ROUTER SESSION B (4-6 h):** run E1-E4, E10. Draft poster (**N14**). | Run E8 (failure), E7 (TCP side), E9 for the rate limiter. Failure demo (**M10**). | Run E5, E6, E9 (work-claim), E11, E7 (gRPC side). Save CSVs. | **G4:** all data collected |
| **Sun Dec 6** | Report sections, OCE entries, poster final, package the zip. | Report sections (**M9**). Check `INSTALL.md` on a clean machine. | Plots, results, claims ledger, merge OCE entries (**W8**). Contribution appendix. | **G5:** read through by all. Refactor pass 3 (final cleanup, `nm`/warnings check, LoC and sizes). Every Basis line and OCE entry checked against a source. |
| **Mon Dec 7** | **Upload to Canvas before class.** Demo (**N13**). | Demo support. | Demo support. | Submitted |

**Progress note (Dec 8, 2026):** the core, TCP transport, evaluation kit, three-laptop correctness session, cross-host/co-located result sets, E9, central-server E5, pairwise network baseline, rules table, claims ledger, and OCE records are complete. Remaining work is actual-hours/signature confirmation, final handoff cleanup, packaging, and the report/poster.

**If a gate slips:** cut **[S]** and stretch items first (§6.2, §16). Do not move Session B. If core handoff H1 slips, the Mac teammate and the Windows teammate keep working against the frozen headers and their own fakes. That is the reason the contract freeze exists.

**Equality check** at G-contract, H1, G2 and G3: compare the time logs with §6.4 and move work if anyone is more than about 2 h off.

---

## 19. Open items

1. **Contract v2:** both teammates read the 2026-12-01 entries in `handoff/CHANGELOG-contract.md` and the three headers, then say yes. That is the freeze (§6.6).
2. **Accept H1:** both teammates run the acceptance checklist in `handoff/HANDOFF-core.md` section 8. The Windows teammate's run includes the build with g++ 13+ and ThreadSanitizer on WSL2.
3. **Agree the split:** go through the work packages and hours in §6.2 and §6.4 with both teammates until all three call it fair. Confirm roles (§6.3), then freeze ownership.
4. **Team name** (replace `<teamname>` in the layout), **who keeps the router and where the team meets**, and **book the two router sessions** (A: Thu Dec 3 evening, B: Sat Dec 5).
5. **`INSTALL.md`** does not exist yet. Draft it from `HANDOFF.md` section 7 and the README build section. Owner: Neeraja (packaging). Vandan verifies it on a clean machine.
6. **OpenSHMEM names:** the names for put/get/p/g, `wait_until`, malloc/free, barrier, fence/quiet, `pe_accessible`, `addr_accessible` and the legacy atomics were checked against the OpenMPI man pages the assignment links. The OpenSHMEM 1.5 atomic names (`shmem_long_atomic_*`) still need checking against the specification itself.
7. **Handoff docs and `main`:** decide whether `handoff/` and `PLAN.md` stay on `main` after the merge or are deleted in the merge (as mini1 did with `HANDOFF.md`). A `.gitignore` entry cannot keep tracked files off `main`.
8. **No clarification from the instructor is assumed.** The interpretation in §1 is the team's own and is final. The report states it openly as an *assumption* with its justification (the "Interpretation stance" in §1), so any grader can see how we read the assignment and why.

---

## 20. Final submission checklist

- [ ] Folder name includes the team name. Contains `INSTALL.md`, report PDF, poster, and `work/`.
- [ ] No libs, jars or build outputs. Only test data.
- [ ] Report: cover with all members, citations, dependency table, claims ledger, and **contribution appendix**.
- [x] Fresh-clone build verified from `INSTALL.md` alone for the TCP/default build; optional gRPC build was not run.
- [ ] `run_tests.sh` passes. Raw CSVs for every plotted number are included.
- [ ] Every claim is traceable to a citation or measurement, and every design decision has a **Basis** line with specific references (D19).
- [ ] Every observation has an **OCE** entry with cause, evidence, verdict and reference. Unresolved ones are marked as such (D20).
- [ ] Refactoring log with before/after LoC and size. No dead code, no warnings, `nm` check done (D21).
- [ ] Every cited source was actually read, with the section or page recorded in `citations.md`.
- [ ] Poster: one slide, one key finding.
- [ ] Demo rehearsed on the real 3-laptop setup. Fallback recording ready.
- [ ] Uploaded to Canvas (not emailed) **before presentations start**.
