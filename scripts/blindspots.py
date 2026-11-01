#!/usr/bin/env python3
"""
Redactor blindspot map: ranks source files by how often they get fixed against
how little of them the tests run.

    scripts/blindspots.py --coverage coverage/summary.json     # gcovr --json-summary
    scripts/blindspots.py --coverage coverage/index.html       # gcovr --html (CI artifact)
    scripts/blindspots.py --from-ci                            # download the latest CI report
    scripts/blindspots.py --from-ci --html blindspots.html     # also write a treemap

For each file under src/ it joins:
  - line and branch coverage from gcovr,
  - fix commits (messages matching --fix-pattern) and all commits since --since,
  - how many test files mention the file's stem.

risk = fix commits x share of lines the tests never run. A file fixed 50 times
at 77% coverage outranks one fixed twice at 4%: the first is where the next
regression is likely to slip through.

It also lists .cpp files that the coverage report leaves out entirely (unity
builds and platform-only files can vanish from gcovr without a warning), which
otherwise read as "no data" rather than "not measured".
"""

import argparse
import glob
import html
import json
import os
import re
import subprocess
import sys
import tempfile
from collections import Counter

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SRC_EXT = (".cpp", ".hpp", ".c", ".h")
# Not expected in a Linux unit_tests coverage run.
NOT_MEASURED_OK = re.compile(r"(_amalgam\.cpp$|^Boot/|_Win32\.|_Wasm\.|_Web\.|_Android\.|_Mac\.)")


def git(*args):
    return subprocess.run(["git", "-C", ROOT, *args], check=True, capture_output=True, text=True).stdout


def rel(path):
    """Normalises a path to be relative to src/ (gcovr and git disagree)."""
    path = path.replace("\\", "/")
    i = path.find("src/")
    return path[i + 4:] if i >= 0 else path


# ---------------------------------------------------------------- coverage

def load_json_summary(path):
    data = json.load(open(path))
    out = {}
    for f in data.get("files", []):
        out[rel(f["filename"])] = {
            "lines": f.get("line_total", 0),
            "lines_hit": f.get("line_covered", 0),
            "branches": f.get("branch_total", 0),
            "branches_hit": f.get("branch_covered", 0),
        }
    return out


def load_html_index(path):
    """Parses gcovr's --html-details index page, one <tr> per file."""
    text = open(path, encoding="utf-8").read()
    out = {}
    for row in re.findall(r"<tr>(.*?)</tr>", text, re.S):
        name = re.search(r'<a href="[^"]+">([^<]+)</a>', row)
        lines = re.search(r'line-coverage[^>]*>\s*(\d+) / (\d+)\s*<', row)
        if not name or not lines:
            continue
        branches = re.search(r'branch-coverage[^>]*>\s*(\d+) / (\d+)\s*<', row)
        out[rel("src/" + name.group(1))] = {
            "lines": int(lines.group(2)),
            "lines_hit": int(lines.group(1)),
            "branches": int(branches.group(2)) if branches else 0,
            "branches_hit": int(branches.group(1)) if branches else 0,
        }
    return out


def load_coverage(path):
    if os.path.isdir(path):
        for name in ("summary.json", "coverage.json", "index.html"):
            if os.path.exists(os.path.join(path, name)):
                return load_coverage(os.path.join(path, name))
        sys.exit(f"no summary.json or index.html in {path}")
    return load_json_summary(path) if path.endswith(".json") else load_html_index(path)


def download_ci_coverage(branch):
    cmd = ["gh", "run", "list", "--workflow", "tests.yml", "--status", "success", "-L", "1",
           "--json", "databaseId,headBranch,createdAt"]
    if branch:
        cmd += ["--branch", branch]
    runs = json.loads(subprocess.run(cmd, cwd=ROOT, check=True, capture_output=True, text=True).stdout)
    if not runs:
        sys.exit("no successful tests.yml run found" + (f" on {branch}" if branch else ""))
    run = runs[0]
    dest = tempfile.mkdtemp(prefix="redactor-coverage-")
    subprocess.run(["gh", "run", "download", str(run["databaseId"]), "-n", "coverage-report", "-D", dest],
                   cwd=ROOT, check=True)
    print(f"coverage: run {run['databaseId']} on {run['headBranch']} ({run['createdAt'][:10]})", file=sys.stderr)
    return dest


# ---------------------------------------------------------------- history & tests

def commit_counts(since, pattern=None):
    args = ["log", f"--since={since}", "--no-merges", "--name-only", "--format="]
    if pattern:
        args += ["-i", "-E", f"--grep={pattern}"]
    return Counter(rel(l) for l in git(*args, "--", "src").splitlines() if l.strip())


def test_refs(files):
    """How many test files mention each source file's stem (Editor.cpp -> 'Editor')."""
    tests = {}
    for p in glob.glob(os.path.join(ROOT, "tests", "*.[ch]pp")):
        tests[p] = open(p, encoding="utf-8", errors="replace").read()
    out = {}
    for f in files:
        stem = os.path.splitext(os.path.basename(f))[0]
        pat = re.compile(r"\b" + re.escape(stem) + r"\b")
        out[f] = sum(1 for t in tests.values() if pat.search(t))
    return out


# ---------------------------------------------------------------- report

def build_rows(cov, fixes, commits):
    tracked = [rel(f) for f in git("ls-files", "src").splitlines() if f.endswith(SRC_EXT)]
    refs = test_refs(tracked)
    rows = []
    for f in tracked:
        c = cov.get(f)
        lines = c["lines"] if c else 0
        hit = c["lines_hit"] if c else 0
        miss_frac = (1 - hit / lines) if lines else 0.0
        rows.append({
            "file": f,
            "measured": c is not None,
            "lines": lines,
            "missed": lines - hit,
            "line_pct": 100.0 * hit / lines if lines else None,
            "branch_pct": 100.0 * c["branches_hit"] / c["branches"] if c and c["branches"] else None,
            "fixes": fixes.get(f, 0),
            "commits": commits.get(f, 0),
            "test_refs": refs.get(f, 0),
            "risk": fixes.get(f, 0) * miss_frac,
        })
    return rows


def pct(v):
    return "   -  " if v is None else f"{v:5.1f}%"


def print_report(rows, top, since):
    measured = [r for r in rows if r["measured"]]
    lines = sum(r["lines"] for r in measured)
    missed = sum(r["missed"] for r in measured)
    print(f"{len(measured)} files measured, {lines - missed}/{lines} lines covered "
          f"({100.0 * (lines - missed) / max(lines, 1):.1f}%); history since {since}\n")

    header = f"{'risk':>5} {'lines':>6} {'branch':>6} {'miss':>5} {'fixes':>5} {'commits':>7} {'tests':>5}  file"

    def table(title, items):
        print(f"== {title}")
        print(header)
        for r in items:
            print(f"{r['risk']:5.1f} {pct(r['line_pct'])} {pct(r['branch_pct'])} {r['missed']:5d} "
                  f"{r['fixes']:5d} {r['commits']:7d} {r['test_refs']:5d}  {r['file']}")
        print()

    table("highest risk (fix commits x uncovered share)",
          sorted([r for r in measured if r["risk"] > 0], key=lambda r: -r["risk"])[:top])
    table("most uncovered lines",
          sorted(measured, key=lambda r: -r["missed"])[:top])
    table("barely tested (< 40% of lines, >= 50 lines)",
          sorted([r for r in measured if r["lines"] >= 50 and r["line_pct"] < 40], key=lambda r: r["line_pct"]))

    absent = [r for r in rows if not r["measured"] and r["file"].endswith((".cpp", ".c"))]
    unexpected = [r for r in absent if not NOT_MEASURED_OK.search(r["file"])]
    print(f"== not in the coverage report ({len(unexpected)} unexpected, "
          f"{len(absent) - len(unexpected)} amalgam/platform-only skipped)")
    for r in unexpected:
        note = f"{r['test_refs']} test files mention it" if r["test_refs"] else "no test mentions it"
        print(f"   {r['file']}  ({note}, {r['fixes']} fixes)")


# ---------------------------------------------------------------- treemap

def squarify(items, x, y, w, h):
    """Squarified treemap (Bruls et al.). items: [(size, payload)] sorted desc."""
    out = []
    items = [it for it in items if it[0] > 0]
    total = sum(s for s, _ in items)
    if not items or w <= 0 or h <= 0:
        return out
    scale = w * h / total
    items = [(s * scale, p) for s, p in items]

    def worst(row, side):
        s = sum(a for a, _ in row)
        return max(max(side * side * a / (s * s), (s * s) / (side * side * a)) for a, _ in row)

    while items:
        side = min(w, h)
        row = [items.pop(0)]
        while items and worst(row + [items[0]], side) <= worst(row, side):
            row.append(items.pop(0))
        s = sum(a for a, _ in row)
        if w >= h:  # lay the row out as a column on the left
            cw, cy = s / h, y
            for a, p in row:
                out.append((x, cy, cw, a / cw, p))
                cy += a / cw
            x, w = x + cw, w - cw
        else:       # as a row along the top
            rh, cx = s / w, x
            for a, p in row:
                out.append((cx, y, a / rh, rh, p))
                cx += a / rh
            y, h = y + rh, h - rh
    return out


def risk_colour(r, max_risk):
    if not r["measured"]:
        return "#8a8f98"
    t = min(1.0, (r["risk"] / max_risk) ** 0.5) if max_risk else 0.0
    # green (low) -> amber -> red (high)
    hue = 130 * (1 - t)
    return f"hsl({hue:.0f} 65% 45%)"


def write_html(rows, path, since):
    W, H = 1600, 900
    files = [r for r in rows if r["lines"] > 0 or not r["measured"]]
    for r in files:
        r["_size"] = r["lines"] or 20  # unmeasured files get a token tile
    dirs = {}
    for r in files:
        dirs.setdefault(r["file"].split("/")[0] if "/" in r["file"] else ".", []).append(r)
    max_risk = max((r["risk"] for r in files), default=0)

    tiles = []
    dir_items = sorted(((sum(r["_size"] for r in rs), d) for d, rs in dirs.items()), reverse=True)
    for dx, dy, dw, dh, d in squarify(dir_items, 0, 0, W, H):
        tiles.append(f'<rect class="dir" x="{dx:.1f}" y="{dy:.1f}" width="{dw:.1f}" height="{dh:.1f}"/>')
        tiles.append(f'<text class="dirname" x="{dx + 4:.1f}" y="{dy + 14:.1f}">{html.escape(d)}</text>')
        inner = sorted(((r["_size"], r) for r in dirs[d]), key=lambda t: -t[0])
        for fx, fy, fw, fh, r in squarify(inner, dx + 2, dy + 18, dw - 4, dh - 20):
            tip = (f"{r['file']}\nlines {pct(r['line_pct']).strip()}  branches {pct(r['branch_pct']).strip()}\n"
                   f"{r['missed']} lines never run, {r['fixes']} fix commits, {r['commits']} commits\n"
                   f"risk {r['risk']:.1f}, mentioned by {r['test_refs']} test files"
                   + ("" if r["measured"] else "\nNOT IN COVERAGE REPORT"))
            label = os.path.basename(r["file"]) if fw > 70 and fh > 14 else ""
            tiles.append(
                f'<g><title>{html.escape(tip)}</title>'
                f'<rect x="{fx:.1f}" y="{fy:.1f}" width="{max(fw - 1, 0):.1f}" height="{max(fh - 1, 0):.1f}" '
                f'fill="{risk_colour(r, max_risk)}"/>'
                + (f'<text x="{fx + 3:.1f}" y="{fy + 12:.1f}">{html.escape(label)}</text>' if label else "")
                + "</g>")

    page = f"""<!doctype html>
<html lang="en"><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>Redactor Blindspots</title>
<style>
:root {{ --bg:#fafafa; --fg:#1d1f23; --muted:#5d636d; --dir:#e4e6ea; }}
@media (prefers-color-scheme: dark) {{ :root {{ --bg:#16181c; --fg:#e8eaed; --muted:#9aa0a8; --dir:#2a2d33; }} }}
body {{ margin:0; padding:16px; background:var(--bg); color:var(--fg); font:14px system-ui, sans-serif; }}
h1 {{ font-size:18px; margin:0 0 4px; }}
p {{ color:var(--muted); margin:0 0 12px; }}
svg {{ width:100%; height:auto; display:block; }}
.dir {{ fill:var(--dir); }}
.dirname {{ fill:var(--fg); font-weight:600; font-size:12px; }}
text {{ fill:#fff; font-size:10px; pointer-events:none; }}
.legend span {{ display:inline-block; width:14px; height:10px; margin:0 4px 0 12px; vertical-align:middle; }}
</style></head><body>
<h1>Redactor blindspots</h1>
<p>Tile size = coverable lines. Colour = risk (fix commits since {html.escape(since)} &times; share of lines never run).
Hover a tile for numbers.
<span class="legend"><span style="background:hsl(130 65% 45%)"></span>low
<span style="background:hsl(40 65% 45%)"></span>medium
<span style="background:hsl(0 65% 45%)"></span>high
<span style="background:#8a8f98"></span>not in coverage report</span></p>
<svg viewBox="0 0 {W} {H}" role="img" aria-label="Treemap of source files by size and risk">
{''.join(tiles)}
</svg></body></html>
"""
    open(path, "w", encoding="utf-8").write(page)
    print(f"\ntreemap: {path}", file=sys.stderr)


# ---------------------------------------------------------------- main

def main():
    ap = argparse.ArgumentParser(description="Rank Redactor source files by fix churn against test coverage.")
    src = ap.add_mutually_exclusive_group(required=True)
    src.add_argument("--coverage", help="gcovr --json-summary file, gcovr HTML index, or a directory holding one")
    src.add_argument("--from-ci", action="store_true", help="download the latest successful tests.yml coverage artifact")
    ap.add_argument("--branch", help="with --from-ci: only runs on this branch")
    ap.add_argument("--since", default="6 months ago", help="git history window (default: 6 months ago)")
    ap.add_argument("--fix-pattern", default="fix", help="case-insensitive git --grep regex (POSIX ERE, no \\b) for bug-fix commits (default: fix)")
    ap.add_argument("--top", type=int, default=20, help="rows per table (default: 20)")
    ap.add_argument("--html", help="also write a treemap page to this path")
    ap.add_argument("--json", help="also write all rows as JSON to this path")
    a = ap.parse_args()

    cov = load_coverage(download_ci_coverage(a.branch) if a.from_ci else a.coverage)
    if not cov:
        sys.exit("coverage report had no file rows")
    rows = build_rows(cov, commit_counts(a.since, a.fix_pattern), commit_counts(a.since))
    print_report(rows, a.top, a.since)
    if a.json:
        json.dump(rows, open(a.json, "w"), indent=1)
    if a.html:
        write_html(rows, a.html, a.since)


if __name__ == "__main__":
    main()
