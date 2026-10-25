#!/usr/bin/env python3
"""
Redactor Benchmark Regression Checker
Compares baseline and current benchmark JSON output files and reports deltas and regressions.
Exit code 0 on success (no regressions), exit code 1 if regressions exceed threshold.
"""

import sys
import json
import argparse
from typing import Dict, Any, List, Tuple


def parse_args():
    parser = argparse.ArgumentParser(description="Check for benchmark performance regressions.")
    parser.add_argument("--baseline", required=True, help="Path to baseline benchmark JSON file.")
    parser.add_argument("--current", required=True, help="Path to current benchmark JSON file.")
    parser.add_argument(
        "--threshold",
        type=float,
        default=15.0,
        help="Allowed percentage regression before flagging failure (default: 15.0%%).",
    )
    parser.add_argument(
        "--metric",
        choices=["mean_ms", "p95_ms", "p50_ms"],
        default="mean_ms",
        help="Metric to evaluate for regression (default: mean_ms).",
    )
    return parser.parse_args()


def load_json(path: str) -> Dict[str, Any]:
    try:
        with open(path, "r", encoding="utf-8") as f:
            return json.load(f)
    except Exception as e:
        print(f"Error reading JSON file {path}: {e}", file=sys.stderr)
        sys.exit(2)


def main():
    args = parse_args()
    base_data = load_json(args.baseline)
    curr_data = load_json(args.current)

    base_benches: Dict[str, Any] = base_data.get("benchmarks", {})
    curr_benches: Dict[str, Any] = curr_data.get("benchmarks", {})

    all_keys = sorted(set(base_benches.keys()) | set(curr_benches.keys()))

    print("\n" + "=" * 106)
    print("                                Redactor Benchmark Regression Report")
    print("=" * 106)
    print(
        f" {'Benchmark Name':<36} | {'Metric':<8} | {'Baseline (ms)':>13} | {'Current (ms)':>12} | {'Delta (%)':>10} | {'Status':<12}"
    )
    print("-" * 38 + "+----------+---------------+--------------+------------+-------------")

    regressions: List[str] = []
    faster_count = 0
    ok_count = 0

    for name in all_keys:
        if name not in base_benches:
            print(f" {name:<36} | {args.metric:<8} | {'-':>13} | {'NEW':>12} | {'-':>10} | {'[ NEW ]':<12}")
            continue
        if name not in curr_benches:
            print(f" {name:<36} | {args.metric:<8} | {'-':>13} | {'MISSING':>12} | {'-':>10} | {'[ MISSING ]':<12}")
            continue

        base_val = float(base_benches[name].get(args.metric, 0.0))
        curr_val = float(curr_benches[name].get(args.metric, 0.0))

        if base_val <= 0.0:
            pct_diff = 0.0
        else:
            pct_diff = ((curr_val - base_val) / base_val) * 100.0

        if pct_diff > args.threshold:
            status = "[ REGRESSION ]"
            regressions.append(f"{name} ({pct_diff:+.1f}%)")
        elif pct_diff < -args.threshold:
            status = "[ FASTER ]"
            faster_count += 1
        else:
            status = "[ OK ]"
            ok_count += 1

        delta_str = f"{pct_diff:+.2f}%"
        print(
            f" {name:<36} | {args.metric:<8} | {base_val:>13.3f} | {curr_val:>12.3f} | {delta_str:>10} | {status:<12}"
        )

    print("=" * 106)
    compared = len(base_benches.keys() & curr_benches.keys())
    print(
        f"Summary: {compared} benchmarks compared, {len(regressions)} regressions, "
        f"{faster_count} faster, {ok_count} within threshold (±{args.threshold:.1f}%)\n"
    )

    if regressions:
        print(f"FAILED: {len(regressions)} benchmark(s) regressed beyond {args.threshold:.1f}% threshold:")
        for r in regressions:
            print(f"  - {r}")
        sys.exit(1)
    else:
        print(f"PASSED: No performance regressions detected.")
        sys.exit(0)


if __name__ == "__main__":
    main()
