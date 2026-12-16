# A small ACP agent for tests: newline-delimited JSON-RPC over stdio, offline.
# What it does depends on words in the prompt:
#   markdown  answers with headings, lists, code, a table, a quote and a link
#   ask to edit  asks permission to change "beta" and "delta" in <cwd>/notes.txt
#             (two hunks), writes it only if allowed, then says what it was told
#   change two lines  changes "beta" and "delta" in <cwd>/notes.txt in one edit,
#             reported in progress a moment before it writes (so the client
#             snapshots the file first)
#   make a new file  writes <cwd>/new.txt, reported the same way
#   format with a command  as a command (not an edit tool call), appends
#             "formatted" to <cwd>/notes.txt and <cwd>/other.txt and writes <cwd>/gen.txt
#   format after go  as "format with a command", but waits for .git/go in the
#             repository holding cwd first, then appends "formatted" to
#             <cwd>/notes.txt only
#   write through the editor  writes <cwd>/notes.txt with fs/write_text_file,
#             no edit tool call naming it, and ends once the editor answers
#   change two files  appends a line to <cwd>/notes.txt, then to <cwd>/other.txt,
#             one edit each, reported the same way
#   write first  changes "beta" and "delta" in <cwd>/notes.txt, writing before it
#             says the edit is under way (as a fast agent can)
#   create first  the same for a new <cwd>/new.txt
#   write first oddly  as "write first", with a diff that doesn't match the file
#   report first  the same change, said to be done a moment before it's written
#   two edits changes "delta", then "beta" in <cwd>/notes.txt: two edit tool calls
#   edit      changes "beta" in <cwd>/notes.txt, reporting it as an edit tool call
#   perm      asks permission to run a command, then says what it was told
#   long command  reports a finished six-line command
#   run       leaves a command, a subagent and a plan in progress, with no answer
#   fail      answers the prompt with a JSON-RPC error
#   crash soon  exits mid-turn after a moment (time to see the turn running)
#   crash     exits mid-turn
#   anything else is echoed back, with a "Linked: <uri>" line for each file
#   linked to the prompt and a "Noted: <note>" line for each note from the editor.
# The words are looked for in the user's text only, not in the editor's notes.
# It lists two sessions (an older "Fix the parser" one and its own) and takes
# changes to its options, except Effort, which it refuses.
# `--hang METHOD` (repeatable) never answers requests of METHOD, like a hung
# agent, for testing request timeouts.
import json
import os
import sys
import time

HANG = {sys.argv[i + 1] for i in range(1, len(sys.argv) - 1) if sys.argv[i] == "--hang"}

SESSION = f"s{os.getpid()}"
cwd = "."
waiting_prompt = None  # the prompt's id while a permission question is out
waiting_tool = "p1"    # the tool call the question is about
waiting_write = None   # (path, text) to write if allowed: an edit's question
PERMISSION_ID = 9001
calls = 0  # tool calls made, for ids that are new each turn

MARKDOWN = """# Plan

Some **bold** text, some *emphasis* and `inline code`.

- first point
- second point
  1. nested
  2. steps

```cpp
int main() { return 0; }
```

| name | count |
|------|-------|
| alpha | 1 |
| beta | 2 |

> a quoted line

See [the docs](https://example.com/docs)."""


# Three select options, as Claude Code offers (mode, model, effort).
CONFIG_OPTIONS = [
    {"id": "mode", "name": "Mode", "category": "mode", "type": "select", "currentValue": "default", "options": [
        {"value": "default", "name": "Always ask"}, {"value": "acceptEdits", "name": "Accept edits"}]},
    {"id": "model", "name": "Model", "category": "model", "type": "select", "currentValue": "big", "options": [
        {"value": "big", "name": "Big model (recommended)"}, {"value": "small", "name": "Small model"}]},
    {"id": "effort", "name": "Effort", "category": "effort", "type": "select", "currentValue": "high", "options": [
        {"value": "low", "name": "Low"}, {"value": "high", "name": "High"}]},
]


def send(msg):
    sys.stdout.write(json.dumps(msg) + "\n")
    sys.stdout.flush()


def update(u):
    send({"jsonrpc": "2.0", "method": "session/update", "params": {"sessionId": SESSION, "update": u}})


def say(text):
    update({"sessionUpdate": "agent_message_chunk", "content": {"type": "text", "text": text}})


def end_turn(mid):
    send({"jsonrpc": "2.0", "id": mid, "result": {"stopReason": "end_turn"}})


NOTE = "[Note from the editor] "


def texts_of(params):
    return [b.get("text", "") for b in params.get("prompt", []) if b.get("type") == "text"]


def text_of(params):
    """The user's words: the prompt's text without the editor's notes."""
    return "".join(t for t in texts_of(params) if not t.startswith(NOTE))


for line in sys.stdin:
    line = line.strip()
    if not line:
        continue
    msg = json.loads(line)
    method, mid, params = msg.get("method"), msg.get("id"), msg.get("params") or {}

    if method is None and mid == PERMISSION_ID:  # the client's answer to the permission question
        outcome = (msg.get("result") or {}).get("outcome") or {}
        answer = str(outcome.get("optionId", outcome.get("outcome", "none")))
        status = "completed"
        if waiting_write is not None:
            if answer == "allow":
                with open(waiting_write[0], "w") as f:
                    f.write(waiting_write[1])
            else:
                status = "failed"
        update({"sessionUpdate": "tool_call_update", "toolCallId": waiting_tool, "status": status})
        say("Permission: " + answer)
        end_turn(waiting_prompt)
        waiting_prompt, waiting_tool, waiting_write = None, "p1", None
        continue

    if method in HANG:
        continue
    if method == "initialize":
        send({"jsonrpc": "2.0", "id": mid, "result": {
            "protocolVersion": 1,
            "agentCapabilities": {"loadSession": True, "promptCapabilities": {"image": True},
                                  "sessionCapabilities": {"list": {}}},
            "authMethods": []}})
    elif method == "session/new":
        cwd = params.get("cwd", ".")
        send({"jsonrpc": "2.0", "id": mid, "result": {"sessionId": SESSION, "configOptions": CONFIG_OPTIONS}})
        update({"sessionUpdate": "available_commands_update", "availableCommands": [
            {"name": "compact", "description": "Summarize the context"},
            {"name": "clear", "description": "Start over"}]})
    elif method == "session/list":
        send({"jsonrpc": "2.0", "id": mid, "result": {"sessions": [
            {"sessionId": "older1", "title": "Fix the parser", "updatedAt": "2026-12-01T10:00:00Z"},
            {"sessionId": SESSION, "title": "This one"}]}})
    elif method == "session/set_config_option":
        option = next((o for o in CONFIG_OPTIONS if o["id"] == params.get("configId")), None)
        if option is None or option["id"] == "effort":
            send({"jsonrpc": "2.0", "id": mid, "error": {"code": -32000, "message": "Effort is fixed for this model"}})
        else:
            option["currentValue"] = params.get("value")
            send({"jsonrpc": "2.0", "id": mid, "result": {"configOptions": CONFIG_OPTIONS}})
    elif method == "session/load":
        SESSION = params.get("sessionId", SESSION)
        update({"sessionUpdate": "user_message_chunk", "content": {"type": "text", "text": "earlier question"}})
        say("earlier answer")
        send({"jsonrpc": "2.0", "id": mid, "result": {}})
    elif method == "session/prompt":
        text = text_of(params)
        if "markdown" in text:
            say(MARKDOWN)
            end_turn(mid)
        elif "write through the editor" in text:
            # Writes notes.txt with fs/write_text_file, as an agent can
            # without an edit tool call naming the file, and waits for the
            # editor's answer before ending the turn.
            path = os.path.join(cwd, "notes.txt")
            send({"jsonrpc": "2.0", "id": "w1", "method": "fs/write_text_file",
                  "params": {"sessionId": SESSION, "path": path, "content": "alpha\nby the agent\n"}})
            while True:
                reply = sys.stdin.readline()
                if not reply:
                    sys.exit(0)  # the editor went away
                if json.loads(reply).get("id") == "w1":
                    break  # (nothing else is sent while it waits in these tests)
            say("Wrote notes.txt.")
            end_turn(mid)
        elif "format after go" in text:
            # Runs a formatter once the test has saved its own changes: it
            # signals by making .git/go (which git status doesn't list).
            update({"sessionUpdate": "tool_call", "toolCallId": "x2", "title": "make format",
                    "kind": "execute", "status": "in_progress", "rawInput": {"command": "make format"}})
            top = os.path.abspath(cwd)  # the repository's, cwd maybe a subfolder
            while not os.path.isdir(os.path.join(top, ".git")) and os.path.dirname(top) != top:
                top = os.path.dirname(top)
            go = os.path.join(top, ".git", "go")
            for _ in range(200):
                if os.path.exists(go):
                    break
                time.sleep(0.05)
            with open(os.path.join(cwd, "notes.txt"), "a") as f:
                f.write("formatted\n")
            update({"sessionUpdate": "tool_call_update", "toolCallId": "x2", "status": "completed"})
            say("Formatted.")
            end_turn(mid)
        elif "format with a command" in text:
            update({"sessionUpdate": "tool_call", "toolCallId": "x1", "title": "make format",
                    "kind": "execute", "status": "in_progress", "rawInput": {"command": "make format"}})
            for name in ("notes.txt", "other.txt"):
                with open(os.path.join(cwd, name), "a") as f:
                    f.write("formatted\n")
            with open(os.path.join(cwd, "gen.txt"), "w") as f:
                f.write("generated\n")
            update({"sessionUpdate": "tool_call_update", "toolCallId": "x1", "status": "completed"})
            say("Formatted.")
            end_turn(mid)
        elif "change two files" in text:
            for name in ("notes.txt", "other.txt"):
                path = os.path.join(cwd, name)
                old = open(path).read()
                new = old + "added\n"
                calls += 1
                tid = "w%d" % calls
                update({"sessionUpdate": "tool_call", "toolCallId": tid, "title": "Edit " + name,
                        "kind": "edit", "status": "in_progress", "locations": [{"path": path}]})
                time.sleep(0.3)
                with open(path, "w") as f:
                    f.write(new)
                update({"sessionUpdate": "tool_call_update", "toolCallId": tid, "status": "completed",
                        "content": [{"type": "diff", "path": path, "oldText": old, "newText": new}]})
            say("Changed both.")
            end_turn(mid)
        elif "change two lines" in text or "make a new file" in text:
            if "change two lines" in text:
                path = os.path.join(cwd, "notes.txt")
                old = open(path).read()
                new = old.replace("beta", "beta, edited").replace("delta", "delta, edited")
            else:
                path, old, new = os.path.join(cwd, "new.txt"), "", "fresh\nlines\n"
            calls += 1
            tid = "w%d" % calls
            update({"sessionUpdate": "tool_call", "toolCallId": tid, "title": "Edit " + os.path.basename(path),
                    "kind": "edit", "status": "in_progress", "locations": [{"path": path}]})
            time.sleep(0.3)  # the client snapshots the file now, before it changes
            with open(path, "w") as f:
                f.write(new)
            update({"sessionUpdate": "tool_call_update", "toolCallId": tid, "status": "completed",
                    "content": [{"type": "diff", "path": path, "oldText": old, "newText": new}]})
            say("Changed " + os.path.basename(path) + ".")
            end_turn(mid)
        elif "write first" in text or "create first" in text:
            if "create first" in text:
                path = os.path.join(cwd, "new.txt")
                old, new, diffs = "", "fresh\n", [("", "fresh\n")]
            else:
                path = os.path.join(cwd, "notes.txt")
                old = open(path).read()
                new = old.replace("beta", "beta, edited").replace("delta", "delta, edited")
                diffs = [("beta", "beta, edited"), ("delta", "delta, edited")]
                if "oddly" in text:
                    diffs = [("zeta", "something else")]  # neither before nor after
            with open(path, "w") as f:
                f.write(new)
            update({"sessionUpdate": "tool_call", "toolCallId": "f1", "title": "Edit " + os.path.basename(path),
                    "kind": "edit", "status": "in_progress", "locations": [{"path": path}]})
            update({"sessionUpdate": "tool_call_update", "toolCallId": "f1", "status": "completed",
                    "content": [{"type": "diff", "path": path, "oldText": o or None, "newText": n}
                                for o, n in diffs]})
            say("Wrote " + os.path.basename(path) + ".")
            end_turn(mid)
        elif "report first" in text:
            path = os.path.join(cwd, "notes.txt")
            old = open(path).read()
            update({"sessionUpdate": "tool_call", "toolCallId": "g1", "title": "Edit notes.txt",
                    "kind": "edit", "status": "in_progress", "locations": [{"path": path}]})
            time.sleep(0.3)
            update({"sessionUpdate": "tool_call_update", "toolCallId": "g1", "status": "completed",
                    "content": [{"type": "diff", "path": path, "oldText": "beta", "newText": "beta, edited"}]})
            time.sleep(0.3)
            with open(path, "w") as f:
                f.write(old.replace("beta", "beta, edited"))
            end_turn(mid)
        elif "ask to edit" in text:
            path = os.path.join(cwd, "notes.txt")
            old = open(path).read()
            new = old.replace("beta", "beta, edited").replace("delta", "delta, edited")
            waiting_prompt, waiting_tool, waiting_write = mid, "r1", (path, new)
            tool = {"toolCallId": "r1", "title": "Edit notes.txt", "kind": "edit", "status": "pending",
                    "content": [{"type": "diff", "path": path, "oldText": old, "newText": new}]}
            update(dict(tool, sessionUpdate="tool_call"))
            send({"jsonrpc": "2.0", "id": PERMISSION_ID, "method": "session/request_permission", "params": {
                "sessionId": SESSION, "toolCall": tool, "options": [
                    {"optionId": "allow", "name": "Allow", "kind": "allow_once"},
                    {"optionId": "reject", "name": "Reject", "kind": "reject_once"}]}})
        elif "two edits" in text:
            # Two edits of notes.txt in one turn: "delta" (line 4) first, then
            # "beta" (line 2), which also adds a line above the first edit.
            path = os.path.join(cwd, "notes.txt")
            for tid, find, repl in (("t1", "delta", "delta, edited"), ("t2", "beta", "beta, edited\nbeta again")):
                old = open(path).read()
                new = old.replace(find, repl)
                with open(path, "w") as f:
                    f.write(new)
                update({"sessionUpdate": "tool_call", "toolCallId": tid, "title": "Edit notes.txt",
                        "kind": "edit", "status": "completed",
                        "content": [{"type": "diff", "path": path, "oldText": old, "newText": new}]})
            say("Edited notes.txt twice.")
            end_turn(mid)
        elif "edit" in text:
            path = os.path.join(cwd, "notes.txt")
            old = open(path).read()
            new = old.replace("beta", "beta, edited")
            update({"sessionUpdate": "tool_call", "toolCallId": "e1", "title": "Edit notes.txt",
                    "kind": "edit", "status": "in_progress", "locations": [{"path": path, "line": 2}]})
            with open(path, "w") as f:
                f.write(new)
            update({"sessionUpdate": "tool_call_update", "toolCallId": "e1", "status": "completed",
                    "content": [{"type": "diff", "path": path, "oldText": old, "newText": new}]})
            say("Edited notes.txt.")
            end_turn(mid)
        elif "perm" in text:
            waiting_prompt = mid
            tool = {"toolCallId": "p1", "title": "Run make", "kind": "execute", "status": "pending",
                    "rawInput": {"command": "make"}}
            update(dict(tool, sessionUpdate="tool_call"))
            send({"jsonrpc": "2.0", "id": PERMISSION_ID, "method": "session/request_permission", "params": {
                "sessionId": SESSION, "toolCall": tool, "options": [
                    {"optionId": "allow", "name": "Allow", "kind": "allow_once"},
                    {"optionId": "reject", "name": "Reject", "kind": "reject_once"}]}})
        elif "long command" in text:
            command = "\n".join("echo step %d of a long script that goes on" % i for i in range(1, 7))
            update({"sessionUpdate": "tool_call", "toolCallId": "long1", "title": command,
                    "kind": "execute", "status": "completed", "rawInput": {"command": command}})
            say("Ran it.")
            end_turn(mid)
        elif "run" in text:
            update({"sessionUpdate": "tool_call", "toolCallId": "cmd1", "title": "Run long tests",
                    "kind": "execute", "status": "in_progress", "rawInput": {"command": "sleep 600"}})
            update({"sessionUpdate": "tool_call", "toolCallId": "sub1", "title": "Explore subagent",
                    "kind": "think", "status": "in_progress"})
            update({"sessionUpdate": "plan", "entries": [
                {"content": "Run the tests", "priority": "high", "status": "in_progress"},
                {"content": "Fix failures", "priority": "medium", "status": "pending"}]})
        elif "fail" in text:
            send({"jsonrpc": "2.0", "id": mid, "error": {"code": -32000, "message": "Overloaded, try later"}})
        elif "crash soon" in text:
            say("Crashing soon.")
            time.sleep(0.3)
            os._exit(3)
        elif "crash" in text:
            say("Crashing now.")
            os._exit(3)
        else:
            links = [b["uri"] for b in params.get("prompt", []) if b.get("type") == "resource_link"]
            notes = [t[len(NOTE):] for t in texts_of(params) if t.startswith(NOTE)]
            say("Echo: " + text + "".join("\nLinked: " + uri for uri in links) +
                "".join("\nNoted: " + note for note in notes))
            end_turn(mid)
    elif method == "session/cancel":
        if waiting_prompt is not None:
            send({"jsonrpc": "2.0", "id": waiting_prompt, "result": {"stopReason": "cancelled"}})
            waiting_prompt, waiting_tool, waiting_write = None, "p1", None
    elif mid is not None:
        send({"jsonrpc": "2.0", "id": mid, "error": {"code": -32601, "message": "not supported"}})
