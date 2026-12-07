# Mini 2 installation and three-device run guide

This guide runs the C++17 `pgasnet` shared-memory library across three devices.

## 1. Get the same branch on every device

On the development device, after adding the implementation and this guide:

```bash
git add Minis/mini2/work/src/transport_tcp.cpp \
  Minis/mini2/work/scripts/run_pe.sh \
  Minis/mini2/work/scripts/check_peers.sh \
  Minis/mini2/work/config/peers.example.txt \
  Minis/mini2/work/config/peers.local-2.txt \
  Minis/mini2/README.md Minis/mini2/INSTALL.md
git commit -m "Add TCP shared memory transport and three-device setup"
git push origin mini2-handoff
```

On the other devices, update the existing clone:

```bash
git fetch origin
git checkout mini2-handoff
git pull --ff-only origin mini2-handoff
```

Or clone it for the first time:

```bash
git clone --branch mini2-handoff --single-branch \
  https://github.com/neeraja0312/cmpe275-projects.git
cd cmpe275-projects
cd Minis/mini2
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
44 tests, 0 failed checks
```

## 4. Configure the three devices

Create `work/config/peers.txt` on every device. The file must be identical everywhere:

```text
0 DEVICE_1_IP:5100
1 DEVICE_2_IP:5100
2 DEVICE_3_IP:5100
```

For example:

```text
0 192.168.1.10:5100
1 192.168.1.11:5100
2 192.168.1.12:5100
```

Use actual LAN addresses; do not use `127.0.0.1` for separate devices. Do not commit `peers.txt` if it contains private addresses.

Every device must be on the same network, allow inbound TCP port `5100`, use the same peer file/code revision, and use a unique rank `0`, `1`, or `2`.

Check the ports:

```bash
./work/scripts/check_peers.sh ./work/config/peers.txt
```

## 5. Start the shared-memory application

Start one process per device. Start rank 0 first when possible.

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

