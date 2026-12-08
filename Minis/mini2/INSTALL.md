# Mini 2 installation and three-device run guide

This guide runs the C++17 `pgasnet` shared-memory library across three devices. It is the reference for setup, build and the launcher. For the ordered checklist of our in-person session (who does what, pass criteria, benchmarks, what to record), follow [handoff/ROUTER-SESSION.md](handoff/ROUTER-SESSION.md), which refers back to the sections here.

## 1. Get the same branch on every device

All devices must run **the same commit**: the transport's wire protocol is versioned (currently version 2) and a device built from a different commit is refused at start-up with "protocol mismatch".

If you already have a clone, update it:

```bash
git fetch origin
git checkout mini2-handoff
git pull --ff-only origin mini2-handoff
git log -1 --oneline        # compare this line on every device
```

Or clone it for the first time:

```bash
git clone --branch mini2-handoff --single-branch \
  https://github.com/neeraja0312/cmpe275-projects.git
cd cmpe275-projects/Minis/mini2
```

## 2. Install build tools

On macOS:

```bash
brew install cmake llvm
```

On Ubuntu or WSL2:

```bash
sudo apt update
sudo apt install -y cmake g++-13
```

## 3. Build on every device

From the `Minis/mini2` directory:

macOS:

```bash
cmake -S work -B work/build \
  -DCMAKE_CXX_COMPILER="$(brew --prefix llvm)/bin/clang++"
cmake --build work/build -j
```

Linux or WSL2:

```bash
cmake -S work -B work/build -DCMAKE_CXX_COMPILER=g++-13
cmake --build work/build -j
```

Verify the local implementation:

```bash
./work/build/pgasnet_tests
```

Expected result:

```text
60 tests, 0 failed checks
```

## 3b. The network: an unmanaged switch with no DHCP

Our network is a D-Link DGS-1005G: an unmanaged 5-port Gigabit **switch**, not a router. It has no DHCP server, no gateway and no internet. So:

1. **Do `git pull` and build first, while you still have internet** (WiFi on). Then turn WiFi off and plug in the cable.
2. Give each device a **static IP** on the same subnet, with no gateway and no DNS:

   | Device | Rank | IP address | Subnet mask |
   |---|---|---|---|
   | Mac of Neeraja | 0 | 192.168.50.11 | 255.255.255.0 |
   | Mac of Vandan | 1 | 192.168.50.12 | 255.255.255.0 |
   | Windows of Dhruv | 2 | 192.168.50.13 | 255.255.255.0 |

   macOS: System Settings > Network > the USB Ethernet adapter > Details > TCP/IP > Configure IPv4: *Manually*. Or in a terminal:
   ```bash
   networksetup -listallnetworkservices                       # find the adapter's name, for example "USB 10/100/1000 LAN"
   sudo networksetup -setmanual "USB 10/100/1000 LAN" 192.168.50.11 255.255.255.0
   ```
   Windows: Settings > Network & internet > Ethernet > IP assignment > Edit > Manual > IPv4: the address and mask above, gateway empty. With WSL2 in mirrored mode, WSL2 shares this address.
3. Check the link: macOS `ifconfig enX | grep media` should say `1000baseT` (Gigabit). `ping 192.168.50.12` between the Macs. Windows blocks ping by default, so test its port with `nc -vz 192.168.50.13 5100` while a PE is running.
4. Put the same three lines in `work/config/peers.txt` on every device (next section), port 5100.
5. When you are done, set the adapter back to *Using DHCP* so it works on normal networks again.

Write the switch model, the adapter models and the negotiated link speed in the report (threats to validity).

## 4. Configure the three devices

Create `work/config/peers.txt` on every device. The file must be identical everywhere:

```text
0 DEVICE_1_IP:5100
1 DEVICE_2_IP:5100
2 DEVICE_3_IP:5100
```

For example:

```text
0 192.168.50.11:5100
1 192.168.50.12:5100
2 192.168.50.13:5100
```

Use actual LAN addresses; do not use `127.0.0.1` for separate devices. Do not commit `peers.txt` if it contains private addresses.

Every device must be on the same network, allow inbound TCP port `5100`, use the same peer file/code revision, and use a unique rank `0`, `1`, or `2`.

Check the ports:

```bash
./work/scripts/check_peers.sh ./work/config/peers.txt
```

## 5. Start the shared-memory application

Start one process per device, within about 30 s of each other. The order does not matter: a PE retries until its peers are up.

Device 1:

```bash
./work/scripts/run_pe.sh \
  --rank 0 \
  --peers ./work/config/peers.txt \
  -- config_table --real --mode cached
```

Device 2:

```bash
./work/scripts/run_pe.sh \
  --rank 1 \
  --peers ./work/config/peers.txt \
  -- config_table --real --mode cached
```

Device 3:

```bash
./work/scripts/run_pe.sh \
  --rank 2 \
  --peers ./work/config/peers.txt \
  -- config_table --real --mode cached
```

The launcher sets `PGASNET_PEERS`, `PGASNET_RANK`, `SHMEM_SYMMETRIC_SIZE`, and `PGASNET_TIMEOUT_MS`. The TCP transport connects the peers automatically.

To test other consistency paths, replace `cached` with `seqlock` or `rpc` on all three devices.

## Troubleshooting

- `peer unreachable`: check IP addresses, firewall, port `5100`, and the peer file.
- `protocol mismatch`: rebuild all devices from the same commit with the same heap size.
- A process waits during startup: start the other ranks.
- Do not use duplicate ranks.

