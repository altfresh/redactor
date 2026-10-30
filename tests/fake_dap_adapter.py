# A small debug adapter for tests: DAP over stdio (Content-Length framing),
# offline. It "runs" the launched program as a list of lines: it stops on the
# first breakpoint set (or at line 1 without one), steps a line at a time,
# shows two frames, a scope and some variables (one with children), answers
# evaluate with the expression's length (refusing "fail"), and on continue prints a line of
# output and ends.
import json
import sys

seq = 0
program = ""
breakpoints = []
line = 1
launch_id = None


def send(msg):
    global seq
    seq += 1
    msg["seq"] = seq
    body = json.dumps(msg).encode()
    sys.stdout.buffer.write(b"Content-Length: %d\r\n\r\n" % len(body) + body)
    sys.stdout.buffer.flush()


def respond(req, body=None, success=True, message=None):
    msg = {"type": "response", "request_seq": req["seq"], "command": req["command"], "success": success}
    if body is not None:
        msg["body"] = body
    if message:
        msg["message"] = message
    send(msg)


def event(name, body=None):
    send({"type": "event", "event": name, "body": body or {}})


def stopped(reason):
    event("stopped", {"reason": reason, "threadId": 1, "allThreadsStopped": True})


def read():
    headers = {}
    while True:
        raw = sys.stdin.buffer.readline()
        if not raw:
            return None
        raw = raw.strip()
        if not raw:
            break
        k, v = raw.split(b":", 1)
        headers[k.strip().lower()] = v.strip()
    return json.loads(sys.stdin.buffer.read(int(headers[b"content-length"])))


while True:
    req = read()
    if req is None:
        break
    cmd, args = req.get("command"), req.get("arguments") or {}
    if cmd == "initialize":
        respond(req, {"supportsConfigurationDoneRequest": True, "supportsEvaluateForHovers": True})
        event("initialized")
    elif cmd == "launch":
        program = args.get("program", "")
        launch_id = req  # answered once configured, as real adapters do
    elif cmd == "setBreakpoints":
        breakpoints = sorted(bp["line"] for bp in args.get("breakpoints", []))
        respond(req, {"breakpoints": [{"verified": True, "line": l} for l in breakpoints]})
    elif cmd == "configurationDone":
        respond(req)
        if launch_id:
            respond(launch_id)
        event("process", {"name": program})
        line = breakpoints[0] if breakpoints else 1
        stopped("breakpoint" if breakpoints else "entry")
    elif cmd == "threads":
        respond(req, {"threads": [{"id": 1, "name": "main"}]})
    elif cmd == "stackTrace":
        respond(req, {"stackFrames": [
            {"id": 1, "name": "main", "source": {"path": program}, "line": line, "column": 1},
            {"id": 2, "name": "start", "source": {"path": program}, "line": 1, "column": 1}],
            "totalFrames": 2})
    elif cmd == "scopes":
        respond(req, {"scopes": [{"name": "Locals", "variablesReference": 100, "expensive": False}]})
    elif cmd == "variables":
        if args.get("variablesReference") == 100:
            respond(req, {"variables": [
                {"name": "count", "value": str(line * 10), "type": "int", "variablesReference": 0},
                {"name": "point", "value": "{x, y}", "type": "Point", "variablesReference": 101}]})
        else:
            respond(req, {"variables": [
                {"name": "x", "value": "1", "type": "int", "variablesReference": 0},
                {"name": "y", "value": "2", "type": "int", "variablesReference": 0}]})
    elif cmd in ("next", "stepIn", "stepOut"):
        respond(req)
        line += 1
        stopped("step")
    elif cmd == "pause":
        respond(req)
        stopped("pause")
    elif cmd == "continue":
        respond(req, {"allThreadsContinued": True})
        event("continued", {"threadId": 1})
        event("output", {"category": "stdout", "output": "program says hi\n"})
        event("exited", {"exitCode": 0})
        event("terminated")
    elif cmd == "evaluate" and args.get("expression") == "fail":
        respond(req, success=False, message="cannot evaluate: no such thing")
    elif cmd == "evaluate":
        respond(req, {"result": str(len(args.get("expression", ""))), "variablesReference": 0})
    elif cmd in ("disconnect", "terminate"):
        respond(req)
        break
    else:
        respond(req, success=False, message="not supported: %s" % cmd)
