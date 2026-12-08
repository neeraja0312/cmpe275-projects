# Mini 2 session context (handoff for a new chat)

Use this file to onboard a fresh AI session or teammate without re-explaining the project. **Last updated from Neeraja’s router-session networking debug (Dec 2025).**

---

## 1. Course and goal

- **Course:** SJSU CMPE 275 (Prof. John Gash, Fall 2026)
- **Assignment:** Mini 2 — multi-process **PGAS / OpenSHMEM-style** distributed shared memory over real machines (`mini2-dist-memory.md`)
- **Deliverable:** `libpgasnet` in C++17 (CMake, clang++/g++-13), **no OpenMPI**, peer-to-peer TCP transport, benchmarks + report + demo on a **physical switch**

---

## 2. Team and ranks (fixed)

| Rank | Person | Laptop | Static IP | TCP port |
|------|--------|--------|-----------|----------|
| 0 | **Neeraja** | MacBook Air | `192.168.50.11` | 5100 |
| 1 | **Vandan** | MacBook Air | `192.168.50.12` | 5100 |
| 2 | **Dhruv** | Windows + WSL2 | `192.168.50.13` (Windows NIC; mirrored WSL2) | 5100 |

- Ranks are **not** auto-assigned: they must match **`work/config/peers.txt`** and **`--rank`** on every launch.
- **Only rank 0** writes cross-host benchmark CSVs by convention.

---

## 3. Repository

```text
git@github.com:neeraja0312/cmpe275-projects.git
Branch: mini2-handoff
Path:   Minis/mini2/
```

**Neeraja’s local clone (example):**

```text
/Users/neeraja/Documents/files/class materials/275/mini1/cmpe275-projects/Minis/mini2
```

**Verify same commit on all laptops before wire testing:**

```bash
cd .../cmpe275-projects/Minis/mini2
git fetch origin && git checkout mini2-handoff && git pull --ff-only origin mini2-handoff
git log -1 --oneline   # e.g. d4a1c0e — must match on all three
```

**Docs map**

| File | Purpose |
|------|---------|
| `README.md` | Professor-facing overview |
| `INSTALL.md` | Build, switch, static IPs, `run_pe.sh` |
| `handoff/ROUTER-SESSION.md` | Ordered in-person checklist |
| `handoff/HANDOFF.md` | Team division (Neeraja core, Vandan transport, Dhruv eval) |
| `handoff/SESSION-CONTEXT.md` | This file |

---

## 4. Build (from `Minis/mini2`)

**macOS:**

```bash
brew install cmake llvm
cmake -S work -B work/build -DCMAKE_CXX_COMPILER="$(brew --prefix llvm)/bin/clang++"
cmake --build work/build -j
./work/build/pgasnet_tests    # expect: 60 tests, 0 failed checks
```

**WSL2 / Linux:**

```bash
cmake -S work -B work/build -DCMAKE_CXX_COMPILER=g++-13
cmake --build work/build -j
./work/build/pgasnet_tests
```

Do **git pull + build while WiFi is on**; switch lab has **no DHCP / no internet**.

---

## 5. Network hardware

- **Switch:** D-Link **DGS-1005G** (unmanaged 5-port Gigabit, **no DHCP**, no gateway)
- Each laptop: **USB-C → Ethernet** adapter + cable to any switch port
- **Mask:** `255.255.255.0`, **router/DNS empty**

---

## 6. `peers.txt` (not in git)

Template: `work/config/peers.example.txt`

On **each** laptop:

```bash
cd .../Minis/mini2
cp work/config/peers.example.txt work/config/peers.txt
```

Contents (identical everywhere):

```text
0 192.168.50.11:5100
1 192.168.50.12:5100
2 192.168.50.13:5100
```

Check (before PEs start, “not listening yet” is OK):

```bash
./work/scripts/check_peers.sh work/config/peers.txt
```

---

## 7. macOS networking (critical — Neeraja)

### Use the USB Ethernet service, not Thunderbolt Bridge

- **Correct:** **USB 10/100/1000 LAN** (Realtek dongle, MAC like `00:e0:3c:…`)
- **Wrong:** **Thunderbolt Bridge** (will stay “Not connected” for the switch cable)
- **Ignore for lab:** `en2` / `en3` with MAC `76:a6:c3:…` — placeholders, stay `inactive`

### Neeraja’s working interface (as of last debug)

| Item | Value |
|------|--------|
| Service name | `USB 10/100/1000 LAN` |
| Interface | **en5** (can change after reboot — always re-verify) |
| MAC | `00:e0:3c:0a:32:1c` |
| IP | `192.168.50.11` |
| Good link | `status: active`, `media: autoselect (1000baseT <full-duplex>)` |

**Find dongle after replug:**

```bash
networksetup -getinfo "USB 10/100/1000 LAN"   # note Ethernet Address (MAC)
ifconfig | awk '/^[a-z]/{iface=$1} /00:e0:3c/{print iface; print}'
ifconfig en5 | grep -E 'inet |status|media'
```

**Set IP (once per session; avoid repeating if link is already up):**

```bash
sudo networksetup -setmanual "USB 10/100/1000 LAN" 192.168.50.11 255.255.255.0
```

**Do not** put `192.168.50.11` on Thunderbolt Bridge. Remove stale manual IPs from `en3` if you used `ifconfig` there earlier.

### Readiness checks (Neeraja)

```bash
ifconfig en5 | grep -E 'inet |status|media'
ping -c 3 192.168.50.12          # needs Vandan active on .12
arp -a | grep 192.168.50
```

**ARP interpretation (observed):**

- `192.168.50.13 at aa:bb:cc:…` → Dhruv L2 OK; **ping may still fail** (Windows ICMP)
- `192.168.50.12 (incomplete)` → **Vandan not on .12 or no link** — fix his Mac before demo

**Dhruv reachability:** `nc -zv 192.168.50.13 5100` while his PE runs (firewall must allow 5100).

### macOS gotchas we hit

- `networksetup -listallnetworkservices` may **not** list a service even when `getinfo "USB-Ethernet"` worked — prefer **USB 10/100/1000 LAN** once it appears in Settings.
- Ghost services **Switch-LAN** / **USB-Ethernet**: remove with `sudo networksetup -removenetworkservice "…"` if needed.
- Re-running `setmanual` can **bounce** the interface and drop link briefly.
- **Accessory allow** + Realtek adapters: often plug-and-play; if no service appears, **Privacy & Security → Accessories**, `sudo networksetup -detectnewhardware`, reboot with dongle in.

---

## 8. Launcher (every app)

From `Minis/mini2`:

```bash
./work/scripts/run_pe.sh --rank R --peers work/config/peers.txt -- PROGRAM [ARGS...]
```

**Neeraja:** `R=0`. Start all three PEs within **~30 s** (order does not matter).

---

## 9. Full router session order

### A. Before WiFi off (all laptops)

1. Same commit on `mini2-handoff`
2. Build + `./work/build/pgasnet_tests` → 60 passed
3. Dhruv: WSL2 mirrored networking, Windows + Hyper-V firewall **TCP 5100 inbound**, Ethernet **Private** (`handoff/TASKS-eval.md`)
4. Power on, then **WiFi off**

### B. Step 1 — Cabled network (~10 min)

- Static IPs per table in §2
- `peers.txt` on all three
- `./work/scripts/check_peers.sh work/config/peers.txt`
- macOS: **Allow** incoming connections

### C. Step 2 — Demo (~10 min)

```bash
./work/scripts/run_pe.sh --rank R --peers work/config/peers.txt -- config_table --real --mode cached
```

Repeat `--mode seqlock` and `--mode rpc`.

**Pass:** `pe=1` and `pe=2` show `torn=0 backwards=0 errors=0 final_generation_ok=1`; all exit 0.

If Windows blocked >10 min: temporary 2-line `peers.txt` (ranks 0+1 only).

### D. Step 3 — Correctness (~15 min)

| Check | After `--` |
|-------|------------|
| Work claim | `workclaim --real --jobs 600` |
| RPC truncate | `netcheck truncate` |
| Bulk | `--heap 134217728` on launcher, then `netcheck bulk` |
| SPOF demo | `netcheck death` (rank 2 dies; 0+1 `death: ok`) |

### E. Step 4 — Cross-host benchmarks (~20 min)

```bash
./work/scripts/run_pe.sh --rank R --peers work/config/peers.txt --heap 67108864 --timeout-ms 0 -- \
  bench_pgas --real --scope cross-host --hosts macA+macB+win --exp e1 --trials 30 --out work/data/cross-e1.csv
```

Run **e1, e3, e4, e5, e10** (e2 if time). Only rank 0 needs distinct `--out` files.

### F. After session

- Ethernet back to DHCP; WiFi on
- Commit `work/data/*.csv` (+ notes)
- Label all numbers **cross-host** vs **co-located** in the report

**Minimum if short on time:** Step B+C demo, `netcheck death`, benchmarks **e1** + **e5**.

---

## 10. Implementation snapshot (what exists)

- **Core / API:** `work/src/runtime.*`, `work/src/api.cpp`, `work/include/shmem.h`, `pgx.h`
- **TCP transport:** `work/src/transport_tcp.cpp` (wire v2, port 5100, mesh)
- **Tests:** `work/build/pgasnet_tests` (60 tests)
- **Apps:** `config_table`, `workclaim`, `netcheck`; **bench:** `bench_pgas`
- **Scripts:** `work/scripts/run_pe.sh`, `run_local.sh`, `check_peers.sh`, `run_bench.sh`

Neeraja’s coding scope is **done**; integration with Vandan’s transport and Dhruv’s eval kit is on branch `mini2-handoff`.

---

## 11. Current lab status (fill in when resuming)

| Check | Status |
|-------|--------|
| Neeraja en5 active + .11 | ✅ was working (re-verify after replug) |
| Ping / ARP to .12 (Vandan) | ❌ ARP `incomplete` — **Vandan must fix .12 + USB LAN** |
| ARP to .13 (Dhruv) | ✅ MAC seen; use `nc` :5100 for app test |
| Three-way `config_table` | ⏳ blocked on Vandan .12 |

**Vandan checklist:** same as Neeraja but `.12`, find his `enX` with **active** + **1000baseT**, `ping 192.168.50.11`.

---

## 12. Troubleshooting quick reference

| Symptom | Likely cause |
|---------|----------------|
| No Ethernet in Settings | Use **USB 10/100/1000 LAN**; `detectnewhardware`; not Thunderbolt |
| `.11` on wrong `enX` | Match dongle MAC from `getinfo` via `ifconfig \| awk …` |
| `peer unreachable` | Wrong IP, firewall, peer not started, or ARP incomplete |
| `protocol mismatch` | Different git commits or heap/timeout env mismatch |
| Ping .13 fails, ARP OK | Normal; test `nc -zv 192.168.50.13 5100` |
| `Address already in use` | `pkill config_table` or stale process on 5100 |

---

## 13. One-liners for Neeraja (copy-paste)

```bash
cd "/Users/neeraja/Documents/files/class materials/275/mini1/cmpe275-projects/Minis/mini2"
ifconfig en5 | grep -E 'inet |status|media'
./work/scripts/run_pe.sh --rank 0 --peers work/config/peers.txt -- config_table --real --mode cached
```

---

*When this file diverges from the repo, trust `git log` on `mini2-handoff` and `handoff/ROUTER-SESSION.md` for authoritative commands.*