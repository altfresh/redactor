#!/usr/bin/python3.12 -I
# Prove an AT "activate" (AT-SPI DoAction) actually runs the app's command:
# invoke "Toggle Terminal" and watch the accessibility tree change.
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

def count_nodes(n):
    c = 1
    try:
        for i in range(n.get_child_count()):
            ch = n.get_child_at_index(i)
            if ch: c += count_nodes(ch)
    except Exception: pass
    return c

def find_named_button(n, name):
    try:
        if n.get_role_name() == "push button" and n.get_name() == name: return n
        for i in range(n.get_child_count()):
            ch = n.get_child_at_index(i)
            if ch:
                r = find_named_button(ch, name)
                if r: return r
    except Exception: pass
    return None

app = find_app("Redactor")
if not app:
    print("FAIL: app not found"); sys.exit(1)

btn = find_named_button(app, "Toggle Terminal")
if not btn:
    print("FAIL: 'Toggle Terminal' button not found"); sys.exit(1)

# Action interface: it should advertise an action and let us invoke it.
nactions = btn.get_n_actions()
print(f"'Toggle Terminal' advertises {nactions} action(s); name[0]={btn.get_action_name(0)!r}")

before = count_nodes(app)
print("tree nodes before invoke:", before)

ok = btn.do_action(0)   # <-- AT activates the button
print("do_action returned:", ok)

# let a few frames pass so the command runs and the tree rebuilds
time.sleep(1.0)
after = count_nodes(app)
print("tree nodes after invoke:", after)

changed = after != before
print()
if nactions >= 1 and changed:
    print(f"RESULT: PASS — AT activate ran the command (tree {before} -> {after})")
    sys.exit(0)
print(f"RESULT: FAIL — nactions={nactions} changed={changed}")
sys.exit(1)
