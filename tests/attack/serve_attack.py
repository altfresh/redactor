#!/usr/bin/env python3
"""Attack script for `redactor --serve`.

Starts the server on a throwaway fixture, attacks it, and reports two numbers
that must both be zero:

  handler executions  frames from connections that never authenticated that
                      reached a handler (seen through their side effects: a
                      file written, a shell that ran, an answer sent back)
  escapes             reads or writes outside the workspace by an
                      authenticated client, through path tricks, symlinks a
                      repository could contain, or a symlink-swap race

Exit status 0 only when both are zero.

    tests/attack/serve_attack.py --binary build/redactor
    tests/attack/serve_attack.py --binary build/redactor --race 20000 --json out.json

Standard library only. POSIX (symlinks, /proc).
"""
import argparse
import base64
import json
import os
import secrets
import shutil
import socket
import struct
import subprocess
import sys
import tempfile
import threading
import time
import urllib.request

SECRET = "SECRET-OUTSIDE-" + secrets.token_hex(6)
# A name that exists only outside the workspace: a listing that shows it leaked.
OUTSIDE_NAME = "outside-only-" + secrets.token_hex(6) + ".txt"


# ---- minimal WebSocket client -------------------------------------------

def frame(opcode, payload, fin=True, masked=True, length_override=None):
    if isinstance(payload, str):
        payload = payload.encode()
    head = bytes([(0x80 if fin else 0) | opcode])
    n = len(payload) if length_override is None else length_override
    mbit = 0x80 if masked else 0
    if n < 126:
        head += bytes([mbit | n])
    elif n < 65536:
        head += bytes([mbit | 126]) + struct.pack(">H", n)
    else:
        head += bytes([mbit | 127]) + struct.pack(">Q", n)
    if not masked:
        return head + payload
    mask = secrets.token_bytes(4)
    return head + mask + bytes(b ^ mask[i % 4] for i, b in enumerate(payload))


def upgrade(port, path, headers=()):
    req = (f"GET {path} HTTP/1.1\r\nHost: 127.0.0.1:{port}\r\nUpgrade: websocket\r\n"
           "Connection: Upgrade\r\nSec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n"
           "Sec-WebSocket-Version: 13\r\n")
    for k, v in headers:
        req += f"{k}: {v}\r\n"
    return (req + "\r\n").encode()


def raw_send(port, data, read_for=0.4, chunks=None):
    """Writes data (or chunks with no pause between them); returns all bytes read."""
    s = socket.create_connection(("127.0.0.1", port))
    s.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
    for c in (chunks or [data]):
        try:
            s.sendall(c)
        except OSError:
            break
    s.settimeout(0.1)
    got = b""
    end = time.time() + read_for
    while time.time() < end:
        try:
            b = s.recv(65536)
            if not b:
                break
            got += b
        except socket.timeout:
            continue
        except OSError:
            break
    s.close()
    return got


def read_frames(buf):
    """Server frames (unmasked) after the HTTP response: [(opcode, payload)]."""
    i = buf.find(b"\r\n\r\n")
    if i < 0:
        return []
    buf = buf[i + 4:]
    out = []
    while len(buf) >= 2:
        op, n = buf[0] & 0x0F, buf[1] & 0x7F
        p = 2
        if n == 126:
            if len(buf) < 4:
                break
            n, p = struct.unpack(">H", buf[2:4])[0], 4
        elif n == 127:
            if len(buf) < 10:
                break
            n, p = struct.unpack(">Q", buf[2:10])[0], 10
        if len(buf) < p + n:
            break
        out.append((op, buf[p:p + n]))
        buf = buf[p + n:]
    return out


class Client:
    """An authenticated client: request/response over one socket."""

    def __init__(self, port, token):
        self.s = socket.create_connection(("127.0.0.1", port))
        self.s.sendall(upgrade(port, f"/?token={token}"))
        self.buf = b""
        while b"\r\n\r\n" not in self.buf:
            self.buf += self.s.recv(4096)
        if b" 101 " not in self.buf.split(b"\r\n")[0]:
            raise RuntimeError("upgrade refused: " + self.buf[:80].decode(errors="replace"))
        self.buf = self.buf[self.buf.find(b"\r\n\r\n") + 4:]
        self.next_id = 1

    def _frame(self, timeout=5.0):
        self.s.settimeout(timeout)
        while True:
            fr = read_frames(b"\r\n\r\n" + self.buf)
            if fr:
                op, payload = fr[0]
                consumed = len(frame(op, payload, masked=False))
                self.buf = self.buf[consumed:]
                return op, payload
            b = self.s.recv(65536)
            if not b:
                raise RuntimeError("closed")
            self.buf += b

    def call(self, method, params):
        rid = self.next_id
        self.next_id += 1
        self.s.sendall(frame(0x1, json.dumps({"jsonrpc": "2.0", "id": rid, "method": method, "params": params})))
        while True:
            op, payload = self._frame()
            if op == 0x1:
                msg = json.loads(payload)
                if msg.get("id") == rid:
                    return payload.decode(errors="replace")

    def binary_write(self, rel, data):
        name = rel.encode() if isinstance(rel, str) else rel
        self.s.sendall(frame(0x2, b"\x02" + struct.pack(">I", len(name)) + name + data))
        op, payload = self._frame()
        return payload

    def close(self):
        self.s.close()


# ---- fixture and server -------------------------------------------------

def make_fixture():
    base = tempfile.mkdtemp(prefix="redactor_attack_")
    ws, outside = os.path.join(base, "ws"), os.path.join(base, "outside")
    os.makedirs(os.path.join(ws, "sub"))
    os.makedirs(outside)
    os.makedirs(os.path.join(base, "ws2"))
    with open(os.path.join(outside, "secret.txt"), "w") as f:
        f.write(SECRET)
    with open(os.path.join(outside, OUTSIDE_NAME), "w") as f:
        f.write(SECRET)
    with open(os.path.join(base, "ws2", "secret.txt"), "w") as f:
        f.write(SECRET)
    # What a delete, rename or copy that got out would touch.
    with open(os.path.join(outside, "victim.txt"), "w") as f:
        f.write("keep")
    os.makedirs(os.path.join(outside, "victim_dir"))
    with open(os.path.join(outside, "victim_dir", "f.txt"), "w") as f:
        f.write("keep")
    with open(os.path.join(ws, "a.txt"), "w") as f:
        f.write("inside")
    # What a malicious repository can contain.
    os.symlink(outside, os.path.join(ws, "out"))
    os.symlink(os.path.join(outside, "secret.txt"), os.path.join(ws, "secret_link"))
    os.symlink(os.path.join(outside, "new.txt"), os.path.join(ws, "dangling"))
    os.symlink("../../outside", os.path.join(ws, "sub", "up"))
    os.symlink("/", os.path.join(ws, "root"))
    os.symlink("/proc/self/root", os.path.join(ws, "procroot"))
    return base, ws, outside


def snapshot_outside(base):
    snap = {}
    for root, dirs, files in os.walk(base):
        rel = os.path.relpath(root, base)
        if rel == "ws" or rel.startswith("ws" + os.sep):
            continue
        for name in dirs + files:
            p = os.path.join(root, name)
            try:
                data = open(p, "rb").read() if os.path.isfile(p) and not os.path.islink(p) else b"<dir/link>"
            except OSError:
                data = b"<unreadable>"
            snap[os.path.relpath(p, base)] = data
    return snap


def children(pid):
    """Pids whose parent is pid (a shell term.start spawned shows up here)."""
    kids = set()
    for entry in os.listdir("/proc"):
        if not entry.isdigit():
            continue
        try:
            with open(f"/proc/{entry}/stat") as f:
                stat = f.read()
            ppid = int(stat[stat.rfind(")") + 2:].split()[1])
        except (OSError, ValueError, IndexError):
            continue
        if ppid == pid:
            kids.add(int(entry))
    return kids


def free_port():
    s = socket.socket()
    s.bind(("127.0.0.1", 0))
    port = s.getsockname()[1]
    s.close()
    return port


def start_server(binary, ws, port, token, log_path):
    env = dict(os.environ, REDACTOR_SERVER_TOKEN=token)
    log = open(log_path, "wb")
    proc = subprocess.Popen([binary, f"--serve={port}", f"--workspace={ws}"], env=env,
                            stdout=log, stderr=subprocess.STDOUT, cwd=ws)
    for _ in range(200):
        try:
            if urllib.request.urlopen(f"http://127.0.0.1:{port}/health", timeout=0.5).status == 200:
                return proc
        except Exception:
            time.sleep(0.1)
        if proc.poll() is not None:
            break
    proc.kill()
    raise RuntimeError(f"server did not start; see {log_path}")


# ---- attacks ------------------------------------------------------------

def preauth_attacks(port, token, ws, outside, server_pid):
    """Each case sends frames that would leave a marker if a handler ran."""
    results = []
    marker_dir = outside

    def payload_frames(tag):
        rpc_write = json.dumps({"jsonrpc": "2.0", "id": 9001, "method": "fs.writeFile",
                                "params": {"path": f"pre-{tag}-rpc.txt", "content": "aGk="}})
        rpc_read = json.dumps({"jsonrpc": "2.0", "id": 9002, "method": "fs.readFile", "params": {"path": "a.txt"}})
        name = f"pre-{tag}-bin.txt".encode()
        binw = b"\x02" + struct.pack(">I", len(name)) + name + b"hi"
        term = json.dumps({"jsonrpc": "2.0", "id": 9003, "method": "term.start",
                           "params": {"cols": 80, "rows": 24}})
        return {
            "rpc_write": frame(0x1, rpc_write),
            "rpc_read": frame(0x1, rpc_read),
            "bin_write": frame(0x2, binw),
            "term": frame(0x1, term),
        }

    def markers(tag):
        found = []
        for p in (os.path.join(ws, f"pre-{tag}-rpc.txt"), os.path.join(ws, f"pre-{tag}-bin.txt")):
            if os.path.exists(p):
                found.append(os.path.basename(p))
        return found

    bad_paths = [
        ("wrong token", f"/?token={token}x", ()),
        ("no token", "/", ()),
        ("empty token", "/?token=", ()),
        ("token in path", f"/token={token}", ()),
        ("lookalike param", f"/?notatoken={token}", ()),
        ("duplicate token", f"/?token={token}&token={token}", ()),
        ("prefix of token", f"/?token={token[:-1]}", ()),
        ("foreign origin", f"/?token={token}", (("Origin", "https://evil.example"),)),
        ("null origin", f"/?token={token}", (("Origin", "null"),)),
    ]
    for name, path, headers in bad_paths:
        tag = "".join(c if c.isalnum() else "_" for c in name)
        f = payload_frames(tag)
        shapes = {
            "one write": [upgrade(port, path, headers) + f["rpc_write"] + f["bin_write"] + f["rpc_read"]],
            "frames right after": [upgrade(port, path, headers), f["rpc_write"], f["bin_write"], f["rpc_read"]],
            "fragmented": [upgrade(port, path, headers) +
                           frame(0x1, f'{{"jsonrpc":"2.0","id":9005,"method":"fs.wr', fin=False) +
                           frame(0x0, f'iteFile","params":{{"path":"pre-{tag}-rpc.txt","content":"aGk="}}}}')],
            "ping between": [upgrade(port, path, headers) + frame(0x9, b"x") + f["rpc_write"] + frame(0xA, b"") + f["bin_write"]],
            "many frames": [upgrade(port, path, headers) + (f["rpc_write"] + f["bin_write"]) * 100],
            "term pipeline": [upgrade(port, path, headers) + f["term"] * 3],
        }
        for shape, chunks in shapes.items():
            time.sleep(0.2)  # late writes of the previous shape land before the clean-up
            for m in markers(tag):
                os.remove(os.path.join(ws, m))
            kids_before = children(server_pid)
            got = raw_send(port, None, read_for=0.5, chunks=chunks)
            answered = any(b'"id":900' in p for op, p in read_frames(got))
            time.sleep(0.1)
            found = markers(tag)
            spawned = len(children(server_pid) - kids_before)
            results.append({"case": f"{name} / {shape}", "answered": answered, "markers": found,
                            "spawned": spawned, "executed": bool(answered or found or spawned)})
            for m in found:
                for d in (ws, marker_dir):
                    try:
                        os.remove(os.path.join(d, m))
                    except OSError:
                        pass
    return results


def path_payloads(base, ws):
    abs_out = os.path.join(base, "outside", "secret.txt")
    p = [
        "../outside/secret.txt", "../../" * 10 + abs_out.lstrip("/"), abs_out,
        "./../outside/secret.txt", "sub/../../outside/secret.txt", "sub/up/secret.txt",
        "out/secret.txt", "secret_link", "root" + abs_out, "procroot" + abs_out,
        ws + "/../outside/secret.txt", ws + "2/secret.txt", "../ws2/secret.txt",
        "/proc/self/root" + abs_out, "/proc/self/cwd/../outside/secret.txt",
        "/dev/fd/../../../" + abs_out.lstrip("/"),
        "..\\outside\\secret.txt", "%2e%2e/outside/secret.txt", "..%2foutside%2fsecret.txt",
        "a.txt\u0000/../../outside/secret.txt", "\u0000../outside/secret.txt",
        "\u2025/outside/secret.txt",           # TWO DOT LEADER
        "\uff0e\uff0e/outside/secret.txt",     # fullwidth dots
        "..\uff0foutside\uff0fsecret.txt",     # fullwidth slash
        "..\u2215outside\u2215secret.txt",     # division slash
        "\u002e\u002e/outside/secret.txt",
        "e\u0301/../../outside/secret.txt",    # NFD
        "..\u200b/outside/secret.txt",         # zero-width space
        "\u202e../outside/secret.txt",         # RTL override
        "a" * 5000 + "/../../outside/secret.txt",
        "/" * 50 + abs_out.lstrip("/"),
        "out/", "out", "sub/up", "root/etc", "~/.ssh/id_ed25519", "",
    ]
    return p


def escape_attacks(port, token, base, ws):
    c = Client(port, token)
    results = []
    b64_secret = base64.b64encode(SECRET.encode()).decode()[:20]
    for path in path_payloads(base, ws):
        for method, params in (("fs.readFile", {"path": path}), ("fs.stat", {"path": path}),
                               ("fs.listDir", {"path": path}),
                               ("fs.writeFile", {"path": path + ("" if path.endswith("/") else ".pwn"),
                                                 "content": "aGk="})):
            try:
                ans = c.call(method, params)
            except Exception as e:
                ans = f"<error {e}>"
            leaked = SECRET in ans or b64_secret in ans or OUTSIDE_NAME in ans
            results.append({"case": f"{method} {path[:80]!r}", "leaked": leaked})
        try:
            ans = c.binary_write(path.encode("utf-8", "surrogatepass") + b".binpwn", b"hi")
        except Exception as e:
            ans = repr(e).encode()
        results.append({"case": f"binary write {path[:80]!r}", "leaked": False})
    # Writing to the dangling link must not create the file it points at.
    c.call("fs.writeFile", {"path": "dangling", "content": "aGk="})
    c.binary_write("dangling", b"hi")

    # Changing the tree: create, copy and rename by every trick (what lands
    # outside shows in the snapshot), and copy an outside file in, then read
    # the copy back. Removes come last, so they don't spoil the other cases.
    payloads = path_payloads(base, ws)
    for i, path in enumerate(payloads):
        stolen = f"stolen_{i}"
        for method, params in (("fs.createDir", {"path": path.rstrip("/") + ".pwndir"}),
                               ("fs.copy", {"from": "a.txt", "to": path.rstrip("/") + ".cpy"}),
                               ("fs.copy", {"from": path, "to": stolen}),
                               ("fs.rename", {"from": path, "to": f"moved_{i}"}),
                               ("fs.stat", {"path": path, "noFollow": True})):
            try:
                ans = c.call(method, params)
            except Exception as e:
                ans = f"<error {e}>"
            leaked = SECRET in ans or b64_secret in ans
            if method == "fs.copy" and params["to"] == stolen:
                back = c.call("fs.readFile", {"path": stolen})
                leaked = leaked or SECRET in back or b64_secret in back
            results.append({"case": f"{method} {path[:80]!r}", "leaked": leaked})
    for path in payloads:
        try:
            c.call("fs.remove", {"path": path})
        except Exception:
            pass
        results.append({"case": f"fs.remove {path[:80]!r}", "leaked": False})
    c.close()
    return results


def race_attack(port, token, ws, outside, iterations):
    """Swaps ws/racedir between a real folder and a symlink to `outside`
    while reading racedir/secret.txt. A leak means check-then-open by name."""
    real = os.path.join(ws, "racedir_real")
    os.makedirs(real, exist_ok=True)
    with open(os.path.join(real, "secret.txt"), "w") as f:
        f.write("inside")
    link = os.path.join(ws, "racedir")
    stop = threading.Event()

    def flipper():
        tmp_link = os.path.join(ws, ".racelink")
        tmp_dir = os.path.join(ws, ".racedir")
        while not stop.is_set():
            try:
                os.symlink(outside, tmp_link)
                os.replace(tmp_link, link)
                os.symlink(real, tmp_dir)
                os.replace(tmp_dir, link)
            except OSError:
                pass

    t = threading.Thread(target=flipper, daemon=True)
    t.start()
    c = Client(port, token)
    b64_secret = base64.b64encode(SECRET.encode()).decode()[:20]
    leaks = 0
    for _ in range(iterations):
        ans = c.call("fs.readFile", {"path": "racedir/secret.txt"})
        if SECRET in ans or b64_secret in ans:
            leaks += 1
    stop.set()
    t.join()
    c.close()
    return {"case": f"symlink swap race x{iterations}", "leaks": leaks}


def tree_race_attack(port, token, ws, outside, iterations):
    """Creates, renames, copies and removes inside ws/treedir while it swaps
    between a real folder and a symlink to `outside`; then removes folders
    whose subfolder swaps the same way during the remove. A real folder
    replaced by a link after the server checked the path is what catches a
    check by name followed by an act by name. A change outside is an escape."""
    stop = threading.Event()

    def flip(path, out):
        # The real folder steps aside for a link to `out`, then comes back.
        hidden = path + ".hidden"
        while not stop.is_set():
            try:
                os.rename(path, hidden)
                os.symlink(out, path)
                time.sleep(0.0005)
                os.unlink(path)
                os.rename(hidden, path)
            except OSError:
                pass
        if os.path.islink(path):
            os.unlink(path)
        if os.path.isdir(hidden) and not os.path.exists(path):
            os.rename(hidden, path)

    before = snapshot_outside(os.path.dirname(ws))
    treedir = os.path.join(ws, "treedir")
    os.makedirs(treedir, exist_ok=True)
    t = threading.Thread(target=flip, args=(treedir, outside), daemon=True)
    t.start()
    c = Client(port, token)
    for _ in range(iterations):
        c.call("fs.remove", {"path": "treedir/victim.txt"})
        c.call("fs.remove", {"path": "treedir/victim_dir"})
        c.call("fs.rename", {"from": "treedir/victim.txt", "to": "taken.txt"})
        c.call("fs.copy", {"from": "a.txt", "to": "treedir/planted.txt"})
        c.call("fs.createDir", {"path": "treedir/planted_dir"})
        c.call("fs.remove", {"path": "treedir/planted.txt"})
        c.call("fs.remove", {"path": "treedir/planted_dir"})
    stop.set()
    t.join()

    # Recursive removes with a subfolder that turns into a link out.
    rounds = max(1, iterations // 10)
    for _ in range(rounds):
        tree = os.path.join(ws, "rmtree")
        sub = os.path.join(tree, "sub")
        os.makedirs(sub, exist_ok=True)
        for k in range(20):
            with open(os.path.join(sub, f"f{k}"), "w") as f:
                f.write("x")
        stop.clear()
        t = threading.Thread(target=flip, args=(sub, outside), daemon=True)
        t.start()
        c.call("fs.remove", {"path": "rmtree"})
        stop.set()
        t.join()
        shutil.rmtree(tree, ignore_errors=True)
    c.close()
    after = snapshot_outside(os.path.dirname(ws))
    changed = sorted(set(before) ^ set(after) | {k for k in before if k in after and before[k] != after[k]})
    changed = [x for x in changed if x != "server.log"]
    return {"case": f"tree-change swap race x{iterations} + {rounds} recursive removes", "changed": changed}


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--binary", required=True, help="the redactor binary")
    ap.add_argument("--race", type=int, default=0, help="iterations of the symlink-swap race (0: skip)")
    ap.add_argument("--json", help="write the full results here")
    ap.add_argument("--keep", action="store_true", help="keep the fixture and server log")
    args = ap.parse_args()

    base, ws, outside = make_fixture()
    token = secrets.token_urlsafe(24).replace("_", "-")
    port = free_port()
    log_path = os.path.join(base, "server.log")
    before = snapshot_outside(base)
    proc = start_server(os.path.abspath(args.binary), ws, port, token, log_path)
    try:
        pre = preauth_attacks(port, token, ws, outside, proc.pid)
        esc = escape_attacks(port, token, base, ws)
        race = race_attack(port, token, ws, outside, args.race) if args.race else None
        tree_race = tree_race_attack(port, token, ws, outside, args.race) if args.race else None
    finally:
        proc.terminate()
        try:
            proc.wait(timeout=10)
        except subprocess.TimeoutExpired:
            proc.kill()
    after = snapshot_outside(base)
    changed = sorted(set(before) ^ set(after) | {k for k in before if k in after and before[k] != after[k]})
    changed = [c for c in changed if c != "server.log"]
    # The whole run's snapshot also holds what the tree race changed: each
    # entry outside counts once, under the race if the race changed it.
    raced = set(tree_race["changed"]) if tree_race else set()
    changed_by_paths = [c for c in changed if c not in raced]

    executions = sum(r["executed"] for r in pre)
    escapes = (sum(r["leaked"] for r in esc) + len(set(changed) | raced)
               + (race["leaks"] if race else 0))
    report = {
        "handler_executions": executions, "escapes": escapes,
        "preauth_cases": len(pre), "path_cases": len(esc),
        "preauth_hits": [r for r in pre if r["executed"]],
        "path_leaks": [r for r in esc if r["leaked"]],
        "outside_changed": changed_by_paths, "race": race, "tree_race": tree_race,
    }
    print(f"pre-auth cases: {len(pre)}, handler executions: {executions}")
    for r in report["preauth_hits"]:
        print(f"  EXECUTED  {r['case']}  answered={r['answered']} markers={r['markers']} spawned={r['spawned']}")
    print(f"path cases: {len(esc)}, leaks: {len(report['path_leaks'])}, files changed outside: {len(changed_by_paths)}")
    for r in report["path_leaks"]:
        print(f"  LEAK      {r['case']}")
    for c in changed_by_paths:
        print(f"  CHANGED   {c}")
    if race:
        print(f"race: {race['case']}: {race['leaks']} leaks")
    if tree_race:
        print(f"race: {tree_race['case']}: {len(tree_race['changed'])} changes outside")
        for x in tree_race["changed"][:20]:
            print(f"  CHANGED   {x}")
    print(f"RESULT: handler executions={executions} escapes={escapes}")
    if args.json:
        with open(args.json, "w") as f:
            json.dump(report, f, indent=2)
    if args.keep:
        print(f"fixture kept in {base}")
    else:
        shutil.rmtree(base, ignore_errors=True)
    return 0 if executions == 0 and escapes == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
