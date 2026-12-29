#!/usr/bin/env python3
"""ci_report.py REVIEW.json  ->  GitHub-flavoured Markdown on stdout.

Turns a review.py report into the folded summary a reviewer reads: the count of
functions proven unchanged (collapsed), each behaviour difference with the input
that proves it, and anything left undecided or unreachable — each with its
reason. Exit code is always 0: a behaviour change is information for the
reviewer, not a build failure. Pass --fail-on-diff to exit 1 when any DIFFERS is
found (e.g. to block a PR until a human acks it)."""
import json, sys

def esc(s):
    return str(s).replace("|", "\\|").replace("\n", " ")

def main():
    av = sys.argv[1:]
    fail_on_diff = "--fail-on-diff" in av
    av = [a for a in av if not a.startswith("--")]
    rep = json.load(open(av[0]))
    rows = rep.get("functions", [])
    cov = rep.get("coverage", {})
    need = rep.get("need_human_read", [])

    by = {}
    for r in rows:
        by.setdefault(r.get("verdict", "?"), []).append(r)
    diff = by.get("DIFFERS", [])
    proven = by.get("PROVEN_SAME", [])
    undec = by.get("UNDECIDED", [])
    err = by.get("ERROR", [])
    cantskip = by.get("cannot_diff", []) + by.get("skipped", [])

    L = []
    L.append("## 🔬 diffcheck — behaviour review")
    L.append("")
    headline = (f"**{len(rows)} changed function(s)** · "
               f"🔴 {len(diff)} differ · 🟢 {len(proven)} proven identical · "
               f"🟡 {len(undec)} undecided · ⚪ {len(cantskip)} out of scope"
               + (f" · ⚠️ {len(err)} build error" if err else ""))
    L.append(headline)
    L.append("")
    L.append(f"A human needs to read **{len(need)}** of them.")
    L.append("")

    if diff:
        L.append("### 🔴 Behaviour changed — with the input that proves it")
        L.append("")
        L.append("| function | engine | input | old | new |")
        L.append("|---|---|---|---|---|")
        for r in diff:
            where = f" @ step {r['step']}" if r.get("step") is not None else ""
            L.append(f"| `{esc(r.get('name','?'))}`{where} | {r.get('engine','one-tu')} | "
                     f"`{esc(r.get('in', r.get('counterexample','')))[:60]}` | "
                     f"{esc(r.get('old',''))[:60]} | {esc(r.get('new',''))[:60]} |")
        L.append("")

    if proven:
        L.append(f"### 🟢 Proven identical ({len(proven)})")
        L.append("<sub>" + ", ".join(f"`{esc(r.get('name','?'))}`" for r in proven) + "</sub>")
        L.append("")

    if undec or err:
        L.append("<details><summary>🟡 Undecided / ⚠️ build errors</summary>")
        L.append("")
        for r in undec + err:
            L.append(f"- `{esc(r.get('name','?'))}` — {r.get('verdict')}"
                     + (f": {esc(r.get('note') or r.get('err',''))[:120]}" if (r.get('note') or r.get('err')) else ""))
        L.append("</details>")
        L.append("")

    if cantskip:
        L.append("<details><summary>⚪ Out of scope (folded away, with reasons)</summary>")
        L.append("")
        for r in cantskip:
            L.append(f"- `{esc(r.get('name','?'))}` — {r.get('verdict')}"
                     + (f": {esc(r.get('note',''))[:120]}" if r.get('note') else ""))
        L.append("</details>")
        L.append("")

    L.append("<sub>No “proven identical” verdict is ever wrong: it comes only from exhaustive "
             "enumeration, identical machine code, or an SMT proof — never from “fuzzed a while.” "
             "Undecided means undecided.</sub>")

    out = "\n".join(L)
    print(out)
    if fail_on_diff and diff:
        sys.exit(1)

if __name__ == "__main__":
    main()
