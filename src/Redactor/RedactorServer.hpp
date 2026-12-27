#pragma once

#include "Basics/Box.hpp"
#include "LSP/JsonWriter.hpp"
#include "Services/LspService.hpp"
#include "DAP/DapService.hpp"
#include "Terminal/Teletype.hpp"
#include <string>
#include <mutex>
#include <deque>
#include <optional>
#include <unordered_map>
#include <vector>
#include <chrono>
#include <memory>
#include <atomic>
#include <string_view>

#if !defined(REDACTOR_WEB)
namespace ix {
  class HttpServer;
  class WebSocket;
}
#endif

struct cJSON;

// One textDocument this connection has open on a language server. Unlike
// fs.*/git.* (stateless, doc §4), lsp.* sessions wrap a real subprocess
// and get the grace-period keep-alive the design doc calls for: a session
// outlives its owning connection for kLspSessionGraceSeconds so a tab
// reload doesn't force a full re-open (and re-index, for something like
// clangd) — see RedactorServer::PumpSessions.
//
// client points into RedactorServer::lsp_services[service_connection_id]
// — one LspService (and its language-server processes) per *connection*,
// not one shared across the whole server. Sharing globally was the
// original M2 design, but LspClient used to keep one mutable result slot
// per request kind (completions, hover, ...), so two browser tabs racing
// a request on the same client would corrupt each other's read. Requests
// are now matched to their answers by JSON-RPC id, so that race is gone;
// moving to one shared service is a change of its own. Multiple files
// opened in the *same* tab share one process, same as the native app's
// single shared LspService does across its own windows.
//
// service_connection_id is fixed at creation and does NOT follow
// connection_id when lsp.attach moves this session to a new connection
// (reattaching resumes the session, not the whole per-connection LspService
// — a brand-new lsp.open on the new connection gets ITS OWN bucket, which
// PumpSessions eventually reclaims once nothing still references the old
// one). See doc/server-prd.md for why this is an accepted minor
// inefficiency (a second process for that tab until the old session's
// grace period elapses) rather than something solved here.
// An lsp.* request's result, once its answer has come (see
// RedactorServer::LspRequestAndWait).
struct LspAnswer
{
  JsonDocument result;
  LspAnswer() = default;
  LspAnswer(const LspAnswer &) = delete;
  LspAnswer &operator=(const LspAnswer &) = delete;
};
using LspReply = std::function<void(cJSON *result)>;

struct LspSession
{
  std::string connection_id;         // "" while orphaned and unclaimed
  std::string service_connection_id; // stable key into lsp_services; never changes
  std::string path;                  // resolved, workspace-validated path
  std::string uri;                   // NormalizePath(path) — how diagnostics come tagged
  LspClient *client = nullptr;       // owned by lsp_services[service_connection_id], not by this session
  bool orphaned = false;
  // Relay mode (lsp.open "relay": true): the connected client's own LspClient
  // speaks raw LSP through lsp.send/lsp.message instead of the typed
  // lsp.hover/complete/... calls. See RedactorServer::LspSend.
  bool relay = false;
  bool relay_closed = false;                 // a relayed didClose was already forwarded
  std::deque<std::string> relay_in;          // from the client, held until the server is initialized
  std::deque<std::string> relay_out;         // answers for the client, until pushed or polled
  std::chrono::steady_clock::time_point orphaned_at;
};

// One debug session. Unlike LspSession (client is shared across sessions
// via LspService, keyed by language), a debug session is inherently 1:1 —
// DapService already models exactly one running debuggee — so each
// dap.start owns a private DapService outright instead of sharing one.
struct DapSession
{
  std::string connection_id; // "" while orphaned and unclaimed
  Box<DapService> service;
  bool orphaned = false;
  std::chrono::steady_clock::time_point orphaned_at;
};

// One PTY session. Like DapSession (not LspSession): a shell is inherently
// 1:1 with whoever's typing into it, so each term.start owns a private
// Teletype outright. Output has no pull-friendly "accumulated state" the
// way diagnostics or DAP fields do (it's a raw byte stream, and replaying
// the whole scrollback on every poll doesn't scale), so it's delivered via
// server-initiated term.output push notifications instead (see
// RedactorServer::connections / PushNotification) — the one place this
// server pushes rather than waits to be asked.
struct TermSession
{
  std::string connection_id;
  Box<Teletype> tty;
  bool orphaned = false;
  std::chrono::steady_clock::time_point orphaned_at;
};

// See doc/server-prd.md. Lets the WASM/browser build reach the real
// filesystem and git on the machine `redactor --serve` runs on: a
// WebSocket JSON-RPC server embedded in the native binary, following the
// same transport/discovery/auth shape as Redactor/ClaudeBridge.* (random
// port + token, a discovery lockfile), but multi-client — unlike
// ClaudeBridge's single `active_client`, every connected browser tab keeps
// working independently, since this server *is* the backend for the UI
// rather than a side-channel into one running instance.
//
// M1 scope: fs.* and git.* only. Both are stateless per request, so there
// is no per-connection session table yet — that arrives with lsp.*/dap.*/
// term.* (§4 of the design doc), which need the grace-period keep-alive
// this struct doesn't implement.
struct RedactorServer
{
  int port = 0;
  std::string host;
  std::string token;
  std::string lockfile_path;
  std::string workspace_dir;
  std::atomic<bool> running{false}; // read by the boot loop and the health check without mtx

#if !defined(REDACTOR_WEB)
  // An HTTP server that upgrades to WebSocket: plain GET /health answers
  // without a token (see Start), everything else is the JSON-RPC socket.
  Box<ix::HttpServer> server;
#endif
  mutable std::mutex mtx;

  // M2: lsp.*. One LspService per connection (see LspSession's comment),
  // keyed by the connection id that created it, created lazily on that
  // connection's first lsp.open. Guarded by mtx, same as lsp_sessions.
  // Optional override for tests/configurations; if empty, DefaultLspLaunches() is used.
  std::vector<LspLaunch> custom_lsp_launches;
  std::unordered_map<std::string, Box<LspService>> lsp_services;
  std::unordered_map<std::string, Box<LspSession>> lsp_sessions;
  // Relayed requests in flight: the id the language server saw (always
  // >= kRelayIdBase, so it can't clash with the server's own LspClient ids)
  // -> who asked and under which id. Guarded by mtx.
  struct RelayPending { std::string session_id; double client_id = 0; };
  std::unordered_map<UZ, RelayPending> relay_ids;
  UZ relay_next_id = kRelayIdBase;
  static constexpr UZ kRelayIdBase = 1000000000;
  static constexpr int kLspSessionGraceSeconds = 45;
  // How long a request/response call (lsp.complete, dap.evaluate, ...)
  // polls before giving up. Response draining happens on PumpSessions'
  // boot-loop tick (~50ms), not inside the wait itself — see LspComplete.
  static constexpr int kRequestTimeoutSeconds = 5;

  // M3: dap.* and term.*. Same grace-period shape as lsp_sessions, own
  // Box<DapSession>/Box<TermSession> rather than sharing anything, all
  // guarded by mtx.
  std::unordered_map<std::string, Box<DapSession>> dap_sessions;
  std::unordered_map<std::string, Box<TermSession>> term_sessions;
  static constexpr int kDapSessionGraceSeconds = 45;
  static constexpr int kTermSessionGraceSeconds = 45;

#if !defined(REDACTOR_WEB)
  // Live sockets by connection id, so PumpSessions can push term.output/
  // term.exit to the one connection that owns a given terminal session —
  // the only server-initiated traffic in this protocol (everything else
  // is request/response). Entries come and go with Open/Close, same as
  // the connection_id itself; a dead weak_ptr just means "nobody to push
  // to right now" (e.g. mid-grace-period), not an error.
  std::unordered_map<std::string, std::weak_ptr<ix::WebSocket>> connections;
#endif

  RedactorServer();
  ~RedactorServer();

  RedactorServer(const RedactorServer &) = delete;
  RedactorServer &operator=(const RedactorServer &) = delete;

  // workspace_dir becomes the root every fs.*/git.* path is validated
  // against (see ResolveWorkspacePath). explicit_port==0 picks a free port.
  // host is the address to listen on: loopback unless a deployment says
  // otherwise (a container has to listen on 0.0.0.0 for its published port
  // to reach it). The socket is plain ws either way, so anything beyond
  // loopback belongs behind a proxy that adds TLS. preset_token is the token
  // clients must present; "" makes a random one, as before. Start refuses a
  // preset token that IsUsableToken rejects.
  bool Start(const std::string &workspace_dir, int explicit_port = 0,
             const std::string &host = kLoopbackHost, const std::string &preset_token = "");
  void Stop();

  static constexpr const char *kLoopbackHost = "127.0.0.1";
  static constexpr const char *kTokenEnv = "REDACTOR_SERVER_TOKEN";
  static constexpr UZ kMinTokenLength = 16;
  // A token a deployment may hand the server: at least kMinTokenLength
  // characters, all of them ones a URL query carries unescaped (letters,
  // digits, "-._~"), since the server compares it with the raw ?token=.
  static bool IsUsableToken(std::string_view token);
  // The token a deployment handed the server: the first line of token_file
  // if one is named, else $REDACTOR_SERVER_TOKEN, else "" (none: Start makes
  // a random one). nullopt, with error set, when one was given and can't be
  // used; the caller should then refuse to start, not fall back to random.
  static auto PresetToken(const std::string &token_file, std::string &error) -> std::optional<std::string>;
  // Browser pages that may open the socket, by origin ("https://ide.example.com").
  // A browser lets any web page open a WebSocket to 127.0.0.1, and sends the
  // page's origin with it; this keeps pages from other sites out even before
  // the token is checked. Empty: only pages served from this machine (http or
  // https on 127.0.0.1, localhost or [::1], any port), which covers
  // scripts/serve_web.py. Set before Start, from --allow-origin or
  // $REDACTOR_SERVER_ALLOWED_ORIGINS (comma-separated).
  std::vector<std::string> allowed_origins;
  static constexpr const char *kAllowedOriginsEnv = "REDACTOR_SERVER_ALLOWED_ORIGINS";
  // An origin a deployment may list: http:// or https://, a host, an optional
  // :port, nothing after it (a trailing "/" is tolerated).
  static bool IsUsableOrigin(std::string_view origin);
  // Whether a connection whose Origin header is origin (nullopt: none) may go
  // on to the token check. No header, or a ws:// or wss:// one (ixwebsocket,
  // the native --connect client, adds that), means a client that isn't a
  // browser: it could send any header, so the token alone decides. Anything
  // else is a browser page and must match allowed_origins (or, with none
  // listed, be served from this machine). "null" never matches.
  bool OriginAllowed(std::optional<std::string_view> origin) const;
  // What a plain HTTP GET on the server's port answers: 200 for /health
  // while the server runs, 404 for anything else. No token: it says nothing
  // about the workspace. Returns the status, the body through body_out.
  int HttpStatusFor(const std::string &method, const std::string &uri, std::string &body_out) const;

  // Dispatches one JSON-RPC 2.0 request and returns the serialized
  // response ("" for a notification, which per spec gets no response).
  // Exposed directly (not just via the socket) so it's unit-testable
  // without a real connection, same as ClaudeBridge::HandleJsonRpc.
  // connection_id scopes lsp.* session ownership (see LspSession); fs.*/
  // git.* ignore it entirely, so tests that don't care can omit it.
  std::string HandleJsonRpc(const std::string &raw_json, const std::string &connection_id = "");
  std::string HandleBinary(const std::string &raw_binary);
  // The method names HandleJsonRpc routes, in table order (tests check the
  // clients' calls against this).
  static auto MethodNames() -> std::vector<std::string>;

  // Call regularly (e.g. once per boot-loop tick) regardless of socket
  // traffic: drains LspClient's response/diagnostics queues (LspService::
  // Update) and sweeps lsp.* sessions that have sat orphaned past the
  // grace period (SendCloseFile + erase).
  void PumpSessions();

  // A WS connection dropped: its lsp.* sessions start their grace-period
  // countdown instead of closing immediately (see LspSession).
  void OnConnectionClosed(const std::string &connection_id);

  // Resolves a client-supplied path against workspace_dir and confirms the
  // result doesn't escape it (.. traversal, symlink escape, or an absolute
  // path outside the root). Returns nullopt to reject. For paths handed on
  // to other processes by name (language servers, debuggers, a terminal's
  // folder), which open them later themselves. What the server reads and
  // writes itself goes through WorkspaceFs instead, where a symlink swapped
  // after the check can't lead out.
  auto ResolveWorkspacePath(const std::string &requested_path) const -> std::optional<std::string>;
  // The same for an entry to create, rename or remove: only its folder's
  // symlinks are resolved, so a symlink means itself and not its target.
  // nullopt for the workspace root too, which stays where it is.
  auto ResolveWorkspaceEntry(const std::string &requested_path) const -> std::optional<std::string>;

private:
  struct Route;
  static auto Routes() -> const std::vector<Route> &;
  struct GitTarget { std::string repo_root; std::string rel_path; };
  // requested_path resolved against the workspace root (as above), then
  // re-expressed relative to the repo root that contains it — the two
  // differ whenever workspace_dir is itself a subdirectory of the repo.
  auto ResolveGitPath(const std::string &requested_path) const -> std::optional<GitTarget>;
  auto DetectRepoRoot() const -> std::optional<std::string>;

  // Each returns the JSON-RPC "result" value on success, or nullptr with
  // error_out set to an owned error object ({"code", "message"}) on failure.
  cJSON *FsListDir(cJSON *params, cJSON *&error_out);
  cJSON *FsReadFile(cJSON *params, cJSON *&error_out);
  cJSON *FsWriteFile(cJSON *params, cJSON *&error_out);
  cJSON *FsStat(cJSON *params, cJSON *&error_out);
  cJSON *FsCreateDir(cJSON *params, cJSON *&error_out);
  cJSON *FsRename(cJSON *params, cJSON *&error_out);
  cJSON *FsCopy(cJSON *params, cJSON *&error_out);
  cJSON *FsRemove(cJSON *params, cJSON *&error_out);

  cJSON *GitStatus(cJSON *params, cJSON *&error_out);
  cJSON *GitDiff(cJSON *params, cJSON *&error_out);
  cJSON *GitCommits(cJSON *params, cJSON *&error_out);
  cJSON *GitStage(cJSON *params, cJSON *&error_out);
  cJSON *GitUnstage(cJSON *params, cJSON *&error_out);
  cJSON *GitCommit(cJSON *params, cJSON *&error_out);
  cJSON *GitBranches(cJSON *params, cJSON *&error_out);
  cJSON *GitSwitchBranch(cJSON *params, cJSON *&error_out);
  cJSON *GitStageAll(cJSON *params, cJSON *&error_out);

  // lsp.*
  cJSON *LspOpen(cJSON *params, const std::string &connection_id, cJSON *&error_out);
  cJSON *LspChange(cJSON *params, cJSON *&error_out);
  cJSON *LspClose(cJSON *params, cJSON *&error_out);
  cJSON *LspDiagnostics(cJSON *params, cJSON *&error_out);
  cJSON *LspAttach(cJSON *params, const std::string &connection_id, cJSON *&error_out);
  cJSON *LspComplete(cJSON *params, cJSON *&error_out);
  cJSON *LspHover(cJSON *params, cJSON *&error_out);
  cJSON *LspDefinition(cJSON *params, cJSON *&error_out);
  cJSON *LspRename(cJSON *params, cJSON *&error_out);
  // Relay mode: lsp.send queues one raw LSP message from the client for the
  // session's language server; lsp.poll returns (and clears) the answers
  // that couldn't be pushed as lsp.message notifications.
  cJSON *LspSend(cJSON *params, cJSON *&error_out);
  cJSON *LspPoll(cJSON *params, cJSON *&error_out);
  // With mtx held: sends the session's held relay_in once its server is initialized.
  void RelayFlush(LspSession &session);
  // With mtx held: JsonRpc::raw_tap of a relay session's client; true if
  // `body` was the answer to a relayed request (queued for its session).
  bool RelayTap(std::string_view body);

  // Shared shape for lsp.complete/hover/definition/rename: looks up the
  // session, calls send_request(client) once under mtx, then waits for its
  // answer with mtx released between checks (so other connections'
  // requests aren't blocked for the whole wait — unlike dap.evaluate
  // below, this one matters: completion/hover fire far more often than a
  // debugger evaluate). The answer is matched to the request by id, so
  // many of these can wait on the same client at once.
  cJSON *LspRequestAndWait(cJSON *params, cJSON *&error_out,
    UZ (*send_request)(LspClient *, const std::string &path, cJSON *params, LspReply reply));

  // dap.*
  cJSON *DapStart(cJSON *params, const std::string &connection_id, cJSON *&error_out);
  cJSON *DapToggleBreakpoint(cJSON *params, cJSON *&error_out);
  cJSON *DapBreakpoints(cJSON *params, cJSON *&error_out);
  cJSON *DapControl(cJSON *params, cJSON *&error_out, void (DapService::*action)());
  cJSON *DapEvaluate(cJSON *params, cJSON *&error_out);
  cJSON *DapState(cJSON *params, cJSON *&error_out);
  cJSON *DapStop(cJSON *params, cJSON *&error_out);
  cJSON *DapAttach(cJSON *params, const std::string &connection_id, cJSON *&error_out);

  // term.*
  cJSON *TermStart(cJSON *params, const std::string &connection_id, cJSON *&error_out);
  cJSON *TermWrite(cJSON *params, cJSON *&error_out);
  cJSON *TermResize(cJSON *params, cJSON *&error_out);
  cJSON *TermStop(cJSON *params, cJSON *&error_out);
  cJSON *TermAttach(cJSON *params, const std::string &connection_id, cJSON *&error_out);

  // Sends a JSON-RPC notification (no id, no response expected) to
  // whichever live connection connection_id currently maps to, if any.
  // Takes ownership of params (may be nullptr), same convention as
  // ClaudeBridge::SendNotification. Caller must already hold mtx (its
  // only caller today, PumpSessions, does) — it does not lock internally.
  void PushNotification(const std::string &connection_id, const std::string &method, cJSON *params);
};
