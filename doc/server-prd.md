# Redactor Server - Design Notes

## Status

**M1, M2 and M3 all implemented** — the whole original scope from this
doc's §8 milestones is done. Remaining open items are listed at the end
of this section, not deferred milestones.

**M1** (`redactor --serve`, `fs.*` + `git.*`, token auth + lockfile
discovery): `Redactor/RedactorServer.{hpp,cpp}`, wired into
`Boot/Boot_Redactor.cpp`. Covered by `tests/test_redactor_server.cpp`
(dispatch-level, mirroring `test_claude_bridge.cpp`'s approach) and
verified end-to-end over a real WebSocket connection by hand. Not yet
verified against the Emscripten/web build — see the note at the bottom of
this section.

**M2** (`lsp.*`): also in `RedactorServer`. Turned out LspClient isn't a
raw JSON-RPC pass-through the way §3's original "just tunneled" language
assumed — it's a typed wrapper (SendReqComplete/hover/definition/etc.,
polled via typed result fields after `Update()`), so M2 instead exposes
the operations LspClient already has, the same way M1 wraps FS/GitService
rather than reinventing them. Scoped down to what fits that shape safely:
`lsp.open`/`lsp.change`/`lsp.close` (didOpen/didChange/didClose, whole-
document replace not incremental edits) and `lsp.diagnostics` (pull the
latest published set, filtered by URI) — diagnostics are naturally a pull
of accumulated push state, so no request/response correlation was needed.
Completion/hover/definition/rename were deferred at first for the same
reason: LspClient's single mutable result field per kind (e.g. one
`completions` vector, overwritten by whatever response arrives next) is
unsafe against two browser tabs racing a request on a *shared*
language-server client. Resolved afterward, not by adding real per-request
correlation (`JsonRpc::ids` tracks outstanding requests by id, but only
enough to route a *response* to the right method name, not to a specific
caller — real multiplexing would mean extending `LspClient`'s public API
to be callback/future-based instead of "send + poll a field," a bigger
change than fit safely in this pass) but by **isolating instead of
correlating**: `RedactorServer` now gives each *connection* — not each
server, not each session — its own `LspService` (`lsp_services`, keyed by
the connection id that created it), so two tabs never touch the same
mutable client at all. Multiple files opened in the *same* tab still
share one process per language, same as the native app's own single
shared `LspService` already does across its windows — this isn't a new
safety bar, just brings the server in line with what the desktop app
already tolerates. `references`/`codeActions`/`formatting`/
`signatureHelp` remain unexposed (same shape, not yet wired up, no
remaining architectural blocker).

`lsp.complete`/`lsp.hover`/`lsp.definition`/`lsp.rename` are now exposed,
each a request/response round trip via `LspRequestAndWait`: send once
under `mtx`, then poll with the lock *released between* iterations
(calling the session's own `client->Update()` each time, not only relying
on `PumpSessions()`'s tick — needed since nothing else drains the response
otherwise, e.g. in a test with no boot loop running) so one tab's
completion wait can't stall another connection's unrelated request. Each
poll re-looks-up the session by id rather than trusting a pointer captured
before the loop, so a concurrent `lsp.close` can't leave it holding a
pointer into an `LspService` bucket `PumpSessions` has since swept (see
below). Needed four new `LspClient` fields — `completions_available`,
`definition_available`, `hover_available`, `rename_available` — matching
the `references_available`/`codeActions_available`/etc. pattern the file
already used, because none of these three could otherwise tell "genuinely
resolved to nothing" apart from "no response yet" (e.g. `textDocument/
definition` returning an empty array left `client.definition` untouched,
not cleared — a real, separate latent bug this also fixed).

An `LspService` bucket can now legitimately outlive the connection_id
that created it — a session that's `lsp.attach`ed to a *new* connection
after a reconnect keeps pointing at the *old* connection's service
(`LspSession::service_connection_id`, fixed at creation, tracked
separately from the live-delivery `connection_id`, which does move on
attach). `PumpSessions()` sweeps a bucket once no session references it
any more. Accepted, documented edge case: opening a *new* file right
after a reconnect (before reattaching anything) spins up a second
service/process for that tab, since a brand-new `lsp.open` only ever
looks up the *current* connection id — not a leak (the old bucket is
swept once its sessions are gone), just a missed sharing opportunity
across that specific window.

`dap.evaluate`'s wait was fixed the same way while this was being worked
on — it originally held `mtx` for its whole wait (safe, since a debug
session is private to one connection, but blocking every other request on
the server for up to 5s each time). Switched to the same release-between-
polls pattern, plus a real bug fix: the original by-reference lambda
capture (`[&]`) into `DapEvaluate`'s stack frame was a use-after-return
waiting to happen if a response arrived after a timeout had already
returned — replaced with `shared_ptr`-held state the callback owns a copy
of, and the callback is explicitly cleared on timeout so a very late
response has nothing left to write into.

Verified beyond unit tests: `test_redactor_server_lsp_with_clangd` opens
the same file from two connection ids and asserts two separate
`lsp_services` entries and two distinct `LspClient*` pointers (real
isolation, not just structurally plausible — two actual clangd processes),
plus real `lsp.hover`/`lsp.complete`/`lsp.definition` round trips. Also
checked over an actual WebSocket connection by hand: `lsp.complete` at a
real cursor position returned real clangd suggestions (`const`,
`operator`, `volatile`) down the wire, and `lsp.hover`/session-reattach
kept working alongside it.

`lsp.*` sessions get the grace-period keep-alive §4 called for:
`RedactorServer::PumpSessions()` (called every boot-loop tick, see
`Boot_Redactor.cpp`) drains `LspService::Update()` and sweeps sessions
orphaned past `kLspSessionGraceSeconds` (45s); `OnConnectionClosed`
(wired to the WS Close event, keyed by `ix::ConnectionState::getId()`)
orphans a dropped connection's sessions instead of dropping them; `lsp.
attach` reclaims one. `fs.*`/`git.*` still need none of this (stateless).

Small shared-code cleanups along the way, not scoped to serve-mode alone:
- `LspService::DefaultLspLaunches()` — the clangd/vtsls launch table was
  inlined in `RedactorApp`'s constructor; extracted so the windowed app
  and `--serve` can't drift into two different sets of configured language
  servers. `RedactorApp.cpp` now calls it too.
- `NormalizePath`/`UriToPath` (file:// URI <-> path) were `static` inside
  `LspClient.cpp`; exported via `LspClient.hpp` so `RedactorServer`'s
  diagnostics-URI filtering reuses the same platform-specific logic
  (Windows' `file:///`) instead of a second copy.

**Fixed**: `NormalizePath` now percent-encodes (`LspClient.cpp`'s
`_EncodePercent`, RFC 3986 unreserved set plus `/` and `:` kept literal),
matching what clangd's own diagnostic URIs already came back as. Shared
LSP code, not server-specific, so every caller benefits, not just
`lsp.diagnostics`. Regression-tested two ways: `tests/test_lsp.cpp`'s
`test_lsp_normalize_path_percent_encoding` checks the encode/decode round
trip directly (no external dependency), and
`test_redactor_server_lsp_with_clangd`'s temp dir now deliberately has a
space again — the exact shape that exposed the bug — instead of avoiding
one.

**M3** (`dap.*`, `term.*`): also in `RedactorServer`.

`dap.*` — unlike LSP (one shared `LspClient` per language, the source of
M2's completion/hover limitation), `DapService` already models exactly one
debug session, so each `dap.start` owns a private `Box<DapService>`
outright; no sharing, no cross-session race to design around.
`dap.start`/`toggleBreakpoint`/`breakpoints`/`continue`/`stepOver`/
`stepInto`/`stepOut`/`pause`/`evaluate`/`state`/`stop`/`attach`, same
grace-period model as `lsp.*`. `dap.evaluate` uses the synchronous-wait-
with-timeout shape M2 flagged as unsafe for LSP's *shared* client — safe
here specifically because a debug session is private to one connection at
a time, so holding the session lock for the wait only serializes that one
session's own requests against each other, not different callers.

Found while building `dap.start`, same shape as M2's LspClient finding:
`DapClient::Start()` only confirms its I/O thread spawned (see
`DapClient.cpp`) — the actual adapter-process launch happens
asynchronously on that thread, so a missing adapter binary is *not* a
synchronous `dap.start` failure the way a missing LSP extension mapping
is; it only surfaces later, by polling `dap.state`. `DapStart`'s -32007
error path is real but narrower than first assumed (it fires for
`StartDebugging`'s own synchronous precondition, not "adapter not
installed") — confirmed with lldb-dap genuinely absent from the dev
machine this was built on: `dap.start` returned a session id, and the
async failure (`"DAP: Failed to start debug adapter process: lldb-dap"`)
only showed up in the log afterward, exactly as this predicts.

`term.*` — `term.start`/`write`/`resize`/`stop`/`attach`, wrapping
`Teletype` (already a clean byte-in/byte-out PTY abstraction — no VT100
parsing needed server-side, that stays client-side same as a real
terminal emulator). The one genuinely new mechanism here: terminal output
has no pull-friendly accumulated state the way diagnostics or DAP fields
do, so it's delivered via **server-initiated push** (`term.output`,
`term.exit` notifications) — the only place this server pushes rather
than waits to be asked. That needed a new `connections` registry (live
`ix::WebSocket` by connection id) and `PushNotification`, both new in this
milestone. §3's binary-frame proposal for this was NOT built — output
rides as base64 inside an ordinary JSON-RPC notification instead, which
is simpler but wastes ~33% of bandwidth on binary-heavy output (e.g.
`cat`-ing a large file down a real terminal); worth revisiting if that
proves too slow in practice, not built preemptively.

Verified beyond unit tests, over real sockets: `term.*` end-to-end
(`term.start` → `term.write` an `echo` → the marker arrives as a real
`term.output` push notification → disconnect without `term.stop` →
reattach from a *new* connection → another write's output pushes to the
new connection). `dap.*` was **not** verified end-to-end with a real
debug adapter — lldb-dap and debugpy are both absent from the sandbox
this was built in, so only the "no adapter" failure path was exercised
for real; the happy path (breakpoint hit → stack/scopes/variables
populate → evaluate) rests on unit tests plus reading `DapService.cpp`
closely, not a live debugger run. Worth doing before relying on `dap.*`
for anything real.

- **Naming vs. this doc**: no separate discovery-path decision was needed
  beyond what §3/§8 already proposed — lockfile lives at
  `~/.redactor/server/<port>.lock`, shaped like ClaudeBridge's but with a
  `workspaceDir` field instead of ClaudeBridge's MCP-specific fields
  (`ideName`, `workspaceFolders` array, `runningInWindows`), since this
  server has one client protocol, not a general "IDE" fields.
- **Auth transport detail resolved during implementation**: a WS opening
  handshake always completes the HTTP 101 upgrade before app code runs, so
  a bad token can't fail the handshake itself — rejection is a close frame
  (code 4001) sent immediately after Open, same as ClaudeBridge. Confirmed
  this actually round-trips correctly with a real client (not just unit
  tests against `HandleJsonRpc` directly).
- **Multi-client confirmed working**: unlike ClaudeBridge's single
  `active_client`, every connection that passes the token check is served
  independently — no eviction.
- **Web build: now verified, and a real pre-existing bug found and fixed
  along the way.** `emcmake cmake .` was failing inside a vendored
  dependency's own `project()` call before reaching anything server-
  related — traced to `redactor_add_patched_subdirectory` (the function
  that copies and patches `vendored/wasm3` for Emscripten builds):
  `git apply`, run against a copy with no `.git` of its own, walks up and
  finds the *outer* redactor repo as its context, and — since the copy's
  path doesn't line up with the patch's `a/`/`b/` headers relative to that
  root — silently prints `"Skipped patch"` and exits 0 without changing
  anything, which the function's `rc EQUAL 0` check couldn't catch. Net
  effect: the Emscripten-only compiler-detection patch
  (`misc/wasm3_emscripten_fix.patch`) was never actually applied, so
  wasm3's `CMakeLists.txt` unconditionally overwrote `CMAKE_C_COMPILER` to
  the bare string `"emcc"` right before its own `project(wasm3)` call,
  which is what failed. Fixed by giving the copy a throwaway local `git
  init` before applying the patch, removed again right after — makes it
  an unambiguous target regardless of the outer repo's state. Unrelated to
  this server's own code, predates it, silent (exit 0) rather than loud,
  so worth flagging on its own: anyone else hitting `emcmake` failures
  inside `vendored/wasm3`'s `project()` call had this same bug, not a
  local environment problem.

  With that fixed, `redactor --serve`'s code compiles and links cleanly
  under `REDACTOR_WEB` (confirmed via a full `cmake --build . --target
  redactor` on the Emscripten target, not just configure) — expected,
  since the `#if !defined(REDACTOR_WEB)` guard structure throughout
  mirrors `ClaudeBridge.cpp`'s already-proven one, but now actually
  checked rather than inferred. Not yet checked: an interactive load of
  the built page in a real browser (no Chrome automation available in the
  sandbox this was done in) — low risk, since none of this server's new
  code executes at runtime in the browser build at all (browsers can't
  open listening sockets; the guarded branches are dead code there), but
  worth doing once a browser is available rather than assuming.


## 1. Problem

The WASM/browser build (`build-web/redactor.wasm`) can't touch the real
filesystem, spawn processes, or open ptys/sockets the way the native build
can. Today that's handled by disabling the affected subsystems outright:

- `LSP/JsonRpc.cpp` — `JsonRpcThreadHandler` logs `"JsonRpc: Disabled in
  WebAssembly environment"` and returns immediately under `__EMSCRIPTEN__`.
- `Redactor/GitService.cpp` — `RunGit` is a no-op stub under
  `__EMSCRIPTEN__` (no `spawn`/`SDL_Process` available).
- `Terminal/Teletype.cpp` — PTY backend is conditionally compiled out.
- `DAP/DapClient.cpp` — same pattern as LSP (spawns a debug adapter process).
- `Basics/Paths.cpp` — `ResourceRoot()` returns `""` under `__EMSCRIPTEN__`
  because there's no real base path; files come from the preloaded virtual
  FS instead of disk.

So "let the browser build touch the local filesystem" is really "give the
browser build a network-reachable proxy for everything that currently
requires a real OS process." Filesystem, Git, LSP, and DAP+Terminal are all
in scope, per your answer, and they share one shape: a native process that
already does these things correctly today (unmodified) exposed over a
socket, with the WASM frontend as a thin RPC client instead of calling
`FS.cpp`/`GitService`/`LspService`/`DapService`/`Teletype` in-process.

This isn't a new pattern for Redactor, either. `Redactor/ClaudeBridge.*`
already embeds an `ix::WebSocketServer` in the native `redactor` binary
(`#if !defined(REDACTOR_WEB)`) so the Claude Code CLI can talk to a running
editor instance: random free port, random auth token, a discovery lockfile
at `~/.claude/ide/<port>.lock` (port + token + workspace dir), token
checked against a connection header, single active client tracked by
`weak_ptr`. That's the same transport/discovery/auth shape this server
needs, just serving a different API and (per §4) allowing session state to
outlive one connection. §2-§3 below build on it directly rather than
inventing a second WS server pattern.

## 2. Shape

```
 Browser (WASM)                     Local machine
┌─────────────────────┐            ┌──────────────────────────────┐
│ Redactor UI          │  WS/JSON  │ redactor --serve (native)      │
│  - FS calls  ────────┼──────────►│  - FS.cpp            (as-is)  │
│  - Git calls ────────┼──────────►│  - GitService         (as-is) │
│  - LSP session ──────┼──────────►│  - LspService/LspClient (as-is)│
│  - DAP session ──────┼──────────►│  - DapService/DapClient (as-is)│
│  - Terminal session ─┼──────────►│  - Teletype            (as-is)│
│                       │           │  (WS transport: ClaudeBridge's │
│                       │           │   ix::WebSocketServer pattern) │
└─────────────────────┘            └──────────────────────────────┘
```

v1 is the "local companion process" model: the user starts the existing
`redactor` binary in a new `--serve` mode on their own machine (think
`code-server`/VS Code Server, not a hosted multi-tenant service), the WASM
build in the browser connects to `ws://127.0.0.1:<port>`. Trust boundary is
the OS user account, same as running the native app directly — no
auth/sandboxing required for this to be safe, because nothing crosses a
machine boundary. This also means M1-M3 below need zero new sandbox code;
every subsystem's *existing* native implementation is reused verbatim,
just called from a socket handler instead of the main thread.

**No new build target.** `--serve` runs the same `redactor` executable
already built by `CMakeLists.txt`'s single `add_executable(${PROJECT_NAME}
...)`, reusing `Redactor/ClaudeBridge.*`'s transport plumbing (`ix::
WebSocketServer`, lockfile discovery, token-on-connect) instead of standing
up a second target. The binary still links Gfx/UI/SDL_video in `--serve`
mode — accepted cost, since it means the server transport is a small
addition next to ClaudeBridge rather than a parallel build to keep in sync.
It just never creates a window: `--serve` short-circuits `Boot_Redactor.cpp`
before the SDL window/render-loop setup, the same way headless test code
already exercises `Buffer`/`Editor` without a window today.

## 3. Transport & protocol

Reuse what's already in the tree rather than inventing a second RPC
stack:

- **Server + discovery**: `ix::WebSocketServer`, same as `ClaudeBridge::
  Start()` — random free port (`ix::getFreePort()`) unless one's given
  explicitly, random token, discovery lockfile written via `FS::
  WriteRawFile`. Separate lockfile directory/name from ClaudeBridge's
  `~/.claude/ide/<port>.lock` (different consumer, different protocol) —
  e.g. `~/.redactor/server/<port>.lock` with `{port, token, workspace_dir}`,
  same shape.
- **Auth**: same as ClaudeBridge — token passed on connect (custom header
  or a WS subprotocol/query-param, since a browser `WebSocket` can't set
  arbitrary headers the way `ClaudeBridge`'s native client did; the token
  can ride in the URL, e.g. `ws://127.0.0.1:<port>/?token=...`, sourced from
  the lockfile so a browser tab and the daemon can find each other without
  the user copy-pasting anything), mismatch closes the connection the same
  way (`close(4001, "Unauthorized token")`).
- **Framing/encoding**: JSON-RPC 2.0 over `cJSON`, matching `LSP/JsonRpc.*`
  and `LSP/JsonWriter.*` conventions already used for the LSP client.
- **Payload ownership**: keep following `JsonRpcMsg`'s existing pattern —
  `RefCnt<JsonDocument> doc` — for anything handed across a thread/queue
  boundary (per AGENTS.md #6), rather than deep-copying `cJSON` trees.
- **Binary streams** (terminal output, large file reads): a JSON-RPC
  envelope doesn't fit raw bytes well. Proposal: a small binary frame type
  alongside JSON frames on the same WS connection (2-byte type prefix:
  `0x01` = JSON-RPC message, `0x02` = binary chunk tagged with a session
  id), rather than base64-in-JSON for terminal/file-read hot paths.
- **Multi-client, unlike ClaudeBridge**: ClaudeBridge tracks one
  `active_client` (last connection wins) because it's serving one CLI
  talking to one live editor UI. This server is the opposite direction —
  it *is* the backend for a UI — and needs multiple independent browser
  tabs/windows to connect concurrently without evicting each other, so no
  single-active-client shortcut here; every connection gets its own
  session table (§4).

## 4. Session model

One WS connection per editor window, multiplexing independent
"subsystem sessions" identified by a small id, mirroring how
`LspService`/`DapService` already key clients by language/session today:

- `fs.*` — stateless request/response (`ListDir`, `ReadRawFile`,
  `WriteRawFile`, `GetFileModTime`), directly mirroring `Basics/FS.hpp`.
- `git.*` — stateless request/response wrapping `GitService`'s existing
  `RunGit`-based calls.
- `lsp.<session>` — one session per language server the client starts;
  server-side spawns via the existing `LspService`/`LspClient` and forwards
  the LSP JSON-RPC traffic through, largely unchanged, just tunneled.
- `dap.<session>` — same pattern via `DapService`/`DapClient`.
- `term.<session>` — PTY session via `Teletype`; input/resize as JSON
  control messages, output as binary frames.

`fs.*`/`git.*` are stateless, so a dropped connection loses nothing beyond
the in-flight request — the client just retries after reconnecting. `lsp.*`/
`dap.*`/`term.*` wrap real subprocesses (a language server, a debug
adapter, a shell), which are expensive and disruptive to lose on a tab
reload or a flaky-wifi blip, so those sessions get a **grace period**: on
WS disconnect, the daemon keeps a session's process alive (not just
evicting it as ClaudeBridge does), scoped by a session id the client held
from creation. A reconnecting client presents that id to resume; if
nothing reclaims it within the grace window (exact duration TBD — start
around 30-60s and tune), the daemon tears the process down. `fs`/`git`
never need this because they have no server-side process to preserve.

Every request carries a **workspace root** the daemon was launched with (or
one bound per connection later). All paths are resolved and validated
against that root even in v1, and the daemon rejects anything that escapes
it (`..` traversal, symlink escape, absolute paths outside the root). Not
because v1 is multi-user — it isn't — but so the *API shape* never has to
change when sandboxing is added; only the enforcement gets stricter (see
§6).

## 5. Memory management (per AGENTS.md #112)

New code for this server should follow the constraints already in force,
and there's a working example to copy: `JsonRpcMsg` already wraps its
`cJSON` payload in `RefCnt<JsonDocument>` instead of deep-copying — do the
same for request/response payloads passed between the WS I/O thread and
subsystem worker threads.

One thing to flag: `LspService::_clients` and `DapService::client` are
existing code using `std::unique_ptr` today. That's pre-existing, out of
scope to change here — but the *new* per-connection session table the
server adds (owning `LspService`/`DapService`/`Teletype` instances per
client) should use `Box<T>` rather than copying the `unique_ptr` pattern
into new code, since #112 asks new/refactored code to avoid the standard
smart pointers going forward.

Suggested new types (names to bikeshed, shapes to match #112's list):
- `Box<Session>` — one per connected client, owns its `fs`/`git`/lsp/dap/
  term sub-state; destroyed on disconnect. No dtor parameters needed —
  `Session` can hold the `Arena`/workspace-root context it needs directly.
- `RefCnt<JsonDocument>` — request/response payloads (already exists).
- `Arena` — per-request scratch for building responses (e.g. `ListDir`
  results), freed when the request completes; avoids `malloc`-per-entry
  for directory listings.

## 6. Sandbox roadmap (explicitly deferred, not designed yet)

You flagged this as a *later* requirement, so v1 does not implement
per-user isolation. What v1 should do so v2 isn't a rewrite:

- Every FS/Git/LSP/DAP/terminal entry point takes a workspace root and
  validates paths against it (§4) — this becomes the enforcement seam.
- The daemon process itself should be structured as "one workspace root
  per running instance" rather than a global mutable cwd, so that "one
  daemon per sandboxed user" (separate OS process, container, or chroot,
  each bound to one root) is a deployment change, not a code change.
- Auth (today: none, localhost-only) becomes a per-connection token the
  moment the daemon accepts non-loopback connections — needed before any
  multi-tenant step, independent of the sandbox mechanism chosen later
  (container vs. chroot vs. OS user namespace is an open question to
  revisit then, not now).

## 7. Resolved decisions

1. **Build target**: `--serve <port>` mode on the existing `redactor`
   binary, not a separate target — reuses `ClaudeBridge`'s WS transport
   directly (§2-§3) rather than standing up a parallel build to keep in
   sync. Accepted cost: the binary still links Gfx/UI/SDL_video even when
   just serving.
2. **Reconnect behavior**: grace-period keep-alive for `lsp`/`dap`/`term`
   sessions (§4); `fs`/`git` are stateless and need nothing special.
3. **File watching**: v1 is pull-only — client polls `fs.GetFileModTime`/
   `git.Status`, same pattern `Ext/Extension.cpp` already uses for config/
   extension live-reload. No watcher subsystem, no inotify/FSEvents/kqueue
   code in M1. Revisit push-based notifications as a later milestone if
   polling proves too laggy for external-edit/git-status use cases.

## 8. Open questions

1. Exact grace-period duration for `lsp`/`dap`/`term` sessions (§4) —
   needs a real number before M3, not blocking for M1/M2.
2. Lockfile location/name for this server's discovery file — proposed
   `~/.redactor/server/<port>.lock` (§3), distinct from ClaudeBridge's
   `~/.claude/ide/`, since they're unrelated protocols/consumers. Confirm
   the path convention.
3. One `--serve` process bound to one workspace root, or can it serve
   multiple roots (multiple browser tabs, different folders) from a single
   running daemon? §3's multi-client decision assumes multiple *sessions*
   from one client are one root; multiple *roots* from one daemon instance
   is still open and affects the session-table keying in §4.

## 9. Milestones

- **M1** (done): `redactor --serve`, `fs.*` + `git.*` over WS, token auth +
  lockfile discovery (reusing ClaudeBridge's pattern from day one, not
  deferred — it's already built and this needs it as much as ClaudeBridge
  does). Enough for the browser build to open/edit/save real files and
  show git status, polling for changes.
- **M2** (done): `lsp.*` — spawn and expose language servers (open/change/
  close/diagnostics; see Status), with grace-period session keep-alive.
- **M3** (done): `dap.*` + `term.*` — the two subsystems needing pty/
  process control end-to-end, same grace-period model. `dap.*`'s happy
  path (an actual breakpoint hit) is unverified — see Status.
- **M4**: per-user sandboxing (§6) — separate process/container/chroot per
  root, revisit auth model for non-loopback connections — only once M1-M3
  are proven.
