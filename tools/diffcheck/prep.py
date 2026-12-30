#!/usr/bin/env python3
"""prep.py REPO REV FILE  -> prints JSON {includes:[...], body:"..."}

Reads FILE at git REV, splits out its #include lines (to be hoisted above the
Old/New namespaces so system/shared headers are included once at global scope),
and returns the remaining text as the body to namespace-wrap. #pragma once is
dropped (it would wrongly suppress the second wrapped copy in the same TU).
"""
import sys, json, subprocess, re

def main():
    repo, rev, path = sys.argv[1], sys.argv[2], sys.argv[3]
    src = subprocess.check_output(["git", "-C", repo, "show", f"{rev}:{path}"]).decode("utf-8", "replace")
    includes, body = [], []
    for line in src.splitlines():
        s = line.strip()
        if s.startswith("#include"):
            includes.append(s)
        elif s.startswith("#pragma once"):
            continue  # must not suppress the second namespace-wrapped copy
        else:
            body.append(line)
    print(json.dumps({"includes": includes, "body": "\n".join(body)}))

if __name__ == "__main__":
    main()
