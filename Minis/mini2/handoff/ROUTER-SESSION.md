# Router session: three laptops over the switch

A checklist to follow with a laptop open. The reference for setup, build and the launcher is [INSTALL.md](../INSTALL.md); this file says **what to do in which order** and what counts as a pass. The network is a **D-Link DGS-1005G**: an unmanaged 5-port Gigabit switch with no DHCP, no gateway and no internet.

| Rank | Person | Laptop | Static IP |
|---|---|---|---|
| 0 | Neeraja | MacBook Air | 192.168.50.11 |
| 1 | Vandan | MacBook Air | 192.168.50.12 |
| 2 | Dhruv | Windows, in WSL2 | 192.168.50.13 (the Windows address; mirrored networking shares it) |

All commands below are run from `Minis/mini2`, on each laptop, with that laptop's own rank in place of `R`.

## Before you unplug the internet

- [ ] `git fetch origin && git checkout mini2-handoff && git pull --ff-only origin mini2-handoff`
- [ ] `git log -1 --oneline` is **the same line on all three** (the wire protocol is versioned; a different commit is refused with "protocol mismatch").
- [ ] Built (INSTALL.md section 3): Macs with Homebrew LLVM, Dhruv with `g++-13`. `./work/build/pgasnet_tests` prints `60 tests, 0 failed checks`.
- [ ] Dhruv: WSL2 mirrored networking on, inbound port 5100 allowed in Windows Firewall **and** the Hyper-V firewall, Ethernet profile set to Private (steps in [TASKS-eval.md](TASKS-eval.md)).
- [ ] Every laptop on power. WiFi **off** only after the three steps above.

## Step 1: connect (about 10 min)

- [ ] Adapter and cable into any of the five switch ports. Gigabit: `ifconfig enX | grep media` on a Mac shows `1000baseT` (find `enX` with `networksetup -listallhardwareports`).
- [ ] Static IPs as in the table, mask 255.255.255.0, **no gateway** (INSTALL.md section 3b has the exact clicks and commands).
- [ ] The Macs ping each other: `ping 192.168.50.12` from rank 0.
- [ ] Create `work/config/peers.txt` (identical on all three; `cp work/config/peers.example.txt work/config/peers.txt`):
  ```
  0 192.168.50.11:5100
  1 192.168.50.12:5100
  2 192.168.50.13:5100
  ```
- [ ] `./work/scripts/check_peers.sh work/config/peers.txt` runs (it only says "not listening yet" before the PEs start; Windows will not answer `ping`, which is normal).
- [ ] macOS asks "allow incoming connections": click **Allow**.

## Step 2: first run, the demo app (about 10 min)

Start the same command on all three within about 30 s of each other (any order):

```bash
./work/scripts/run_pe.sh --rank R --peers work/config/peers.txt -- config_table --real --mode cached
```

**Pass:** the two service lines (`pe=1`, `pe=2`) show `torn=0 backwards=0 errors=0 final_generation_ok=1`, and all three exit 0. Repeat with `--mode seqlock`, then `--mode rpc`.

| What you see | Cause |
|---|---|
| `peer unreachable`, or an error after about 30 s at start-up | wrong IP, firewall, or a rank not started |
| `protocol mismatch` | different commits, or different heap size or timeout |
| `listen failed ... Address already in use` | an old process still holds port 5100: `pkill config_table` and retry |
| Windows PE never joins | firewall (Windows **and** Hyper-V), or `peers.txt` has a WSL2 address instead of the Windows one. Check from a Mac: `nc -vz 192.168.50.13 5100` while the PE runs. |

**If Windows cannot join in 10 minutes, continue with ranks 0 and 1 only** (two lines in `peers.txt`) and add it later. The demo still works.

## Step 3: correctness and demo checks (about 15 min)

Same launcher, different program, on all three:

| Check | Command (after `--`) | Pass |
|---|---|---|
| Work claiming | `workclaim --real --jobs 600` | rank 0 prints `total_ok=1`, no errors |
| Truncated RPC reply | `netcheck truncate` | `truncate: ok` on every PE |
| Big transfers | add `--heap 134217728` to the launcher, then `netcheck bulk` | `bulk: ok`; note the time it prints |
| **Failure demo** | `netcheck death` | the last rank (Dhruv) exits on purpose after 300 ms; ranks 0 and 1 keep working with each other (`failed: 0`), get `UNREACHABLE` for the dead one, and print `death: ok` |

The failure demo is the "no single point of failure" evidence for the poster and the live demo. Run it once more for the audience if there is time.

## Step 4: benchmarks over the cable (about 20 min, only after step 3 passes)

`scripts/run_bench.sh` measures one machine only. For cross-host numbers run `bench_pgas` through the launcher, one experiment at a time, on all three laptops:

```bash
./work/scripts/run_pe.sh --rank R --peers work/config/peers.txt --heap 67108864 --timeout-ms 0 -- \
  bench_pgas --real --scope cross-host --hosts macA+macB+win --exp e1 --trials 30 --out work/data/cross-e1.csv
```

Run `--exp` for **e1, e3, e4, e5, e10** (then e2 if time allows) and change the `--out` name each time (`cross-e3.csv`, ...). Only rank 0 writes the file. E1, E2, E5 and E10 measure rank 0 against rank 1 (the two Macs); E3 and E4 involve all three. Keep WiFi off and everything on power, and do not run anything else heavy during a measurement.

Then, if time allows: `iperf3 -s` on one laptop and `iperf3 -c 192.168.50.1X` from another, for each pair (the bandwidth ceiling; WSL2 needs `iperf3` installed).

## What to record for the report (write it down during the session)

- [ ] Switch: D-Link DGS-1005G (unmanaged, 5 x Gigabit). Cable type and length.
- [ ] Each laptop: model, CPU, OS and compiler, adapter model, negotiated link speed.
- [ ] Which pair measured what (rank 0 and rank 1 are the Macs).
- [ ] The exact commit (`git log -1 --oneline`), and the date and time.
- [ ] Anything that failed, and what you did. Failures are results too.
- [ ] Photos of the setup (for the poster).

Raw CSVs go in `work/data/` (git tracks them on purpose). Label every number **cross-host** (this session) or **co-located** (one machine); never mix them. For every number the report also says why it is what it is (PLAN.md section 8.5).

## After the session

- [ ] Commit the CSVs and your notes: `git add work/data handoff/ROUTER-SESSION-NOTES.md && git commit && git push`.
- [ ] Set each adapter back to *Using DHCP* and turn WiFi on again.
- [ ] Update the status in [HANDOFF.md](../HANDOFF.md) section 9.

## If time is short

1. Steps 1 and 2 (a working three-laptop run) are the minimum for the demo.
2. Then the failure demo from step 3.
3. Then E1 and E5 from step 4: put/get latency and write-to-visible time are the headline numbers.
4. Everything else can wait; the report and poster still need writing.
