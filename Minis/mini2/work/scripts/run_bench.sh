#!/usr/bin/env bash
# Runs every benchmark on this machine and writes raw CSVs plus machine and footprint information (W7).
# Everything this script produces is CO-LOCATED: the loopback fabric and TCP to 127.0.0.1.
#   run_bench.sh [output dir]      default: data/<host>-<date>
# TRIALS=n changes the number of recorded samples (default 50). Do not run other heavy programs meanwhile.
set -euo pipefail
cd "$(dirname "$0")/.."
OUT=${1:-data/$(hostname)-$(date +%Y%m%d-%H%M)}
TRIALS=${TRIALS:-50}
PORT=${PORT:-5599}
BUILD=${BUILD_ROOT:-.}/build-bench
CXX=${CXX:-$(command -v g++-13 || ls /opt/homebrew/opt/llvm/bin/clang++ 2>/dev/null || command -v clang++)}  # macOS: Homebrew LLVM (Apple clang is refused)
mkdir -p "$OUT" "$BUILD"
BUILD=$(cd "$BUILD" && pwd)

start=$(date +%s)
cmake -S . -B "$BUILD" -DCMAKE_CXX_COMPILER="$CXX" -DCMAKE_BUILD_TYPE=Release >/dev/null
cmake --build "$BUILD" --clean-first -j "$(nproc 2>/dev/null || sysctl -n hw.ncpu)" >/dev/null
build_s=$(($(date +%s) - start))

git_in_repo() { git -c safe.directory='*' "$@" 2>/dev/null || echo unknown; }
{
  echo "date: $(date +%Y-%m-%dT%H:%M:%S%z)"
  echo "host: $(hostname)"
  echo "kernel: $(uname -srm)"
  echo "os: $(. /etc/os-release 2>/dev/null && echo "$PRETTY_NAME" || sw_vers -productVersion)"
  echo "cpu: $(lscpu 2>/dev/null | grep -m1 'Model name' | cut -d: -f2 | xargs || sysctl -n machdep.cpu.brand_string)"
  echo "cpus_visible: $(nproc 2>/dev/null || sysctl -n hw.ncpu)"
  echo "memory: $(free -h 2>/dev/null | awk '/^Mem:/ {print $2}')"
  echo "compiler: $("$CXX" --version | head -1)"
  echo "git_commit: $(git_in_repo rev-parse HEAD)"
  echo "uncommitted_source_files: $(git_in_repo status --porcelain -- include src tests apps bench | wc -l)"
  echo "trials: $TRIALS"
} >"$OUT/machine.txt"

# Footprint (part of E11): sizes, lines of code, run-time libraries of one program.
{
  echo "metric,value,unit"
  strip -o "$BUILD/stripped.a" --strip-debug "$BUILD/libpgasnet.a" 2>/dev/null || cp "$BUILD/libpgasnet.a" "$BUILD/stripped.a"
  echo "static_library_bytes,$(wc -c <"$BUILD/stripped.a"),bytes"
  echo "shared_library_bytes,$(wc -c <"$(ls "$BUILD"/libpgasnet.so "$BUILD"/libpgasnet.dylib 2>/dev/null | head -1)"),bytes"
  for d in include src apps bench tests; do
    echo "lines_$d,$(find $d -name '*.h' -o -name '*.cpp' | xargs cat | wc -l),lines_including_comments"
  done
  echo "clean_build_all_targets,$build_s,s"
} >"$OUT/footprint.csv"
(ldd "$BUILD/config_table" 2>/dev/null || otool -L "$BUILD/config_table") >"$OUT/runtime-libraries.txt"

bench() { echo "== $*" >&2; "$BUILD/bench_pgas" --trials "$TRIALS" "$@"; }
bench --loopback 2 --exp e1 --out "$OUT/e1.csv"
bench --loopback 2 --exp e2 --out "$OUT/e2.csv"
bench --loopback 2 --exp e5 --out "$OUT/e5-loopback.csv"
bench --loopback 2 --exp e10 --out "$OUT/e10.csv"
for n in 2 3 4 6 8; do
  bench --loopback $n --exp e3 --out "$OUT/e3-n$n.csv"
  bench --loopback $n --exp e4 --out "$OUT/e4-n$n.csv"
done

echo "== baselines over TCP on 127.0.0.1" >&2
"$BUILD/baseline" --serve "$PORT" 2>/dev/null &
server=$!
trap 'kill $server 2>/dev/null || true' EXIT
"$BUILD/baseline" --connect "127.0.0.1:$PORT" --trials "$TRIALS" --out "$OUT/baseline-tcp.csv"

# Separate processes over the TCP transport, still on this machine. A failure is reported, not hidden, and does
# not stop the rest. Operations per sample are capped because a network operation is far slower than a copy.
echo "== TCP transport, processes on 127.0.0.1" >&2
net() { # PEs, experiment
  SHMEM_SYMMETRIC_SIZE=33554432 PGASNET_TIMEOUT_MS=0 LIMIT_S=${LIMIT_S:-900} bash scripts/run_local.sh "$1"     "$BUILD/bench_pgas" --real --exp "$2" --max-ops "${NET_MAX_OPS:-200}" --trials "$TRIALS"     --out "$OUT/net-$2-n$1.csv" || echo "network experiment $2 with $1 PEs FAILED" | tee -a "$OUT/failures.txt" >&2
}
if [[ -f src/transport_tcp.cpp ]]; then
  for e in e1 e2 e5 e10; do net 2 $e; done
  for n in 2 3 6; do net $n e3; net $n e4; done
fi

python3 scripts/plot.py "$OUT"
echo "results in $OUT"
