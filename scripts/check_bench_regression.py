#!/usr/bin/env python3
"""
Redactor Benchmark Regression Checker
Compares baseline and current benchmark JSON output files and reports deltas and regressions.
Exit code 0 on success (no regressions), exit code 1 if regressions exceed threshold.

--baseline and --current each take one or more files. With several runs of the
same build, each benchmark's best (lowest) value across them is compared: noise
only ever adds time, so the minimum is the steadiest estimate.
"""

import sys
import json
import argparse
from typing import Dict, Any, List, Optional


def parse_args():
    parser = argparse.ArgumentParser(description="Check for benchmark performance regressions.")
    parser.add_argument(
        "--baseline", required=True, nargs="+", help="Baseline benchmark JSON file(s), from runs of one build."
    )
    parser.add_argument(
        "--current", required=True, nargs="+", help="Current benchmark JSON file(s), from runs of one build."
    )
    parser.add_argument(
        "--threshold",
        type=float,
        default=15.0,
        help="Allowed percentage regression before flagging failure (default: 15.0%%).",
    )
    parser.add_argument(
        "--metric",
        choices=["mean_ms", "p95_ms", "p50_ms", "min_ms"],
        default="mean_ms",
        help="Metric to evaluate for regression (default: mean_ms).",
    )
    parser.add_argument(
        "--markdown",
        metavar="PATH",
        help="Also append the report as a Markdown table to PATH (e.g. $GITHUB_STEP_SUMMARY).",
    )
    return parser.parse_args()


def load_json(path: str) -> Dict[str, Any]:
    try:
        with open(path, "r", encoding="utf-8") as f:
            return json.load(f)
    except Exception as e:
        print(f"Error reading JSON file {path}: {e}", file=sys.stderr)
        sys.exit(2)


def best_of(paths: List[str], metric: str) -> Dict[str, float]:
    """Each benchmark's lowest `metric` across the runs in `paths`."""
    best: Dict[str, float] = {}
    for path in paths:
        for name, entry in load_json(path).get("benchmarks", {}).items():
            value = float(entry.get(metric, 0.0))
            if name not in best or value < best[name]:
                best[name] = value
    return best


def main():
    args = parse_args()
    base_benches = best_of(args.baseline, args.metric)
    curr_benches = best_of(args.current, args.metric)

    all_keys = sorted(set(base_benches.keys()) | set(curr_benches.keys()))

    print("\n" + "=" * 106)
    print("                                Redactor Benchmark Regression Report")
    print("=" * 106)
    if len(args.baseline) > 1 or len(args.current) > 1:
        print(f" Best of {len(args.baseline)} baseline and {len(args.current)} current run(s)")
    print(
        f" {'Benchmark Name':<36} | {'Metric':<8} | {'Baseline (ms)':>13} | {'Current (ms)':>12} | {'Delta (%)':>10} | {'Status':<12}"
    )
    print("-" * 38 + "+----------+---------------+--------------+------------+-------------")

    regressions: List[str] = []
    faster_count = 0
    ok_count = 0
    # (name, baseline, current, delta %, status) for the Markdown report
    rows: List[tuple] = []

    for name in all_keys:
        if name not in base_benches:
            print(f" {name:<36} | {args.metric:<8} | {'-':>13} | {'NEW':>12} | {'-':>10} | {'[ NEW ]':<12}")
            rows.append((name, None, curr_benches[name], None, "new"))
            continue
        if name not in curr_benches:
            print(f" {name:<36} | {args.metric:<8} | {'-':>13} | {'MISSING':>12} | {'-':>10} | {'[ MISSING ]':<12}")
            rows.append((name, base_benches[name], None, None, "missing"))
            continue

        base_val = base_benches[name]
        curr_val = curr_benches[name]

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
        rows.append((name, base_val, curr_val, pct_diff, status.strip("[] ").lower()))

        delta_str = f"{pct_diff:+.2f}%"
        print(
            f" {name:<36} | {args.metric:<8} | {base_val:>13.3f} | {curr_val:>12.3f} | {delta_str:>10} | {status:<12}"
        )

    print("=" * 106)
    compared = len(base_benches.keys() & curr_benches.keys())
    summary = (
        f"{compared} benchmarks compared, {len(regressions)} regressions, "
        f"{faster_count} faster, {ok_count} within threshold (±{args.threshold:.1f}%)"
    )
    print(f"Summary: {summary}\n")

    if args.markdown:
        write_markdown(args, rows, summary, regressions)

    if regressions:
        print(f"FAILED: {len(regressions)} benchmark(s) regressed beyond {args.threshold:.1f}% threshold:")
        for r in regressions:
            print(f"  - {r}")
        sys.exit(1)
    else:
        print(f"PASSED: No performance regressions detected.")
        sys.exit(0)


def write_markdown(args, rows: List[tuple], summary: str, regressions: List[str]) -> None:
    def ms(v: Optional[float]) -> str:
        return "-" if v is None else f"{v:.3f}"

    labels = {"regression": "🔴 regression", "faster": "🟢 faster", "ok": "ok", "new": "new", "missing": "missing"}
    lines = [
        "## Benchmarks",
        "",
        f"{'❌' if regressions else '✅'} {summary}. Metric: `{args.metric}`, "
        f"best of {len(args.baseline)} baseline and {len(args.current)} current run(s).",
        "",
        "| Benchmark | Baseline (ms) | Current (ms) | Delta | Status |",
        "|---|--:|--:|--:|---|",
    ]
    # Regressions first, then the rest by name.
    order = {"regression": 0, "faster": 1, "missing": 2, "new": 3, "ok": 4}
    for name, base, curr, pct, status in sorted(rows, key=lambda r: (order[r[4]], r[0])):
        delta = "-" if pct is None else f"{pct:+.1f}%"
        lines.append(f"| `{name}` | {ms(base)} | {ms(curr)} | {delta} | {labels[status]} |")
    try:
        with open(args.markdown, "a", encoding="utf-8") as f:
            f.write("\n".join(lines) + "\n")
    except Exception as e:
        print(f"Error writing Markdown report {args.markdown}: {e}", file=sys.stderr)


if __name__ == "__main__":
    main()
