# A stand-in for tools/redactor-web in tests: the same JSON-lines protocol, offline.
# Every page is a solid color, titled after its host. Hosts with special meanings:
#   crash.test  writes "boom" to stderr and exits with status 3
# After each frame_done it reports history with can_go_forward true, so a test can
# see that its acknowledgement arrived.
import json, sys
from urllib.parse import urlparse

args = sys.argv[1:]
opts = {"--frame-file": "", "--width": "1", "--height": "1", "--scale": "1"}
url = ""
i = 0
while i < len(args):
    if args[i] in opts:
        opts[args[i]] = args[i + 1]
        i += 2
    else:
        url = args[i]
        i += 1
width, height = int(opts["--width"]), int(opts["--height"])
pages = []


def emit(**event):
    sys.stdout.write(json.dumps(event) + "\n")
    sys.stdout.flush()


def show(target):
    host = urlparse(target).hostname or ""
    if host == "crash.test":
        sys.stderr.write("boom\n")
        sys.stderr.flush()
        sys.exit(3)
    pages.append(target)
    emit(ev="url", url=target)
    emit(ev="history", can_go_back=len(pages) > 1, can_go_forward=False)
    emit(ev="load", status="started")
    emit(ev="title", title="Page " + host)
    with open(opts["--frame-file"], "wb") as f:
        f.write(bytes([0x20, 0x40, 0x80, 0xFF]) * (width * height))
    emit(ev="frame", width=width, height=height, seq=len(pages))
    emit(ev="load", status="complete")


emit(ev="ready")
if url:
    show(url)
for line in sys.stdin:
    cmd = json.loads(line)
    kind = cmd["cmd"]
    if kind == "load":
        show(cmd["url"])
    elif kind == "resize":
        width, height = cmd["width"], cmd["height"]
    elif kind == "frame_done":
        emit(ev="history", can_go_back=len(pages) > 1, can_go_forward=True)
    elif kind == "quit":
        break
