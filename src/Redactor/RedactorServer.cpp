#include "RedactorServer.hpp"
#include "Basics/FS.hpp"
#include "Basics/Base64.hpp"
#include "Redactor/GitService.hpp"
#include "LSP/LspClient.hpp"
#include "Doctor/Doctor.hpp"
#include "cJSON.h"

#include <chrono>
#include <filesystem>
#include <random>
#include <sstream>
#include <iomanip>

#ifdef _WIN32
#include <process.h>
#else
#include <unistd.h>
#endif

#if !defined(REDACTOR_WEB)
#include <ixwebsocket/IXWebSocketServer.h>
#include <ixwebsocket/IXWebSocket.h>
#include <ixwebsocket/IXGetFreePort.h>
#endif

namespace fs = std::filesystem;

// Named distinctly from ClaudeBridge.cpp's identical helper — both files
// land in the same translation unit via Redactor/_amalgam.cpp, where two
// same-named static functions is a redefinition error, not just a shadow.
static std::string GenerateServerToken()
{
  std::random_device rd;
  std::mt19937_64 gen(rd());
  std::uniform_int_distribution<uint64_t> dis;
  uint64_t part1 = dis(gen);
  uint64_t part2 = dis(gen);

  std::ostringstream ss;
  ss << std::hex << std::setfill('0') << std::setw(16) << part1 << std::setw(16) << part2;
  return ss.str();
}

static cJSON *MakeError(int code, const std::string &message)
{
  cJSON *err = cJSON_CreateObject();
  cJSON_AddNumberToObject(err, "code", code);
  cJSON_AddStringToObject(err, "message", message.c_str());
  return err;
}

static I64 FileTimeToEpochMillis(fs::file_time_type ft)
{
  auto sys = std::chrono::file_clock::to_sys(ft);
  return (I64)std::chrono::duration_cast<std::chrono::milliseconds>(sys.time_since_epoch()).count();
}

static const char *GitStateToString(GitFileStatus::State s)
{
  switch (s) {
    case GitFileStatus::State::UNMODIFIED: return "unmodified";
    case GitFileStatus::State::MODIFIED:   return "modified";
    case GitFileStatus::State::STAGED:     return "staged";
    case GitFileStatus::State::UNTRACKED:  return "untracked";
    case GitFileStatus::State::DELETED:    return "deleted";
    case GitFileStatus::State::RENAMED:    return "renamed";
    case GitFileStatus::State::CONFLICTED: return "conflicted";
    case GitFileStatus::State::IGNORED:    return "ignored";
  }
  return "unknown";
}

// requested_path as a string, defaulting to "" (missing -> workspace root
// for fs.listDir/fs.stat; handlers that require a real path check for empty).
static std::string GetStringParam(cJSON *params, const char *key, const std::string &def = "")
{
  if (!params) return def;
  cJSON *item = cJSON_GetObjectItem(params, key);
  if (item && cJSON_IsString(item)) return item->valuestring;
  return def;
}

static bool GetBoolParam(cJSON *params, const char *key, bool def)
{
  if (!params) return def;
  cJSON *item = cJSON_GetObjectItem(params, key);
  if (item && cJSON_IsBool(item)) return cJSON_IsTrue(item);
  return def;
}

static int GetIntParam(cJSON *params, const char *key, int def)
{
  if (!params) return def;
  cJSON *item = cJSON_GetObjectItem(params, key);
  if (item && cJSON_IsNumber(item)) return (int)item->valuedouble;
  return def;
}

RedactorServer::RedactorServer() = default;

RedactorServer::~RedactorServer()
{
  Stop();
}

bool RedactorServer::Start(const std::string &ws_dir, int explicit_port)
{
  std::lock_guard<std::mutex> lock(mtx);
  if (running) return true;

  // Canonicalized (symlink-resolved), not just made absolute: unlike
  // ClaudeBridge (which only ever uses workspace_dir informationally),
  // this server enforces it as a real path boundary (ResolveWorkspacePath),
  // so it must match exactly what that boundary check resolves against —
  // otherwise a symlink in the workspace path itself (e.g. macOS's
  // /tmp -> /private/tmp) would make the stored root and the enforced
  // root silently disagree.
  {
    std::error_code ec;
    fs::path base = ws_dir.empty() ? fs::current_path(ec) : fs::path(ws_dir);
    fs::path canon = fs::weakly_canonical(base, ec);
    this->workspace_dir = ec ? base.lexically_normal().string() : canon.string();
  }

  this->token = GenerateServerToken();

#if !defined(REDACTOR_WEB)
  int listen_port = (explicit_port > 0) ? explicit_port : ix::getFreePort();
  server = Box<ix::WebSocketServer>::Make(listen_port, "127.0.0.1");
  auto res = server->listen();
  if (!res.first) {
    Doctor::LogError("RedactorServer: Failed to listen on 127.0.0.1:%d: %s", listen_port, res.second.c_str());
    server = Box<ix::WebSocketServer>();
    return false;
  }

  this->port = listen_port;

  // Discovery lockfile at ~/.redactor/server/<port>.lock — same shape as
  // ClaudeBridge's ~/.claude/ide/<port>.lock, but a separate directory: an
  // unrelated protocol/consumer (a browser tab, not the Claude Code CLI).
  std::string home_dir;
  const char *h = getenv("HOME");
  if (h) home_dir = h;
#ifdef _WIN32
  const char *userprofile = getenv("USERPROFILE");
  if (userprofile) home_dir = userprofile;
#endif

  if (!home_dir.empty()) {
    std::string dir = home_dir + "/.redactor/server";
    std::error_code ec;
    fs::create_directories(dir, ec);
    if (!ec) {
      lockfile_path = dir + "/" + std::to_string(port) + ".lock";

      cJSON *root = cJSON_CreateObject();
      cJSON_AddNumberToObject(root, "port", port);
      cJSON_AddStringToObject(root, "workspaceDir", this->workspace_dir.c_str());
      cJSON_AddStringToObject(root, "transport", "ws");
      cJSON_AddNumberToObject(root, "pid", (double)
#ifdef _WIN32
        _getpid()
#else
        getpid()
#endif
      );
      cJSON_AddStringToObject(root, "authToken", this->token.c_str());

      char *rendered = cJSON_PrintUnformatted(root);
      if (rendered) {
        std::string s(rendered);
        FS::WriteRawFile(lockfile_path, {(U8*)s.data(), s.size()});
        free(rendered);
      }
      cJSON_Delete(root);
    }
  }

  // Unlike ClaudeBridge (one active_client, last connection wins — it's a
  // side-channel into one running editor), this server IS the backend for
  // the UI: every connected browser tab/window needs to keep working
  // independently, so all connections that pass the token check stay live.
  server->setOnConnectionCallback([this](std::weak_ptr<ix::WebSocket> weak_ws,
                                         std::shared_ptr<ix::ConnectionState> connection_state) {
    auto ws = weak_ws.lock();
    if (!ws) return;
    // Identifies this connection for lsp.* session ownership (LspSession::
    // connection_id) — unrelated to auth, just which sessions get orphaned
    // (not torn down) when this specific connection goes away.
    std::string connection_id = connection_state->getId();
    ws->setOnMessageCallback([this, weak_ws, connection_id](const ix::WebSocketMessagePtr &msg) {
      auto ws_conn = weak_ws.lock();
      if (!ws_conn) return;
      if (msg->type == ix::WebSocketMessageType::Open) {
        // A browser WebSocket can't set arbitrary request headers, so the
        // token rides in the URL instead (sourced from the lockfile by the
        // client, e.g. ws://127.0.0.1:<port>/?token=...).
        std::string uri = msg->openInfo.uri;
        std::string supplied_token;
        UZ q = uri.find("token=");
        if (q != std::string::npos) {
          UZ start = q + 6;
          UZ end = uri.find('&', start);
          supplied_token = uri.substr(start, end == std::string::npos ? std::string::npos : end - start);
        }
        if (supplied_token != this->token) {
          Doctor::LogError("RedactorServer: rejecting connection, token mismatch");
          ws_conn->close(4001, "Unauthorized token");
          return;
        }
        Doctor::LogInfo("RedactorServer: connection accepted");
      } else if (msg->type == ix::WebSocketMessageType::Message) {
        std::string response = this->HandleJsonRpc(msg->str, connection_id);
        if (!response.empty()) {
          ws_conn->sendText(response);
        }
      } else if (msg->type == ix::WebSocketMessageType::Close) {
        Doctor::LogInfo("RedactorServer: connection closed, code=%d reason=%s",
                         (int)msg->closeInfo.code, msg->closeInfo.reason.c_str());
        this->OnConnectionClosed(connection_id);
      } else if (msg->type == ix::WebSocketMessageType::Error) {
        Doctor::LogError("RedactorServer: connection error: %s", msg->errorInfo.reason.c_str());
      }
    });
  });

  server->start();
#endif

  this->running = true;
  Doctor::LogInfo("RedactorServer: Started on port %d, workspace=%s", this->port, this->workspace_dir.c_str());
  return true;
}

void RedactorServer::Stop()
{
  std::lock_guard<std::mutex> lock(mtx);
  if (!running) return;

#if !defined(REDACTOR_WEB)
  if (server) {
    server->stop();
    server = Box<ix::WebSocketServer>();
  }
#endif

  // Destroying lsp_service tears down every spawned language-server
  // process (~LspClient's JsonRpc member detaches its I/O thread, which
  // exits and kills the child once it sees the queue go away) — the same
  // path RedactorApp's own shutdown already relies on. No per-session
  // didClose needed first; the whole server is going away.
  lsp_sessions.clear();
  lsp_service = Box<LspService>();

  if (!lockfile_path.empty()) {
    std::remove(lockfile_path.c_str());
    lockfile_path.clear();
  }

  this->running = false;
  Doctor::LogInfo("RedactorServer: Stopped");
}

auto RedactorServer::ResolveWorkspacePath(const std::string &requested_path) const -> std::optional<std::string>
{
  if (workspace_dir.empty()) return std::nullopt;

  std::error_code ec;
  fs::path canon_root = fs::weakly_canonical(fs::path(workspace_dir), ec);
  if (ec) return std::nullopt;

  fs::path req(requested_path);
  fs::path candidate = req.is_absolute() ? req : (fs::path(workspace_dir) / req);

  fs::path resolved = fs::weakly_canonical(candidate, ec);
  if (ec) return std::nullopt;

  std::string rel = resolved.lexically_relative(canon_root).generic_string();
  // "." means the root itself (allowed). Anything starting with ".." escaped it.
  if (rel.empty() || rel == ".." || rel.rfind("../", 0) == 0) return std::nullopt;

  return resolved.string();
}

auto RedactorServer::DetectRepoRoot() const -> std::optional<std::string>
{
  return GitService::DetectRepo(workspace_dir);
}

auto RedactorServer::ResolveGitPath(const std::string &requested_path) const -> std::optional<GitTarget>
{
  auto abs = ResolveWorkspacePath(requested_path);
  if (!abs) return std::nullopt;
  auto repo_root = DetectRepoRoot();
  if (!repo_root) return std::nullopt;

  fs::path rel = fs::path(*abs).lexically_relative(fs::path(*repo_root));
  return GitTarget{*repo_root, rel.generic_string()};
}

// ---- fs.* ----

cJSON *RedactorServer::FsListDir(cJSON *params, cJSON *&error_out)
{
  std::string req_path = GetStringParam(params, "path", ".");
  auto resolved = ResolveWorkspacePath(req_path);
  if (!resolved) { error_out = MakeError(-32001, "Path escapes workspace root"); return nullptr; }
  if (!FS::IsDir(*resolved)) { error_out = MakeError(-32002, "Not a directory"); return nullptr; }

  fs::path canon_root = fs::weakly_canonical(fs::path(workspace_dir));

  cJSON *result = cJSON_CreateObject();
  cJSON *entries = cJSON_CreateArray();
  for (const FS::Entry &e : FS::ListDir(*resolved)) {
    cJSON *entry = cJSON_CreateObject();
    std::string rel = fs::path(e.path).lexically_relative(canon_root).generic_string();
    cJSON_AddStringToObject(entry, "path", rel.c_str());
    cJSON_AddBoolToObject(entry, "isDir", e.is_dir);
    cJSON_AddItemToArray(entries, entry);
  }
  cJSON_AddItemToObject(result, "entries", entries);
  return result;
}

cJSON *RedactorServer::FsReadFile(cJSON *params, cJSON *&error_out)
{
  std::string req_path = GetStringParam(params, "path");
  if (req_path.empty()) { error_out = MakeError(-32602, "Missing required param 'path'"); return nullptr; }
  auto resolved = ResolveWorkspacePath(req_path);
  if (!resolved) { error_out = MakeError(-32001, "Path escapes workspace root"); return nullptr; }

  auto data = FS::ReadRawFile(*resolved);
  if (!data) { error_out = MakeError(-32002, "File not found"); return nullptr; }

  cJSON *result = cJSON_CreateObject();
  cJSON_AddStringToObject(result, "path", req_path.c_str());
  cJSON_AddStringToObject(result, "content", Base64::Encode(*data).c_str());
  return result;
}

cJSON *RedactorServer::FsWriteFile(cJSON *params, cJSON *&error_out)
{
  std::string req_path = GetStringParam(params, "path");
  if (req_path.empty()) { error_out = MakeError(-32602, "Missing required param 'path'"); return nullptr; }
  std::string content_b64 = GetStringParam(params, "content");

  auto resolved = ResolveWorkspacePath(req_path);
  if (!resolved) { error_out = MakeError(-32001, "Path escapes workspace root"); return nullptr; }

  auto data = Base64::Decode(content_b64);
  if (!data) { error_out = MakeError(-32602, "'content' is not valid base64"); return nullptr; }

  if (!FS::WriteRawFile(*resolved, std::span<U8>(*data))) {
    error_out = MakeError(-32603, "Write failed");
    return nullptr;
  }

  cJSON *result = cJSON_CreateObject();
  cJSON_AddBoolToObject(result, "success", true);
  cJSON_AddStringToObject(result, "path", req_path.c_str());
  return result;
}

cJSON *RedactorServer::FsStat(cJSON *params, cJSON *&error_out)
{
  std::string req_path = GetStringParam(params, "path", ".");
  auto resolved = ResolveWorkspacePath(req_path);
  if (!resolved) { error_out = MakeError(-32001, "Path escapes workspace root"); return nullptr; }

  cJSON *result = cJSON_CreateObject();
  std::error_code ec;
  bool exists = fs::exists(*resolved, ec) && !ec;
  cJSON_AddBoolToObject(result, "exists", exists);
  if (exists) {
    cJSON_AddBoolToObject(result, "isDir", FS::IsDir(*resolved));
    if (auto mtime = FS::GetFileModTime(*resolved)) {
      cJSON_AddNumberToObject(result, "mtimeMs", (double)FileTimeToEpochMillis(*mtime));
    } else {
      cJSON_AddNullToObject(result, "mtimeMs");
    }
  }
  return result;
}

// ---- git.* ----

cJSON *RedactorServer::GitStatus(cJSON *, cJSON *&error_out)
{
  auto repo_root = DetectRepoRoot();
  if (!repo_root) { error_out = MakeError(-32003, "Not a git repository"); return nullptr; }

  cJSON *result = cJSON_CreateObject();
  cJSON_AddStringToObject(result, "repoRoot", repo_root->c_str());
  cJSON *files = cJSON_CreateArray();
  for (const GitFileStatus &f : GitService::GetStatus(*repo_root)) {
    cJSON *item = cJSON_CreateObject();
    cJSON_AddStringToObject(item, "path", f.path.c_str());
    cJSON_AddStringToObject(item, "state", GitStateToString(f.state));
    cJSON_AddBoolToObject(item, "staged", f.is_staged);
    cJSON_AddItemToArray(files, item);
  }
  cJSON_AddItemToObject(result, "files", files);
  return result;
}

cJSON *RedactorServer::GitDiff(cJSON *params, cJSON *&error_out)
{
  std::string req_path = GetStringParam(params, "path");
  if (req_path.empty()) { error_out = MakeError(-32602, "Missing required param 'path'"); return nullptr; }
  bool staged = GetBoolParam(params, "staged", false);

  auto target = ResolveGitPath(req_path);
  if (!target) { error_out = MakeError(-32003, "Not a git repository, or path escapes workspace root"); return nullptr; }

  cJSON *result = cJSON_CreateObject();
  cJSON_AddStringToObject(result, "diff", GitService::GetFileDiff(target->repo_root, target->rel_path, staged).c_str());
  return result;
}

cJSON *RedactorServer::GitCommits(cJSON *params, cJSON *&error_out)
{
  auto repo_root = DetectRepoRoot();
  if (!repo_root) { error_out = MakeError(-32003, "Not a git repository"); return nullptr; }
  int max_count = GetIntParam(params, "maxCount", 20);

  cJSON *result = cJSON_CreateObject();
  cJSON *commits = cJSON_CreateArray();
  for (const GitCommitInfo &c : GitService::GetCommits(*repo_root, max_count)) {
    cJSON *item = cJSON_CreateObject();
    cJSON_AddStringToObject(item, "hash", c.hash.c_str());
    cJSON_AddStringToObject(item, "shortHash", c.short_hash.c_str());
    cJSON_AddStringToObject(item, "author", c.author.c_str());
    cJSON_AddStringToObject(item, "date", c.date.c_str());
    cJSON_AddStringToObject(item, "summary", c.summary.c_str());
    cJSON_AddItemToArray(commits, item);
  }
  cJSON_AddItemToObject(result, "commits", commits);
  return result;
}

cJSON *RedactorServer::GitStage(cJSON *params, cJSON *&error_out)
{
  std::string req_path = GetStringParam(params, "path");
  if (req_path.empty()) { error_out = MakeError(-32602, "Missing required param 'path'"); return nullptr; }

  auto target = ResolveGitPath(req_path);
  if (!target) { error_out = MakeError(-32003, "Not a git repository, or path escapes workspace root"); return nullptr; }

  cJSON *result = cJSON_CreateObject();
  cJSON_AddBoolToObject(result, "success", GitService::StageFile(target->repo_root, target->rel_path));
  return result;
}

cJSON *RedactorServer::GitUnstage(cJSON *params, cJSON *&error_out)
{
  std::string req_path = GetStringParam(params, "path");
  if (req_path.empty()) { error_out = MakeError(-32602, "Missing required param 'path'"); return nullptr; }

  auto target = ResolveGitPath(req_path);
  if (!target) { error_out = MakeError(-32003, "Not a git repository, or path escapes workspace root"); return nullptr; }

  cJSON *result = cJSON_CreateObject();
  cJSON_AddBoolToObject(result, "success", GitService::UnstageFile(target->repo_root, target->rel_path));
  return result;
}

cJSON *RedactorServer::GitCommit(cJSON *params, cJSON *&error_out)
{
  std::string message = GetStringParam(params, "message");
  if (message.empty()) { error_out = MakeError(-32602, "Missing required param 'message'"); return nullptr; }

  auto repo_root = DetectRepoRoot();
  if (!repo_root) { error_out = MakeError(-32003, "Not a git repository"); return nullptr; }

  cJSON *result = cJSON_CreateObject();
  cJSON_AddBoolToObject(result, "success", GitService::Commit(*repo_root, message));
  return result;
}

// ---- lsp.* ----

cJSON *RedactorServer::LspOpen(cJSON *params, const std::string &connection_id, cJSON *&error_out)
{
  std::string req_path = GetStringParam(params, "path");
  if (req_path.empty()) { error_out = MakeError(-32602, "Missing required param 'path'"); return nullptr; }
  std::string content = GetStringParam(params, "content");

  auto resolved = ResolveWorkspacePath(req_path);
  if (!resolved) { error_out = MakeError(-32001, "Path escapes workspace root"); return nullptr; }

  std::lock_guard<std::mutex> lock(mtx);
  if (!lsp_service) lsp_service = Box<LspService>::Make(DefaultLspLaunches());

  LspClient *client = lsp_service->GetClient(*resolved);
  if (!client) {
    error_out = MakeError(-32005, "No language server configured for this file type");
    return nullptr;
  }

  client->SendOpenFile({*resolved, content});

  std::string session_id = GenerateServerToken();
  Box<LspSession> session = Box<LspSession>::Make();
  session->connection_id = connection_id;
  session->path = *resolved;
  session->uri = NormalizePath(*resolved);
  session->client = client;

  cJSON *result = cJSON_CreateObject();
  cJSON_AddStringToObject(result, "sessionId", session_id.c_str());
  cJSON_AddStringToObject(result, "languageId", client->language_id.c_str());
  lsp_sessions.emplace(std::move(session_id), std::move(session));
  return result;
}

cJSON *RedactorServer::LspChange(cJSON *params, cJSON *&error_out)
{
  std::string session_id = GetStringParam(params, "sessionId");
  if (session_id.empty()) { error_out = MakeError(-32602, "Missing required param 'sessionId'"); return nullptr; }
  std::string content = GetStringParam(params, "content");

  std::lock_guard<std::mutex> lock(mtx);
  auto it = lsp_sessions.find(session_id);
  if (it == lsp_sessions.end()) { error_out = MakeError(-32006, "Unknown session"); return nullptr; }

  // Whole-document replace (LspClient::SendChangeFile), not incremental
  // ranges (SendEditFile) — simpler to get right over a network protocol,
  // at the cost of resending the full buffer on every keystroke-driven
  // change. Fine for v1; worth revisiting if that proves too chatty.
  it->second->client->SendChangeFile({it->second->path, content});

  cJSON *result = cJSON_CreateObject();
  cJSON_AddBoolToObject(result, "success", true);
  return result;
}

cJSON *RedactorServer::LspClose(cJSON *params, cJSON *&error_out)
{
  std::string session_id = GetStringParam(params, "sessionId");
  if (session_id.empty()) { error_out = MakeError(-32602, "Missing required param 'sessionId'"); return nullptr; }

  std::lock_guard<std::mutex> lock(mtx);
  auto it = lsp_sessions.find(session_id);
  if (it == lsp_sessions.end()) { error_out = MakeError(-32006, "Unknown session"); return nullptr; }

  it->second->client->SendCloseFile({it->second->path, ""});
  lsp_sessions.erase(it);

  cJSON *result = cJSON_CreateObject();
  cJSON_AddBoolToObject(result, "success", true);
  return result;
}

cJSON *RedactorServer::LspDiagnostics(cJSON *params, cJSON *&error_out)
{
  std::string session_id = GetStringParam(params, "sessionId");
  if (session_id.empty()) { error_out = MakeError(-32602, "Missing required param 'sessionId'"); return nullptr; }

  std::lock_guard<std::mutex> lock(mtx);
  auto it = lsp_sessions.find(session_id);
  if (it == lsp_sessions.end()) { error_out = MakeError(-32006, "Unknown session"); return nullptr; }

  // Pull, not push (matches doc §3's v1 file-watching decision): diagnostics
  // are published asynchronously by the language server and just accumulate
  // in client->diagnostics as LspService::Update() drains them (see
  // PumpSessions); reading the current set here needs no wait/round trip.
  cJSON *result = cJSON_CreateObject();
  cJSON *diags = cJSON_CreateArray();
  for (const LspDiagnostic &d : it->second->client->diagnostics) {
    if (d.uri != it->second->uri) continue;
    cJSON *item = cJSON_CreateObject();
    cJSON_AddStringToObject(item, "message", d.msg.c_str());
    cJSON_AddNumberToObject(item, "lineStart", (double)d.line_start);
    cJSON_AddNumberToObject(item, "lineEnd", (double)d.line_end);
    cJSON_AddNumberToObject(item, "colStart", (double)d.col_start);
    cJSON_AddNumberToObject(item, "colEnd", (double)d.col_end);
    cJSON_AddNumberToObject(item, "severity", d.severity);
    cJSON_AddItemToArray(diags, item);
  }
  cJSON_AddItemToObject(result, "diagnostics", diags);
  return result;
}

cJSON *RedactorServer::LspAttach(cJSON *params, const std::string &connection_id, cJSON *&error_out)
{
  std::string session_id = GetStringParam(params, "sessionId");
  if (session_id.empty()) { error_out = MakeError(-32602, "Missing required param 'sessionId'"); return nullptr; }

  std::lock_guard<std::mutex> lock(mtx);
  auto it = lsp_sessions.find(session_id);
  if (it == lsp_sessions.end()) {
    error_out = MakeError(-32006, "Unknown session (never existed, or its grace period expired)");
    return nullptr;
  }

  it->second->connection_id = connection_id;
  it->second->orphaned = false;

  cJSON *result = cJSON_CreateObject();
  cJSON_AddBoolToObject(result, "success", true);
  cJSON_AddStringToObject(result, "path", it->second->path.c_str());
  cJSON_AddStringToObject(result, "languageId", it->second->client->language_id.c_str());
  return result;
}

void RedactorServer::OnConnectionClosed(const std::string &connection_id)
{
  if (connection_id.empty()) return;
  std::lock_guard<std::mutex> lock(mtx);
  auto now = std::chrono::steady_clock::now();
  for (auto &pair : lsp_sessions) {
    if (pair.second->connection_id == connection_id) {
      pair.second->orphaned = true;
      pair.second->orphaned_at = now;
      pair.second->connection_id.clear();
    }
  }
}

void RedactorServer::PumpSessions()
{
  std::lock_guard<std::mutex> lock(mtx);
  if (lsp_service) lsp_service->Update();

  auto now = std::chrono::steady_clock::now();
  for (auto it = lsp_sessions.begin(); it != lsp_sessions.end(); ) {
    auto grace_elapsed = std::chrono::duration_cast<std::chrono::seconds>(now - it->second->orphaned_at).count();
    if (it->second->orphaned && grace_elapsed >= kLspSessionGraceSeconds) {
      Doctor::LogInfo("RedactorServer: lsp session %s past its grace period, closing", it->first.c_str());
      it->second->client->SendCloseFile({it->second->path, ""});
      it = lsp_sessions.erase(it);
    } else {
      ++it;
    }
  }
}

// ---- dispatch ----

std::string RedactorServer::HandleJsonRpc(const std::string &raw_json, const std::string &connection_id)
{
  cJSON *req = cJSON_Parse(raw_json.c_str());
  if (!req) {
    return "{\"jsonrpc\":\"2.0\",\"error\":{\"code\":-32700,\"message\":\"Parse error\"},\"id\":null}";
  }

  cJSON *id_item = cJSON_GetObjectItem(req, "id");
  cJSON *method_item = cJSON_GetObjectItem(req, "method");
  cJSON *params_item = cJSON_GetObjectItem(req, "params");
  std::string method = (method_item && cJSON_IsString(method_item)) ? method_item->valuestring : "";

  // JSON-RPC 2.0: a request with no "id" is a notification, never answered.
  if (!id_item) {
    cJSON_Delete(req);
    return "";
  }

  cJSON *resp = cJSON_CreateObject();
  cJSON_AddStringToObject(resp, "jsonrpc", "2.0");
  if (cJSON_IsNumber(id_item)) cJSON_AddNumberToObject(resp, "id", id_item->valuedouble);
  else if (cJSON_IsString(id_item)) cJSON_AddStringToObject(resp, "id", id_item->valuestring);
  else cJSON_AddNullToObject(resp, "id");

  cJSON *error = nullptr;
  cJSON *result = nullptr;

  if (method == "fs.listDir") result = FsListDir(params_item, error);
  else if (method == "fs.readFile") result = FsReadFile(params_item, error);
  else if (method == "fs.writeFile") result = FsWriteFile(params_item, error);
  else if (method == "fs.stat") result = FsStat(params_item, error);
  else if (method == "git.status") result = GitStatus(params_item, error);
  else if (method == "git.diff") result = GitDiff(params_item, error);
  else if (method == "git.commits") result = GitCommits(params_item, error);
  else if (method == "git.stage") result = GitStage(params_item, error);
  else if (method == "git.unstage") result = GitUnstage(params_item, error);
  else if (method == "git.commit") result = GitCommit(params_item, error);
  else if (method == "lsp.open") result = LspOpen(params_item, connection_id, error);
  else if (method == "lsp.change") result = LspChange(params_item, error);
  else if (method == "lsp.close") result = LspClose(params_item, error);
  else if (method == "lsp.diagnostics") result = LspDiagnostics(params_item, error);
  else if (method == "lsp.attach") result = LspAttach(params_item, connection_id, error);
  else error = MakeError(-32601, "Method not found");

  if (error) cJSON_AddItemToObject(resp, "error", error);
  else cJSON_AddItemToObject(resp, "result", result ? result : cJSON_CreateObject());

  char *output_str = cJSON_PrintUnformatted(resp);
  std::string response_payload = output_str ? output_str : "{}";
  if (output_str) free(output_str);

  cJSON_Delete(req);
  cJSON_Delete(resp);
  return response_payload;
}
