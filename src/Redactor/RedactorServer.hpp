#pragma once

#include "Basics/Box.hpp"
#include "LSP/LspService.hpp"
#include <string>
#include <mutex>
#include <optional>
#include <unordered_map>
#include <chrono>

#if !defined(REDACTOR_WEB)
namespace ix {
  class WebSocketServer;
}
#endif

struct cJSON;

// One textDocument this connection has open on a language server. Unlike
// fs.*/git.* (stateless, doc §4), lsp.* sessions wrap a real subprocess
// (via LspService, shared across sessions by language) and get the
// grace-period keep-alive the design doc calls for: a session outlives its
// owning connection for kLspSessionGraceSeconds so a tab reload doesn't
// force a full re-open (and re-index, for something like clangd) — see
// RedactorServer::PumpSessions.
struct LspSession
{
  std::string connection_id; // "" while orphaned and unclaimed
  std::string path;          // resolved, workspace-validated path
  std::string uri;           // NormalizePath(path) — how diagnostics come tagged
  LspClient *client = nullptr; // owned by lsp_service, not by this session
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
  std::string token;
  std::string lockfile_path;
  std::string workspace_dir;
  bool running = false;

#if !defined(REDACTOR_WEB)
  Box<ix::WebSocketServer> server;
#endif
  mutable std::mutex mtx;

  // M2: lsp.*. lsp_service is created lazily on first lsp.open (a serve
  // instance that only ever gets fs.*/git.* traffic shouldn't pay to spawn
  // anything). Guarded by mtx, same as lsp_sessions.
  Box<LspService> lsp_service;
  std::unordered_map<std::string, Box<LspSession>> lsp_sessions;
  static constexpr int kLspSessionGraceSeconds = 45;

  RedactorServer();
  ~RedactorServer();

  RedactorServer(const RedactorServer &) = delete;
  RedactorServer &operator=(const RedactorServer &) = delete;

  // workspace_dir becomes the root every fs.*/git.* path is validated
  // against (see ResolveWorkspacePath). explicit_port==0 picks a free port.
  bool Start(const std::string &workspace_dir, int explicit_port = 0);
  void Stop();

  // Dispatches one JSON-RPC 2.0 request and returns the serialized
  // response ("" for a notification, which per spec gets no response).
  // Exposed directly (not just via the socket) so it's unit-testable
  // without a real connection, same as ClaudeBridge::HandleJsonRpc.
  // connection_id scopes lsp.* session ownership (see LspSession); fs.*/
  // git.* ignore it entirely, so tests that don't care can omit it.
  std::string HandleJsonRpc(const std::string &raw_json, const std::string &connection_id = "");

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
  // path outside the root). Returns nullopt to reject. v1 has one trusted
  // local user, so this isn't a security boundary yet — it's the seam the
  // later per-user sandbox (doc §6) enforces against, kept in place from
  // the start so the API/path shape doesn't change when that lands.
  auto ResolveWorkspacePath(const std::string &requested_path) const -> std::optional<std::string>;

private:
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

  cJSON *GitStatus(cJSON *params, cJSON *&error_out);
  cJSON *GitDiff(cJSON *params, cJSON *&error_out);
  cJSON *GitCommits(cJSON *params, cJSON *&error_out);
  cJSON *GitStage(cJSON *params, cJSON *&error_out);
  cJSON *GitUnstage(cJSON *params, cJSON *&error_out);
  cJSON *GitCommit(cJSON *params, cJSON *&error_out);

  // lsp.*
  cJSON *LspOpen(cJSON *params, const std::string &connection_id, cJSON *&error_out);
  cJSON *LspChange(cJSON *params, cJSON *&error_out);
  cJSON *LspClose(cJSON *params, cJSON *&error_out);
  cJSON *LspDiagnostics(cJSON *params, cJSON *&error_out);
  cJSON *LspAttach(cJSON *params, const std::string &connection_id, cJSON *&error_out);
};
