#!/usr/bin/env bash
# Starts N PEs as separate processes on this machine over 127.0.0.1 (W7): the single-machine stand-in for
# run_pe.sh on N laptops.   run_local.sh N PROGRAM [ARGS...]
# Prints each PE's output, and exits non-zero if any PE failed. $PORT_BASE (default 5300) picks the ports;
# $SHMEM_SYMMETRIC_SIZE, $PGASNET_TIMEOUT_MS and $LIMIT_S (kill after, default 300) are honoured.
set -uo pipefail
(($# >= 2)) || { echo "usage: $0 N PROGRAM [ARGS...]" >&2; exit 2; }
n=$1
shift
dir=$(mktemp -d)
trap 'rm -rf "$dir"' EXIT
for ((r = 0; r < n; r++)); do echo "$r 127.0.0.1:$((${PORT_BASE:-5300} + r))"; done >"$dir/peers"
# macOS has no timeout(1): fall back to an alarm in perl (exit status 142 there, not 124)
if command -v timeout >/dev/null; then limit() { timeout "$@"; }; else limit() { local s=$1; shift; perl -e 'alarm shift; exec @ARGV' "$s" "$@"; }; fi
pids=()
for ((r = 0; r < n; r++)); do
  PGASNET_PEERS="$dir/peers" PGASNET_RANK=$r limit "${LIMIT_S:-300}" "$@" >"$dir/out.$r" 2>&1 &
  pids+=($!)
done
status=0
for ((r = 0; r < n; r++)); do
  wait "${pids[$r]}"
  code=$?
  sed "s/^/[rank $r] /" "$dir/out.$r"
  if ((code != 0)); then
    echo "[rank $r] exit status $code (124 or 142 = killed after ${LIMIT_S:-300} s)"
    status=1
  fi
done
exit $status
