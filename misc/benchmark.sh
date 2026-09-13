#!/usr/bin/env bash
# Builds a clean Release (no ASAN/coverage) unit_tests binary in a dedicated
# build-bench/ directory, runs the performance microbenchmarks, and appends
# the result to benchmarks/history.jsonl for tracking over time.
#
# Meant to be run locally, not in CI: GitHub Actions' shared runners are too
# noisy (variable CPU throughput) for numbers you can trust run-to-run. CI's
# `--benchmark` step stays as a smoke check that benchmarks still run at all,
# not as the source of truth for regressions. See issue #126.
set -euo pipefail
cd "$(dirname "$0")/.."

BUILD_DIR="build-bench"
cmake -B "$BUILD_DIR" -DCMAKE_BUILD_TYPE=Release -DREDACTOR_USE_ASAN=OFF -DREDACTOR_COVERAGE=OFF > /dev/null
cmake --build "$BUILD_DIR" -j"$(nproc)" --target unit_tests

BIN="$BUILD_DIR/unit_tests"
[ -x "$BIN" ] || BIN="$BUILD_DIR/Release/unit_tests"

RESULT_JSON="$(mktemp)"
trap 'rm -f "$RESULT_JSON"' EXIT
"$BIN" --benchmark --benchmark-output="$RESULT_JSON"

python3 "$(dirname "$0")/track_benchmark.py" "$RESULT_JSON"
