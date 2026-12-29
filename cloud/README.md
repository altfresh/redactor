# Redactor in a container

One container is one workspace: it runs `redactor --serve` on `/workspace`
and the browser build of Redactor connects to it. The container is the
boundary between users, not the server: a terminal gives whoever holds the
token a shell in it.

The plan this belongs to is `docs/internal/cloud-ide-plan.md`. This directory
covers its second phase: a server that can be deployed. TLS, serving the page
and the socket from one origin, and several users come later.

For a trusted team on one server, without containers, see `team/README.md`.

## Build

From the repository root, with the submodules checked out (the image builds
SDL from `vendored/`):

```bash
git submodule update --init --recursive
docker build -f cloud/Dockerfile -t redactor-server .
```

The image holds the server, git, and the language servers Redactor looks for
by default for C/C++ (clangd), JavaScript/TypeScript
(typescript-language-server) and Python (pyright). It runs as the user
`redactor` (uid 1000).

## Run

The server needs a token: clients send it when they connect. Pick one of at
least 16 characters, from letters, digits and `-._~`.

```bash
export REDACTOR_SERVER_TOKEN=$(openssl rand -hex 24)
cd cloud
docker compose up -d
```

Or without compose:

```bash
docker run -d -p 127.0.0.1:9000:9000 \
  -e REDACTOR_SERVER_TOKEN \
  -v my-project:/workspace \
  redactor-server
```

To keep the token out of the environment, mount it as a file and name it:
`redactor --serve=9000 --host=0.0.0.0 --workspace=/workspace --token-file=/run/secrets/token`.

| Setting | What it does |
| --- | --- |
| `--serve=<port>` | The port to listen on. |
| `--host=<address>` | The address to listen on. `127.0.0.1` unless given; the image passes `0.0.0.0` so the published port reaches it. |
| `--workspace=<dir>` | The folder clients see. |
| `--token-file=<path>` | Take the token from the first line of this file. |
| `REDACTOR_SERVER_TOKEN` | Take the token from the environment (the file wins if both are set). |
| `--allow-origin=<origin>` | A browser page that may connect, such as `https://ide.example.com`. Repeat it for several. Without it, only pages served from the same machine (`127.0.0.1`, `localhost`, `[::1]`) may connect. |
| `REDACTOR_SERVER_ALLOWED_ORIGINS` | The same list, comma-separated (`--allow-origin` wins if both are set). |

A token that is too short, or can't be read, stops the server from starting.
With no token given it makes a random one and writes it to
`~/.redactor/server/<port>.lock`, as on a desktop.

`GET /health` on the same port answers `200 ok` without a token; the image's
health check uses it. `docker stop` (SIGTERM) shuts the server down cleanly:
terminals, language servers and debug sessions are stopped.

## Connect

Build the browser client with threads and open it with the server's address
after `#connect=` (see "Opening a server's folder in the browser" in
`docs/user/installation.md`):

```
http://127.0.0.1:8000/redactor.html#connect=ws://127.0.0.1:9000/?token=<token>
```

## Beyond this machine

The socket is not encrypted, and compose publishes the port on `127.0.0.1`
only. To reach the workspace from another machine, put a reverse proxy that
adds TLS in front of it. Two things to know when configuring one:

- The client always connects to `/?token=...` on the address it is given, so
  the proxy has to pick WebSocket requests by their `Upgrade` header, not by
  a path of their own.
- Once the page is served from its own address, list that address with
  `--allow-origin` (for example `--allow-origin=https://ide.example.com`).
  Otherwise the server turns the page away with close code 4003.
- The page with threads has to be served with
  `Cross-Origin-Opener-Policy: same-origin` and
  `Cross-Origin-Embedder-Policy: require-corp`, over HTTPS (or from
  `localhost`).
