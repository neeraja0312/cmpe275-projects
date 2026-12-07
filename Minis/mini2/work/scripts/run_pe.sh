#!/usr/bin/env bash
set -euo pipefail

# Start one pgasnet PE. Run this same command on every device, changing only
# --rank. The peers file must contain the same ranks/addresses on every host.

rank=""
peers=""
build_dir="$(cd "$(dirname "$0")/.." && pwd)/build"
heap="67108864"
timeout="30000"

while [[ $# -gt 0 ]]; do
  case "$1" in
    --rank) rank="$2"; shift 2 ;;
    --peers) peers="$2"; shift 2 ;;
    --build) build_dir="$2"; shift 2 ;;
    --heap) heap="$2"; shift 2 ;;
    --timeout-ms) timeout="$2"; shift 2 ;;
    --) shift; break ;;
    *) echo "unknown option: $1" >&2; exit 2 ;;
  esac
done

if [[ -z "$rank" || -z "$peers" || $# -lt 1 ]]; then
  echo "usage: $0 --rank N --peers FILE [--build DIR] [--heap BYTES] [--timeout-ms MS] -- PROGRAM [ARGS...]" >&2
  exit 2
fi
if [[ ! -r "$peers" ]]; then
  echo "peers file is not readable: $peers" >&2
  exit 2
fi
program="$1"; shift
if [[ "$program" != /* ]]; then program="$build_dir/$program"; fi
if [[ ! -x "$program" ]]; then
  echo "program is not executable: $program (build with cmake first)" >&2
  exit 2
fi

export PGASNET_PEERS="$(cd "$(dirname "$peers")" && pwd)/$(basename "$peers")"
export PGASNET_RANK="$rank"
export SHMEM_SYMMETRIC_SIZE="$heap"
export PGASNET_TIMEOUT_MS="$timeout"
exec "$program" "$@"

