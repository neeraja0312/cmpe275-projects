# Router session — recorded results

**Date:** 2026-12-07 to 2026-12-08 (final evidence)
**Branch / commit (latest recorded evidence):** `mini2-handoff` @ `b15b3d1`
**Switch:** D-Link DGS-1005G (unmanaged Gigabit)  
**PEs:** 3 — rank 0 Neeraja (192.168.50.11), rank 1 Vandan (192.168.50.12), rank 2 Dhruv (192.168.50.13)  
**Launcher flags (demos):** `--timeout-ms 0`, `config_table --reads 10000` (aligned run)  
**Benchmark CSVs:** `work/data/cross-e{1,2,3,4,5,10}.csv` (committed on `mini2-handoff`; E3/E4/E5 used `--max-ops 200`)

---

## Summary verdict

| Category | Status |
|----------|--------|
| `config_table` cached / seqlock / rpc (10k reads) | **PASS** on ranks 1 & 2 |
| `workclaim` 600 jobs | **PASS** (200+218+182=600, rank 0 `total_ok=1`) |
| `netcheck truncate` | **PASS** all ranks |
| `netcheck bulk` (8 MiB) | **PASS** all ranks |
| `netcheck death` | **PASS** ranks 0 & 1; rank 2 log truncated (rank 2 expected to exit) |
| Cross-host `bench_pgas` | **PASS** (CSVs committed); early rank-0-only e1 attempts **failed** (superseded) |
| Cross-host `ratelimit --real` E9 | **PASS** (700+241+59=1000 accepted, 0 errors, rank 0 `total_ok=1`) |
| Cross-host `iperf3` pairwise baseline | **PASS** (all pairs, both directions, approximately 94 Mbit/sec) |
| Final cross-host `config_table --mode cached` | **PASS** (readers: torn=0, backwards=0, errors=0, final_generation_ok=1) |

---

## Rank 0 — Neeraja (MacBook Air)

**Working directory:** `.../cmpe275-projects/Minis/mini2`  
**Network:** USB 10/100/1000 LAN → en5, 192.168.50.11, 1000baseT full-duplex when connected

### config_table (`--reads 10000`, `--timeout-ms 0`)

| Mode | Output |
|------|--------|
| cached | `pe=0 operator published 200 generations of 4096 bytes` |
| seqlock | `pe=0 operator published 200 generations of 4096 bytes` |
| rpc | `pe=0 operator published 200 generations of 4096 bytes` |

*Rank 0 only prints the operator line in 3-PE mode (expected).*

### workclaim

```
pe=0 jobs=600 won=200 errors=0 unclaimed_here=0 not_exactly_once_here=0 total_ok=1 ms=568.6
```

### netcheck

```
pe=0 truncate: ok

pe=0 bulk of 8388608 bytes per peer took 12512 ms
pe=0 bulk: ok

pe=0 operations on survivor 1: 4525, failed: 0
pe=0 death: ok
```

*Commands in log appeared as `netchecktruncate` / `netcheckdeath` (no space); results OK. Prefer `netcheck truncate` / `netcheck death` in future.*

### bench_pgas e1 (failed — do not use; superseded by CSV)

```
pgasnet: timed out waiting for 1 more peer(s) to connect
pgasnet: shmem_init failed: peer unreachable
zsh: abort

pgasnet: shmem_getmem failed: peer unreachable
zsh: abort
```

*Later coordinated run produced valid `work/data/cross-e1.csv`; the earlier rank-0-only attempt is superseded.*

### Misc

- One early command used literal `--rank R` (parses as 0 on some shells); use `--rank 0` only.

---

## Rank 1 — Vandan (MacBook Air)

### config_table

**Note:** First cached run used `--reads 100000` without `--timeout-ms 0` (separate from 10k suite).

| Mode | reads | Key result |
|------|-------|------------|
| cached | 100000 | `torn=0 backwards=0 errors=0 final_generation_ok=1` ns_per_read=508997 |
| cached | 10000 | `torn=0 backwards=0 errors=0 final_generation_ok=1` ns_per_read=476898 |
| seqlock | 10000 | *(one run in log had no printed line — use run below)* |
| seqlock | 10000 | `torn=0 backwards=0 errors=0 final_generation_ok=1` ns_per_read=1692171 |
| rpc | 10000 | `torn=0 backwards=0 errors=0 final_generation_ok=1` ns_per_read=842059 |

Full line (cached 10k):

```
pe=1 mode=cached bytes=4096 reads=10001 cache_hits=10000 generations_seen=1 torn=0 backwards=0 errors=0 final_generation_ok=1 ns_per_read=476898
```

Full line (seqlock 10k):

```
pe=1 mode=seqlock bytes=4096 reads=10001 cache_hits=0 generations_seen=1 torn=0 backwards=0 errors=0 final_generation_ok=1 ns_per_read=1692171
```

Full line (rpc 10k):

```
pe=1 mode=rpc bytes=4096 reads=10001 cache_hits=0 generations_seen=58 torn=0 backwards=0 errors=0 final_generation_ok=1 ns_per_read=842059
```

### workclaim

```
pe=1 jobs=600 won=218 errors=0 unclaimed_here=0 not_exactly_once_here=0 ms=578.7
```

### netcheck

```
pe=1 truncate: ok

pe=1 bulk of 8388608 bytes per peer took 12085 ms
pe=1 bulk: ok

pe=1 operations on survivor 0: 4520, failed: 0
pe=1 death: ok
```

---

## Rank 2 — Dhruv (Windows / WSL2)

**Path:** `.../cmpe275-projects/Minis/mini2`  
**Launcher alias in log:** `pg` → should expand to `run_pe.sh --rank 2 ...` (document in report).

### config_table (`--reads 10000`)

```
pe=2 mode=cached bytes=4096 reads=10001 cache_hits=10000 generations_seen=1 torn=0 backwards=0 errors=0 final_generation_ok=1 ns_per_read=712141

pe=2 mode=seqlock bytes=4096 reads=10001 cache_hits=0 generations_seen=1 torn=0 backwards=0 errors=0 final_generation_ok=1 ns_per_read=2334383

pe=2 mode=rpc bytes=4096 reads=10001 cache_hits=0 generations_seen=32 torn=0 backwards=0 errors=0 final_generation_ok=1 ns_per_read=964428
```

### workclaim

```
pe=2 jobs=600 won=182 errors=0 unclaimed_here=0 not_exactly_once_here=0 ms=695.4
```

### netcheck

```
pe=2 truncate: ok

pe=2 bulk of 8388608 bytes per peer took 11991 ms
pe=2 bulk: ok

pe=2 netcheck death — (no trailing output captured in saved log; rank 2 exits by design)
```

---

## Cross-host benchmarks (CSV — authoritative for plots)

Files on the current `mini2-handoff` branch:

| File | Experiment |
|------|------------|
| `work/data/cross-e1.csv` | Put/get latency |
| `work/data/cross-e2.csv` | NBI put throughput |
| `work/data/cross-e3.csv` | Atomics (3 PE, `--max-ops 200`) |
| `work/data/cross-e4.csv` | Barriers |
| `work/data/cross-e5.csv` | Visibility |
| `work/data/cross-e10.csv` | Atomics vs RPC |

Scope: `cross-host`, hosts label `macA+macB+win`, `npes=3` in CSV headers.

Pairwise `iperf3` measurements are recorded in
`work/data/iperf3-cross-host-2026-12-07.txt`. All six directed measurements
completed successfully at approximately 94 Mbit/sec.

The final cached-mode three-host run is recorded in
`work/data/final-cross-config-table-cached-2026-12-08.txt`. Rank 1 measured
463304 ns/read and rank 2 measured 732674 ns/read; both readers completed
10001 reads with 10000 cache hits and no consistency or transport errors.

## Cross-host E9 rate limiter

The three ranks ran `ratelimit --real --limit 1000 --requests 700` concurrently. The
per-rank outputs and commands are preserved in
`work/data/e9-ratelimit-cross-host-2026-12-07.txt`. The accepted counts were 700,
241, and 59, for exactly 1000 accepted requests, with zero transport errors and
rank 0 reporting `total_ok=1`. This is the authoritative cross-host E9 result.

---

## Observations for report (OCE seeds)

1. **Consistency modes:** seqlock ns/read > cached > rpc on rank 1; rank 2 slower than rank 1 (WSL/path).
2. **generations_seen=1** on readers while **final_generation_ok=1** — read loop mostly saw one stable generation; discuss vs operator’s 200 updates.
3. **Bulk ~12 s** for 8 MiB per peer across three hosts (similar on all ranks).
4. **Bench stability:** required `--timeout-ms 0` on demos; E3+ needed `--max-ops 200` for 3 PEs; rank-0-only bench starts failed init.
5. **SPOF:** `death: ok` on survivors; rank 2 intentional exit.

---

## Re-run checklist

| Item | Re-run? |
|------|---------|
| config_table (10k, 3 modes) | **No** — final cached-mode run also passes; evidence saved |
| workclaim / truncate / bulk | **No** |
| netcheck death (full rank 2 log) | **Optional** — only if you want rank 2’s line on paper; survivors already `death: ok` |
| bench_pgas cross-host CSVs | **No** — use the committed cross-host CSVs |
| Failed rank-0-only e1 attempts | **No** — ignore |
| Vandan cached `--reads 100000` | **No** — extra run; don’t mix into 10k tables |
| Co-located `work/scripts/run_bench.sh` | **No** — committed results are already available |
| Photos / machine notes | **Yes if missing** — poster/setup section |
