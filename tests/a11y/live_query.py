#!/usr/bin/python3.12 -I
# Query the REAL running redactor binary over AT-SPI.
import sys, time
import gi
gi.require_version("Atspi", "2.0")
from gi.repository import Atspi

def find_app(name, tries=80):
    d = Atspi.get_desktop(0)
    for _ in range(tries):
        for i in range(d.get_child_count()):
            try:
                a = d.get_child_at_index(i)
                if a and a.get_name() == name: return a
            except Exception: pass
        time.sleep(0.25)
    return None

def find_role(n, role, acc=None):
    acc = acc if acc is not None else []
    try:
        if n.get_role_name() == role: acc.append(n)
        for i in range(n.get_child_count()):
            c = n.get_child_at_index(i)
            if c: find_role(c, role, acc)
    except Exception: pass
    return acc

fails=[]
def ck(label, cond, detail=""):
    print(f"  [{'PASS' if cond else 'FAIL'}] {label} {detail}")
    if not cond: fails.append(label)

app = find_app("Redactor")
if not app:
    print("FAIL: real Redactor app not found on the a11y bus"); sys.exit(1)
print("Found LIVE app:", app.get_name(), "| role:", app.get_role_name(),
      "| top-level children:", app.get_child_count())

texts = find_role(app, "text")
ck("at least one editor (role 'text') present", len(texts) >= 1, f"(found {len(texts)})")

ed = None
for t in texts:
    try:
        if t.get_character_count() > 0: ed = t; break
    except Exception: pass
ed = ed or (texts[0] if texts else None)

if ed:
    cc = ed.get_character_count()
    ck("editor has text content", cc > 0, f"(chars={cc})")
    caret = ed.get_caret_offset()
    ck("caret offset readable", caret >= 0, f"(={caret})")
    line = ed.get_string_at_offset(0, Atspi.TextGranularity.LINE)
    print("    line @0:", repr(line.content))
    ck("first line readable & non-empty", len(line.content.strip()) > 0)
    # word stepping: find offset of 'main' if present, else just read a word
    full = Atspi.Text.get_text(ed, 0, cc)
    idx = full.find("main")
    if idx >= 0:
        w = ed.get_string_at_offset(idx, Atspi.TextGranularity.WORD)
        ck("word at 'main' offset", w.content == "main", f"(got {w.content!r})")
    # set caret and read it back (AT drives the caret)
    ok = ed.set_caret_offset(5)
    time.sleep(0.2)
    ck("AT can set the caret", ok and ed.get_caret_offset() == 5, f"(now {ed.get_caret_offset()})")

btns = find_role(app, "push button")
ck("interactive controls surfaced (push buttons)", len(btns) >= 1, f"(found {len(btns)})")
if btns:
    print("    sample buttons:", [b.get_name() for b in btns[:6]])

print()
print(("FAILED: "+str(fails)) if fails else "RESULT: REAL APP — ALL CHECKS PASSED")
sys.exit(1 if fails else 0)
