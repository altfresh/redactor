#!/usr/bin/python3.12 -I
# Scripted AT-SPI client: connects as an assistive technology would, finds the
# Redactor app, and asserts the accessibility tree matches the editor content.
import sys, time
import gi
gi.require_version("Atspi", "2.0")
from gi.repository import Atspi

def find_app(name, tries=50):
    desktop = Atspi.get_desktop(0)
    for _ in range(tries):
        for i in range(desktop.get_child_count()):
            try:
                app = desktop.get_child_at_index(i)
                if app and app.get_name() == name:
                    return app
            except Exception:
                pass
        time.sleep(0.2)
    return None

def walk(node, depth=0):
    out = []
    try:
        out.append((depth, node.get_role_name(), node.get_name()))
        for i in range(node.get_child_count()):
            c = node.get_child_at_index(i)
            if c: out.extend(walk(c, depth+1))
    except Exception as e:
        out.append((depth, "ERR", str(e)))
    return out

def find_by_role(node, role_name):
    try:
        if node.get_role_name() == role_name:
            return node
        for i in range(node.get_child_count()):
            c = node.get_child_at_index(i)
            if c:
                r = find_by_role(c, role_name)
                if r: return r
    except Exception:
        pass
    return None

fails = []
def check(label, got, want):
    ok = (got == want)
    print(f"  [{'PASS' if ok else 'FAIL'}] {label}: got={got!r} want={want!r}")
    if not ok: fails.append(label)

def check_true(label, cond, detail=""):
    print(f"  [{'PASS' if cond else 'FAIL'}] {label} {detail}")
    if not cond: fails.append(label)

app = find_app("Redactor")
if not app:
    print("FAIL: Redactor app not found on the a11y bus"); sys.exit(1)
print("Found app:", app.get_name(), "role:", app.get_role_name())

print("Tree:")
for d, role, name in walk(app):
    print("   " + "  "*d + f"{role}: {name!r}")

# --- the editor (multi-line text) ---
ed = find_by_role(app, "text")
check_true("editor node present (role 'text')", ed is not None)
if ed:
    check("editor name", ed.get_name(), "main.c")
    # Text interface
    cc = ed.get_character_count()
    check_true("character count > 0", cc > 0, f"(={cc})")
    caret = ed.get_caret_offset()
    check("caret offset (line 2, col 8)", caret, 25)
    # current line at the caret
    line = ed.get_string_at_offset(caret, Atspi.TextGranularity.LINE)
    check_true("current line text", line.content.rstrip("\n") == "    int count = 0;",
               f"(got {line.content!r})")
    # word at the caret
    word = ed.get_string_at_offset(caret, Atspi.TextGranularity.WORD)
    check("word at caret", word.content, "count")
    # move the caret by setting offset, then read the word there (word-move)
    # offset 4 on line 0 = start of "main"
    w0 = ed.get_string_at_offset(4, Atspi.TextGranularity.WORD)
    check("word at offset 4 (line 1)", w0.content, "main")

# --- the command palette button (no-mouse command access) ---
btn = find_by_role(app, "push button")
check_true("command palette button present", btn is not None)
if btn:
    check("button name", btn.get_name(), "Command Palette")

print()
if fails:
    print(f"RESULT: {len(fails)} FAILED: {fails}")
    sys.exit(1)
print("RESULT: ALL CHECKS PASSED")
sys.exit(0)
