# Cloud IDE as a service: plan

> **Written**: December 2026, from reading the code. Nothing here was run.
> When this disagrees with the code, the code wins.

This is the plan for offering Redactor as a hosted IDE: a user opens a browser
tab and edits, builds and debugs a project that lives on a server. It picks up
where `server-prd.md` stops, at its M4 ("per-user sandboxing").

Code: `src/Redactor/RedactorServer.cpp` (the server),
`src/Services/RemoteClient.cpp` (the client), `src/Redactor/RemoteVfs.cpp`,
`src/Services/RemoteLspBridge.cpp`, `src/Boot/Boot_Redactor.cpp` (`--serve`),
`cloud/` (the container sketch), `www/` (the web build).

## Where things stand

- **The backend exists.** `redactor --serve` exposes files, git, LSP,
  debugging and terminals (`fs.*`, `git.*`, `lsp.*`, `dap.*`, `term.*`) as
  JSON-RPC over WebSocket. It is bound to one workspace root. LSP, debug and
  terminal sessions survive a dropped connection for a grace period.
- **The native client exists.** The desktop app attaches to a server with
  `--connect=`.
- **The browser client is missing.** `RemoteClient`'s WebSocket is compiled
  out under `REDACTOR_WEB`, so the WASM editor cannot reach a server. This is
  the biggest gap.
- **The server is loopback-only.** It listens on `127.0.0.1`. TLS is off in
  the ixwebsocket build (`USE_TLS OFF` in `CMakeLists.txt`). The token is
  random per start and written to a lockfile under `~/.redactor/server/`.
- **`cloud/` is a sketch.** The compose quickstart looks like it cannot work
  as written: the published port maps to a loopback listener inside the
  container, and nothing hands the token out. The Dockerfile is a single
  stage that builds SDL from `main`.
- **Two things were never verified** (see `server-prd.md`): the debug happy
  path against a real adapter, and the built web page loaded in a browser.

## Shape

```
 Browser                 Gateway                  Workspace container
┌──────────────┐  wss  ┌───────────────┐   ws   ┌──────────────────────┐
│ Redactor WASM ├──────►│ TLS, login,    ├───────►│ redactor --serve      │
│               │       │ routing        │        │ /workspace (a volume) │
└──────────────┘       └───────┬───────┘        └──────────────────────┘
                               │
                        ┌──────┴────────┐
                        │ Control plane  │  accounts, workspaces,
                        │                │  start / stop / delete
                        └───────────────┘
```

- One container per workspace, each running one `redactor --serve`.
- The container is the security boundary. A terminal gives the user a full
  shell, so the server's path checks keep the API honest but isolate nothing.
- The gateway ends TLS and checks the user's login. The server keeps speaking
  plain `ws` on a private network.
- The control plane is a separate service, outside the C++ tree.

## Phases

### 1. The browser client works against one server

- Give `RemoteClient` a browser WebSocket transport under `REDACTOR_WEB`.
- Take the server URL and token from the page.
- Load the page against a local `--serve` and fix what breaks.

Done when: the web build opens, edits and saves a real file, shows git
status, gets completions, and runs a terminal.

### 2. The server is deployable

- Add `--host`, so it can listen beyond loopback inside a container.
- Take the token from an environment variable or a file.
- Add a health endpoint, and shut down cleanly on SIGTERM.
- Rewrite the Dockerfile: multi-stage, pinned SDL versions, a slim runtime
  image with git and the language servers.

Done when: one container, started with a token, serves a browser on another
machine through a reverse proxy.

### 3. Single-tenant, self-hosted release

- One container plus a reverse proxy for TLS.
- The WASM page and the WebSocket come from one origin.
- Replace `cloud/docker-compose.yml` and `cloud/README.md` with this setup.

This is usable by us and by early users, and it is the test bed for the rest.

### 4. Control plane

- Accounts and login (OIDC).
- A workspace record per user: create, start, stop, delete, each with a
  persistent volume.
- The gateway swaps the user's session for the container's token, so that
  token never reaches the browser's URL.
- Stop idle workspaces; start them again on connect.

### 5. Hardening for strangers

- Containers run non-root, with CPU, memory, disk and process limits.
- An egress policy.
- A stronger runtime (gVisor or Firecracker) if sign-up is open.
- Audit logs and abuse controls. Open compute attracts miners.

### 6. Product gaps

- The agent panel, project search and extensions, running on the server. No
  remote handling was seen in the few files checked; this needs a real audit.
- File watching by push. Today the client polls.
- Binary frames for terminal output. Today it is base64 in JSON.
- Git credentials, and cloning a repository when a workspace is created.
- The LSP calls not yet exposed: references, code actions, formatting,
  signature help.

### 7. Running the service

- Metering and quotas, billing.
- Backups of workspace volumes.
- Metrics and alerts.
- Upgrading the image under running workspaces.

Phases 1 to 3 are well-defined work in this repository. Phases 4 to 7 are a
separate service.

## Decided

- **Audience (2026-12-18): self-hosted first.** The work stops after phase 3
  or 4. Phase 3 is needed either way and is the test bed, so nothing built
  for it is lost if a hosted public service follows. Most of phases 5 and 7
  wait for that decision.

## Open decisions

1. **Agents in the cloud.** Does the agent panel run in the workspace, and
   whose API keys does it use? This changes the cost and the security model.
2. **Orchestrator.** One host with Docker is enough to begin. Kubernetes or
   Fly Machines matter only once there are many hosts.
3. **One server, many roots?** Still open in `server-prd.md` (§8.3). With one
   container per workspace, one root per server is enough.
