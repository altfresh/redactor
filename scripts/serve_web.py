#!/usr/bin/env python3
"""Serves a web build of Redactor for local use.

The threaded build (-DREDACTOR_WEB_THREADS=ON) only runs on a page that is
cross-origin isolated, which takes the two headers this server adds. Any
static server that sends them works as well.

    scripts/serve_web.py build-web            # http://127.0.0.1:8000/redactor.html
    scripts/serve_web.py build-web --port 8123

To open the folder of a running `redactor --serve`, add its address and token
(printed in ~/.redactor/server/<port>.lock) to the page's address:

    http://127.0.0.1:8000/redactor.html#connect=ws://127.0.0.1:9000/?token=<token>
"""
import argparse
import functools
import http.server


class Handler(http.server.SimpleHTTPRequestHandler):
    def end_headers(self):
        self.send_header("Cross-Origin-Opener-Policy", "same-origin")
        self.send_header("Cross-Origin-Embedder-Policy", "require-corp")
        self.send_header("Cache-Control", "no-store")
        super().end_headers()


Handler.extensions_map = {**Handler.extensions_map, ".wasm": "application/wasm"}


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("directory", help="the build folder that has redactor.html")
    parser.add_argument("--port", type=int, default=8000)
    parser.add_argument("--host", default="127.0.0.1")
    args = parser.parse_args()

    handler = functools.partial(Handler, directory=args.directory)
    with http.server.ThreadingHTTPServer((args.host, args.port), handler) as server:
        print(f"http://{args.host}:{args.port}/redactor.html", flush=True)
        server.serve_forever()


if __name__ == "__main__":
    main()
