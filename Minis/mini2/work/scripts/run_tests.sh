#!/usr/bin/env bash
# Builds and runs all tests (W7).
#   run_tests.sh              release build
#   run_tests.sh --sanitize   release, then AddressSanitizer+UBSan, then ThreadSanitizer
# Compiler: $CXX, else g++-13, else clang++. Build trees: $BUILD_ROOT (default work/build*).
set -euo pipefail
cd "$(dirname "$0")/.."
CXX=${CXX:-$(command -v g++-13 || ls /opt/homebrew/opt/llvm/bin/clang++ 2>/dev/null || command -v clang++)}  # macOS: Homebrew LLVM (Apple clang is refused)
ROOT=${BUILD_ROOT:-.}

run() {  # name, extra cmake options...
  local dir="$ROOT/build$1"
  shift
  cmake -S . -B "$dir" -DCMAKE_CXX_COMPILER="$CXX" "$@" >/dev/null
  cmake --build "$dir" -j "$(nproc 2>/dev/null || sysctl -n hw.ncpu)" >/dev/null
  ctest --test-dir "$dir" --output-on-failure
  "$dir/workclaim" --loopback 6 --jobs 20000
  "$dir/pgasnet_tests" | tail -1
  network "$dir"
}

# Separate processes over TCP on 127.0.0.1. Everything runs even if one check fails.
network() {
  local failed=0
  for n in 2 3 6; do
    LIMIT_S=${LIMIT_S:-120} bash scripts/run_local.sh $n "$1/workclaim" --real --jobs 600 || failed=1
  done
  for mode in cached seqlock rpc; do
    LIMIT_S=${LIMIT_S:-120} bash scripts/run_local.sh 3 "$1/config_table" --real --mode $mode --reads 300 --updates 20 || failed=1
  done
  for check in truncate bulk death; do
    echo "-- netcheck $check"
    SHMEM_SYMMETRIC_SIZE=134217728 LIMIT_S=${LIMIT_S:-120} bash scripts/run_local.sh 3 "$1/netcheck" $check || failed=1
  done
  if ((failed)); then
    echo "NETWORK CHECKS FAILED (see above)"
    status=1
  fi
}

# The one leak in the tests is deliberate (tests/test_sync.cpp); every other leak still fails the run.
export LSAN_OPTIONS="suppressions='$PWD/scripts/lsan.supp'"
export TSAN_OPTIONS="suppressions='$PWD/scripts/tsan.supp'"  # the intentional seqlock race only
status=0
echo "== release"
run ""
if [[ "${1:-}" == "--sanitize" ]]; then
  # g++ 13 raises extra warnings in sanitizer builds (tests/test_ops.cpp under ASan, std fences in
  # src/seqlock.cpp under TSan), so warnings are not errors in these two builds.
  echo "== AddressSanitizer + UBSan"
  run -asan -DPGASNET_SANITIZE=address -DPGASNET_WERROR=OFF
  echo "== ThreadSanitizer"
  run -tsan -DPGASNET_SANITIZE=thread -DPGASNET_WERROR=OFF
fi
((status)) && exit 1
echo "ALL PASSED"
