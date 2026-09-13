#!/usr/bin/env python3
"""Appends a benchmark result to benchmarks/history.jsonl and prints a
comparison against the previous recorded run on the SAME machine, flagging
regressions.

Absolute timings aren't comparable across different hardware (this project
is developed on various machines), so each entry records a machine
fingerprint (hostname + CPU model + core count) and comparisons only ever
look at the most recent entry from a matching machine - never across
machines.

Usage: track_benchmark.py <result.json>
Normally invoked by benchmark.sh, not run directly.
"""
import json
import os
import platform
import subprocess
import sys
import time
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parent.parent
HISTORY_PATH = REPO_ROOT / "benchmarks" / "history.jsonl"
REGRESSION_THRESHOLD = 0.10  # flag anything more than 10% slower


def git_commit():
    try:
        return subprocess.check_output(
            ["git", "rev-parse", "--short", "HEAD"], cwd=REPO_ROOT, text=True
        ).strip()
    except Exception:
        return "unknown"


def git_dirty():
    try:
        out = subprocess.check_output(
            ["git", "status", "--porcelain"], cwd=REPO_ROOT, text=True
        )
        return bool(out.strip())
    except Exception:
        return False


def cpu_model():
    if platform.system() == "Linux":
        try:
            with open("/proc/cpuinfo") as f:
                for line in f:
                    if line.lower().startswith("model name"):
                        return line.split(":", 1)[1].strip()
        except Exception:
            pass
    elif platform.system() == "Darwin":
        try:
            return subprocess.check_output(
                ["sysctl", "-n", "machdep.cpu.brand_string"], text=True
            ).strip()
        except Exception:
            pass
    return platform.processor() or platform.machine() or "unknown"


def machine_fingerprint():
    # Hostname is the actual comparison key (stable per physical machine,
    # differs across the various machines this project is developed on);
    # cpu/cores are recorded alongside just for a human-readable label.
    return {"id": platform.node() or "unknown", "cpu": cpu_model(), "cores": os.cpu_count()}


def find_previous_on_same_machine(machine_id):
    if not HISTORY_PATH.exists():
        return None, 0
    lines = [l for l in HISTORY_PATH.read_text().splitlines() if l.strip()]
    other_machines = 0
    for line in reversed(lines):
        entry = json.loads(line)
        if entry.get("machine", {}).get("id") == machine_id:
            return entry, other_machines
        other_machines += 1
    return None, other_machines


def main():
    if len(sys.argv) != 2:
        print("Usage: track_benchmark.py <result.json>", file=sys.stderr)
        sys.exit(1)

    with open(sys.argv[1]) as f:
        results = json.load(f)

    machine = machine_fingerprint()
    previous, skipped = find_previous_on_same_machine(machine["id"])

    entry = {
        "timestamp": time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime()),
        "commit": git_commit(),
        "dirty": git_dirty(),
        "machine": machine,
        "results": results,
    }

    HISTORY_PATH.parent.mkdir(parents=True, exist_ok=True)
    with open(HISTORY_PATH, "a") as f:
        f.write(json.dumps(entry) + "\n")

    marker = "*" if entry["dirty"] else ""
    print(f"\nRecorded benchmark run ({entry['commit']}{marker}) on "
          f"{machine['id']} ({machine['cpu']}, {machine['cores']} cores) to "
          f"{HISTORY_PATH.relative_to(REPO_ROOT)}")

    if not previous:
        note = f" ({skipped} run(s) on other machines skipped)" if skipped else ""
        print(f"No previous run on this machine to compare against.{note}")
        return

    prev_results = previous.get("results", {})
    print(f"\nComparison vs {previous.get('commit', 'unknown')} "
          f"({previous.get('timestamp', '?')}) on {machine['id']}:")
    print(f"{'Benchmark':<22} {'Prev (ms)':>12} {'Now (ms)':>12} {'Change':>10}")

    any_regression = False
    for name, data in results.items():
        now_ms = data.get("ms")
        if now_ms is None:
            continue
        prev_ms = prev_results.get(name, {}).get("ms")
        if prev_ms is None:
            print(f"{name:<22} {'--':>12} {now_ms:>12.2f} {'new':>10}")
            continue
        change = (now_ms - prev_ms) / prev_ms if prev_ms else 0.0
        flag = ""
        if change > REGRESSION_THRESHOLD:
            flag = "  <- SLOWER"
            any_regression = True
        elif change < -REGRESSION_THRESHOLD:
            flag = "  faster"
        print(f"{name:<22} {prev_ms:>12.2f} {now_ms:>12.2f} {change * 100:>+9.1f}%{flag}")

    if any_regression:
        print(f"\nRegression(s) detected (>{REGRESSION_THRESHOLD * 100:.0f}% slower than "
              "the last recorded run). Not failing the run - local tracking only.")


if __name__ == "__main__":
    main()
