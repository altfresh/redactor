#include "RedactorServer.hpp"
#include "LSP/JsonWriter.hpp"
#include "Basics/FS.hpp"
#include "Basics/WorkspaceFs.hpp"
#include "Basics/QueryParam.hpp"
#include "Basics/SameToken.hpp"
#include "Basics/Base64.hpp"
#include "Services/GitService.hpp"
#include "LSP/LspClient.hpp"
#include "Basics/RefCnt.hpp"
#include "DAP/DapClient.hpp"
#include "Doctor/Doctor.hpp"
#include "cJSON.h"

#include <cctype>
#include <chrono>
#include <filesystem>
#include <random>
#include <sstream>
#include <iomanip>
#include <thread>
#include <utility>

#ifdef _WIN32
#include <process.h>
#else
#include <unistd.h>
#endif

#if !defined(REDACTOR_WEB)
#include <ixwebsocket/IXHttpServer.h>
#include <ixwebsocket/IXNetSystem.h>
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

static const char *DapSessionStateToString(DapSessionState s)
{
  switch (s) {
    case DapSessionState::IDLE:         return "idle";
    case DapSessionState::INITIALIZING: return "initializing";
    case DapSessionState::RUNNING:      return "running";
    case DapSessionState::PAUSED:       return "paused";
    case DapSessionState::STOPPED:      return "stopped";
  }
  return "unknown";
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

// ---- lsp.complete/hover/definition/rename: send functions for
// RedactorServer::LspRequestAndWait. Each sends its request and, once the
// answer comes, hands `reply` the lsp.* result built from it. No owner: a
// request from one session never supersedes another's.

static UZ LspSendCompleteReq(LspClient *client, const std::string &path, cJSON *params, LspReply reply)
{
  return client->SendReqComplete({path, (I64)GetIntParam(params, "line", 0), (I64)GetIntParam(params, "column", 0)},
    nullptr, [reply](std::vector<LspCompletion> completions) {
      cJSON *result = cJSON_CreateObject();
      cJSON *items = cJSON_CreateArray();
      for (const LspCompletion &c : completions) {
        cJSON *item = cJSON_CreateObject();
        cJSON_AddStringToObject(item, "label", c.label.c_str());
        cJSON_AddStringToObject(item, "insertText", c.insert_text.c_str());
        if (c.has_text_edit) {
          cJSON *edit = cJSON_CreateObject();
          cJSON_AddNumberToObject(edit, "startLine", c.edit_start_line);
          cJSON_AddNumberToObject(edit, "startCol", c.edit_start_col);
          cJSON_AddNumberToObject(edit, "endLine", c.edit_end_line);
          cJSON_AddNumberToObject(edit, "endCol", c.edit_end_col);
          cJSON_AddStringToObject(edit, "newText", c.edit_new_text.c_str());
          cJSON_AddItemToObject(item, "textEdit", edit);
        }
        cJSON_AddItemToArray(items, item);
      }
      cJSON_AddItemToObject(result, "items", items);
      reply(result);
    });
}

static UZ LspSendHoverReq(LspClient *client, const std::string &path, cJSON *params, LspReply reply)
{
  return client->SendReqHover({path, (I64)GetIntParam(params, "line", 0), (I64)GetIntParam(params, "column", 0)},
    nullptr, [reply](std::optional<LspHoverInfo> hover) {
      cJSON *result = cJSON_CreateObject();
      if (hover) {
        cJSON_AddStringToObject(result, "text", hover->text.c_str());
        cJSON_AddNumberToObject(result, "line", hover->line);
        cJSON_AddNumberToObject(result, "column", hover->column);
      } else {
        cJSON_AddNullToObject(result, "text");
      }
      reply(result);
    });
}

static UZ LspSendDefinitionReq(LspClient *client, const std::string &path, cJSON *params, LspReply reply)
{
  return client->SendReqDefinition({path, (I64)GetIntParam(params, "line", 0), (I64)GetIntParam(params, "column", 0)},
    nullptr, [reply](std::optional<LspDefinitionResult> definition) {
      cJSON *result = cJSON_CreateObject();
      if (definition) {
        cJSON_AddStringToObject(result, "path", definition->path.c_str());
        cJSON_AddNumberToObject(result, "line", definition->line);
        cJSON_AddNumberToObject(result, "column", definition->column);
      } else {
        cJSON_AddNullToObject(result, "path");
      }
      reply(result);
    });
}

static UZ LspSendRenameReq(LspClient *client, const std::string &path, cJSON *params, LspReply reply)
{
  // new_name outlives this call (still in scope on the caller's stack),
  // so binding LspClientMsgReqRename::new_name (a string_view) to it is
  // safe — SendReqRename consumes it synchronously, before returning.
  std::string new_name = GetStringParam(params, "newName");
  return client->SendReqRename({path, (I64)GetIntParam(params, "line", 0), (I64)GetIntParam(params, "column", 0), new_name},
    nullptr, [reply](const std::optional<LspWorkspaceEdit> &rename) {
      cJSON *result = cJSON_CreateObject();
      cJSON_AddBoolToObject(result, "available", rename.has_value());
      cJSON *changes = cJSON_CreateArray();
      if (rename) {
        for (auto &[file_path, edits] : rename->changes) {
          cJSON *file_item = cJSON_CreateObject();
          cJSON_AddStringToObject(file_item, "path", file_path.c_str());
          cJSON *edits_arr = cJSON_CreateArray();
          for (const LspTextEdit &e : edits) {
            cJSON *edit = cJSON_CreateObject();
            cJSON_AddNumberToObject(edit, "startLine", e.start_line);
            cJSON_AddNumberToObject(edit, "startCol", e.start_col);
            cJSON_AddNumberToObject(edit, "endLine", e.end_line);
            cJSON_AddNumberToObject(edit, "endCol", e.end_col);
            cJSON_AddStringToObject(edit, "newText", e.new_text.c_str());
            cJSON_AddItemToArray(edits_arr, edit);
          }
          cJSON_AddItemToObject(file_item, "edits", edits_arr);
          cJSON_AddItemToArray(changes, file_item);
        }
      }
      cJSON_AddItemToObject(result, "changes", changes);
      reply(result);
    });
}

RedactorServer::RedactorServer() = default;

RedactorServer::~RedactorServer()
{
  Stop();
}

bool RedactorServer::IsUsableToken(std::string_view token)
{
  if (token.size() < kMinTokenLength) return false;
  for (char c : token) {
    bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')
           || c == '-' || c == '.' || c == '_' || c == '~';
    if (!ok) return false;
  }
  return true;
}

// Lowercase, without a trailing "/": origins compare case-insensitively.
static auto NormalizeOrigin(std::string_view origin) -> std::string
{
  std::string out(origin);
  for (char &c : out) c = (char)std::tolower((unsigned char)c);
  if (!out.empty() && out.back() == '/') out.pop_back();
  return out;
}

// Splits a normalized "scheme://host[:port]" into scheme and host; false if
// it isn't that shape. An IPv6 host keeps its brackets ("[::1]").
static bool SplitOrigin(const std::string &origin, std::string &scheme, std::string &host)
{
  UZ sep = origin.find("://");
  if (sep == std::string::npos || sep == 0) return false;
  scheme = origin.substr(0, sep);
  std::string rest = origin.substr(sep + 3);
  UZ host_end;
  if (!rest.empty() && rest[0] == '[') {
    UZ close = rest.find(']');
    if (close == std::string::npos) return false;
    host_end = close + 1;
  } else {
    host_end = rest.find(':');
    if (host_end == std::string::npos) host_end = rest.size();
  }
  host = rest.substr(0, host_end);
  if (host.empty() || host == "[]") return false;
  std::string port = rest.substr(host_end);
  if (port.empty()) return true;
  if (port[0] != ':' || port.size() == 1 || port.size() > 6) return false;
  for (UZ i = 1; i < port.size(); i++) {
    if (port[i] < '0' || port[i] > '9') return false;
  }
  return true;
}

bool RedactorServer::IsUsableOrigin(std::string_view origin)
{
  std::string scheme, host;
  if (!SplitOrigin(NormalizeOrigin(origin), scheme, host)) return false;
  if (scheme != "http" && scheme != "https") return false;
  for (char c : host) {
    bool ok = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '.'
           || c == '[' || c == ']' || c == ':';
    if (!ok) return false;
  }
  return true;
}

bool RedactorServer::OriginAllowed(std::optional<std::string_view> origin) const
{
  if (!origin) return true;
  std::string norm = NormalizeOrigin(*origin);
  if (norm.rfind("ws://", 0) == 0 || norm.rfind("wss://", 0) == 0) return true;
  if (!allowed_origins.empty()) {
    for (const std::string &allowed : allowed_origins) {
      if (NormalizeOrigin(allowed) == norm) return true;
    }
    return false;
  }
  std::string scheme, origin_host;
  if (!SplitOrigin(norm, scheme, origin_host)) return false;
  if (scheme != "http" && scheme != "https") return false;
  return origin_host == "127.0.0.1" || origin_host == "localhost" || origin_host == "[::1]";
}

auto RedactorServer::PresetToken(const std::string &token_file, std::string &error) -> std::optional<std::string>
{
  std::string given;
  std::string from;
  if (!token_file.empty()) {
    auto content = FS::Local::ReadRawFileString(token_file);
    if (!content) {
      error = "can't read the token file " + token_file;
      return std::nullopt;
    }
    // The first line: `echo token > file` leaves a newline behind.
    given = content->substr(0, content->find_first_of("\r\n"));
    from = "the token file " + token_file;
  } else if (const char *env = getenv(kTokenEnv)) {
    given = env;
    from = std::string("$") + kTokenEnv;
    if (given.empty()) return std::string(); // set but empty: same as unset
  } else {
    return std::string();
  }
  if (!IsUsableToken(given)) {
    error = "the token in " + from + " must be at least " + std::to_string(kMinTokenLength)
          + " characters, only letters, digits and -._~";
    return std::nullopt;
  }
  return given;
}

int RedactorServer::HttpStatusFor(const std::string &method, const std::string &uri, std::string &body_out) const
{
  std::string path = uri.substr(0, uri.find('?'));
  if ((method == "GET" || method == "HEAD") && path == "/health" && this->running) {
    body_out = "ok\n";
    return 200;
  }
  body_out = "not found\n";
  return 404;
}

bool RedactorServer::Start(const std::string &ws_dir, int explicit_port,
                           const std::string &listen_host, const std::string &preset_token)
{
  std::lock_guard<std::mutex> lock(mtx);
  if (running) return true;

  if (!preset_token.empty() && !IsUsableToken(preset_token)) {
    Doctor::LogError("RedactorServer: the given token is too short or has characters a URL can't carry");
    return false;
  }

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

  this->token = preset_token.empty() ? GenerateServerToken() : preset_token;
  this->host = listen_host.empty() ? std::string(kLoopbackHost) : listen_host;

#if !defined(REDACTOR_WEB)
  int listen_port = (explicit_port > 0) ? explicit_port : ix::getFreePort();
  int family = this->host.find(':') != std::string::npos ? AF_INET6 : AF_INET;
  server = Box<ix::HttpServer>::Make(listen_port, this->host,
                                     ix::SocketServer::kDefaultTcpBacklog,
                                     ix::SocketServer::kDefaultMaxConnections, family);
  auto res = server->listen();
  if (!res.first) {
    Doctor::LogError("RedactorServer: Failed to listen on %s:%d: %s", this->host.c_str(), listen_port, res.second.c_str());
    server = Box<ix::HttpServer>();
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
    // The lockfile holds the auth token: only this user may read it.
    std::string dir = home_dir + "/.redactor/server";
    if (FS::Local::CreatePrivateDir(dir)) {
      lockfile_path = dir + "/" + std::to_string(port) + ".lock";

      JsonDocument root_doc(cJSON_CreateObject());
      cJSON *root = root_doc.root;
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

      if (auto s = JsonPrint(root)) {
        FS::Local::WritePrivateFile(lockfile_path, {(U8*)s->data(), s->size()});
      }
    }
  }

  // Unlike ClaudeBridge (one active_client, last connection wins — it's a
  // side-channel into one running editor), this server IS the backend for
  // the UI: every connected browser tab/window needs to keep working
  // independently, so all connections that pass the token check stay live.
  // Requests that don't ask for a WebSocket: a health check for whatever
  // runs the server (a container runtime, a proxy). Reads only `running`,
  // which Start sets before the first connection can be served.
  server->setOnConnectionCallback([this](ix::HttpRequestPtr request,
                                         std::shared_ptr<ix::ConnectionState>) -> ix::HttpResponsePtr {
    std::string body;
    int status = this->HttpStatusFor(request->method, request->uri, body);
    ix::WebSocketHttpHeaders headers;
    headers["Content-Type"] = "text/plain";
    if (request->method == "HEAD") body.clear();
    return std::make_shared<ix::HttpResponse>(status, status == 200 ? "OK" : "Not Found",
                                              ix::HttpErrorCode::Ok, headers, body);
  });

  // HttpServer's own setOnConnectionCallback (above) hides this one.
  server->ix::WebSocketServer::setOnConnectionCallback([this](std::weak_ptr<ix::WebSocket> weak_ws,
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
        // Browser pages from other sites are turned away first (see
        // OriginAllowed); the origin isn't a secret, so it is logged.
        std::optional<std::string_view> origin;
        auto origin_it = msg->openInfo.headers.find("Origin");
        if (origin_it != msg->openInfo.headers.end()) origin = origin_it->second;
        if (!this->OriginAllowed(origin)) {
          Doctor::LogError("RedactorServer: rejecting connection, origin not allowed: %s",
                           std::string(*origin).c_str());
          ws_conn->close(4003, "Origin not allowed");
          return;
        }
        // The parameter must be named exactly "token" and appear once.
        auto supplied = QueryParam(msg->openInfo.uri, "token");
        if (!supplied || !SameToken(*supplied, this->token)) {
          Doctor::LogError("RedactorServer: rejecting connection, token mismatch");
          ws_conn->close(4001, "Unauthorized token");
          return;
        }
        Doctor::LogInfo("RedactorServer: connection accepted");
        {
          std::lock_guard<std::mutex> connections_lock(this->mtx);
          this->connections[connection_id] = weak_ws;
        }
      } else if (msg->type == ix::WebSocketMessageType::Message) {
        // close() on a rejected handshake is asynchronous: frames a client
        // sent along with the upgrade still arrive here. Only a connection
        // that passed the checks above is in `connections`; any other
        // frame is dropped unread.
        bool accepted;
        {
          std::lock_guard<std::mutex> connections_lock(this->mtx);
          accepted = this->connections.count(connection_id) != 0;
        }
        if (!accepted) return;
        if (msg->binary) {
          std::string resp = this->HandleBinary(msg->str);
          if (!resp.empty()) {
            ws_conn->sendBinary(resp);
          }
        } else {
          std::string response = this->HandleJsonRpc(msg->str, connection_id);
          if (!response.empty()) {
            ws_conn->sendText(response);
          }
        }
      } else if (msg->type == ix::WebSocketMessageType::Close) {
        Doctor::LogInfo("RedactorServer: connection closed, code=%d reason=%s",
                         (int)msg->closeInfo.code, msg->closeInfo.reason.c_str());
        {
          std::lock_guard<std::mutex> connections_lock(this->mtx);
          this->connections.erase(connection_id);
        }
        this->OnConnectionClosed(connection_id);
      } else if (msg->type == ix::WebSocketMessageType::Error) {
        Doctor::LogError("RedactorServer: connection error: %s", msg->errorInfo.reason.c_str());
      }
    });
  });

  // Before start(): the health check reads it from the server's threads.
  this->running = true;
  server->start();
#else
  this->running = true;
#endif

  Doctor::LogInfo("RedactorServer: Started on %s:%d, workspace=%s", this->host.c_str(), this->port, this->workspace_dir.c_str());
  if (this->host != kLoopbackHost && this->host != "::1" && this->host != "localhost") {
    Doctor::LogInfo("RedactorServer: listening beyond this machine without encryption; put a proxy that adds TLS in front");
  }
  return true;
}

void RedactorServer::Stop()
{
  {
    std::lock_guard<std::mutex> lock(mtx);
    if (!running) return;
    this->running = false;
  }

#if !defined(REDACTOR_WEB)
  // Its destructor stops it; not stop() first as well (see ClaudeBridge::Stop).
  server = Box<ix::HttpServer>();
#endif

  std::lock_guard<std::mutex> lock(mtx);

  // Destroying every entry in lsp_services tears down every spawned
  // language-server process (~LspClient's JsonRpc member detaches its I/O
  // thread, which exits and kills the child once it sees the queue go
  // away) — the same path RedactorApp's own shutdown already relies on.
  // No per-session didClose needed first; the whole server is going away.
  lsp_sessions.clear();
  lsp_services.clear();
  // ~DapSession's Box<DapService> calls StopDebugging() (kills the
  // debuggee + adapter); ~TermSession's Box<Teletype> kills the shell
  // (SIGHUP/SIGTERM/SIGKILL escalation, see Teletype_Unix.cpp).
  dap_sessions.clear();
  term_sessions.clear();
#if !defined(REDACTOR_WEB)
  connections.clear();
#endif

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

auto RedactorServer::ResolveWorkspaceEntry(const std::string &requested_path) const -> std::optional<std::string>
{
  fs::path req(requested_path);
  if (!req.has_filename()) req = req.parent_path(); // "dir/"
  fs::path name = req.filename();
  if (name.empty() || name == "." || name == "..") return std::nullopt;
  auto folder = ResolveWorkspacePath(req.has_parent_path() ? req.parent_path().string() : ".");
  if (!folder) return std::nullopt;
  return (fs::path(*folder) / name).string();
}

auto RedactorServer::DetectRepoRoot() const -> std::optional<std::string>
{
  return GitService::Local::DetectRepo(workspace_dir);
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
  if (!WorkspaceFs::Relative(workspace_dir, req_path)) { error_out = MakeError(-32001, "Path escapes workspace root"); return nullptr; }
  auto listing = WorkspaceFs::ListDir(workspace_dir, req_path);
  if (!listing) { error_out = MakeError(-32002, "Not a directory"); return nullptr; }

  cJSON *result = cJSON_CreateObject();
  cJSON *entries = cJSON_CreateArray();
  for (const FS::Entry &e : *listing) {
    cJSON *entry = cJSON_CreateObject();
    cJSON_AddStringToObject(entry, "path", e.path.c_str());
    cJSON_AddBoolToObject(entry, "isDir", e.is_dir);
    cJSON_AddBoolToObject(entry, "isSymlink", e.is_symlink);
    cJSON_AddItemToArray(entries, entry);
  }
  cJSON_AddItemToObject(result, "entries", entries);
  return result;
}

cJSON *RedactorServer::FsReadFile(cJSON *params, cJSON *&error_out)
{
  std::string req_path = GetStringParam(params, "path");
  if (req_path.empty()) { error_out = MakeError(-32602, "Missing required param 'path'"); return nullptr; }
  if (!WorkspaceFs::Relative(workspace_dir, req_path)) { error_out = MakeError(-32001, "Path escapes workspace root"); return nullptr; }

  // With "offset" or "length": that piece only, and the file's "size".
  cJSON *offset = cJSON_GetObjectItem(params, "offset");
  cJSON *length = cJSON_GetObjectItem(params, "length");
  bool ranged = (offset && cJSON_IsNumber(offset)) || (length && cJSON_IsNumber(length));
  std::optional<U64> size = ranged ? WorkspaceFs::FileSize(workspace_dir, req_path) : std::nullopt;
  auto data = !ranged ? WorkspaceFs::ReadFile(workspace_dir, req_path)
            : size ? WorkspaceFs::ReadRange(workspace_dir, req_path,
                                              offset && cJSON_IsNumber(offset) ? (U64)offset->valuedouble : 0,
                                              length && cJSON_IsNumber(length) ? (U64)length->valuedouble : *size)
            : std::nullopt;
  if (!data) { error_out = MakeError(-32002, "File not found"); return nullptr; }

  cJSON *result = cJSON_CreateObject();
  cJSON_AddStringToObject(result, "path", req_path.c_str());
  cJSON_AddStringToObject(result, "content", Base64::Encode(*data).c_str());
  if (size) cJSON_AddNumberToObject(result, "size", (double)*size);
  return result;
}

cJSON *RedactorServer::FsWriteFile(cJSON *params, cJSON *&error_out)
{
  std::string req_path = GetStringParam(params, "path");
  if (req_path.empty()) { error_out = MakeError(-32602, "Missing required param 'path'"); return nullptr; }
  std::string content_b64 = GetStringParam(params, "content");

  if (!WorkspaceFs::Relative(workspace_dir, req_path)) { error_out = MakeError(-32001, "Path escapes workspace root"); return nullptr; }

  auto data = Base64::Decode(content_b64);
  if (!data) { error_out = MakeError(-32602, "'content' is not valid base64"); return nullptr; }

  if (!WorkspaceFs::WriteFile(workspace_dir, req_path, std::span<const U8>(*data))) {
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
  // "noFollow": only whether there is an entry, be it a symlink that leads
  // nowhere or out of the workspace.
  if (GetBoolParam(params, "noFollow", false)) {
    auto entry = ResolveWorkspaceEntry(req_path);
    if (!entry) { error_out = MakeError(-32001, "Path escapes workspace root"); return nullptr; }
    cJSON *result = cJSON_CreateObject();
    cJSON_AddBoolToObject(result, "exists", FS::Local::Exists(*entry));
    return result;
  }
  auto st = WorkspaceFs::StatPath(workspace_dir, req_path);
  if (!st) { error_out = MakeError(-32001, "Path escapes workspace root"); return nullptr; }

  cJSON *result = cJSON_CreateObject();
  cJSON_AddBoolToObject(result, "exists", st->exists);
  if (st->exists) {
    cJSON_AddBoolToObject(result, "isDir", st->is_dir);
    cJSON_AddBoolToObject(result, "isSymlink", st->is_symlink);
    if (st->mtime_ms) {
      cJSON_AddNumberToObject(result, "mtimeMs", (double)*st->mtime_ms);
    } else {
      cJSON_AddNullToObject(result, "mtimeMs");
    }
  }
  return result;
}

static cJSON *FsOutcome(const std::string &error, cJSON *&error_out)
{
  if (!error.empty()) { error_out = MakeError(-32603, error); return nullptr; }
  cJSON *result = cJSON_CreateObject();
  cJSON_AddBoolToObject(result, "success", true);
  return result;
}

cJSON *RedactorServer::FsCreateDir(cJSON *params, cJSON *&error_out)
{
  auto entry = ResolveWorkspaceEntry(GetStringParam(params, "path"));
  if (!entry) { error_out = MakeError(-32001, "Path escapes workspace root"); return nullptr; }
  return FsOutcome(FS::Local::CreateDir(*entry), error_out);
}

cJSON *RedactorServer::FsRename(cJSON *params, cJSON *&error_out)
{
  auto from = ResolveWorkspaceEntry(GetStringParam(params, "from"));
  auto to = ResolveWorkspaceEntry(GetStringParam(params, "to"));
  if (!from || !to) { error_out = MakeError(-32001, "Path escapes workspace root"); return nullptr; }
  return FsOutcome(FS::Local::Rename(*from, *to), error_out);
}

cJSON *RedactorServer::FsCopy(cJSON *params, cJSON *&error_out)
{
  auto from = ResolveWorkspaceEntry(GetStringParam(params, "from"));
  auto to = ResolveWorkspaceEntry(GetStringParam(params, "to"));
  if (!from || !to) { error_out = MakeError(-32001, "Path escapes workspace root"); return nullptr; }
  // Following a symlink could bring in files from outside the workspace.
  return FsOutcome(FS::Local::CopyKeepingLinks(*from, *to), error_out);
}

cJSON *RedactorServer::FsRemove(cJSON *params, cJSON *&error_out)
{
  auto entry = ResolveWorkspaceEntry(GetStringParam(params, "path"));
  if (!entry) { error_out = MakeError(-32001, "Path escapes workspace root"); return nullptr; }
  return FsOutcome(FS::Local::Remove(*entry), error_out);
}

// ---- git.* ----

cJSON *RedactorServer::GitStatus(cJSON *, cJSON *&error_out)
{
  auto repo_root = DetectRepoRoot();
  if (!repo_root) { error_out = MakeError(-32003, "Not a git repository"); return nullptr; }

  cJSON *result = cJSON_CreateObject();
  cJSON_AddStringToObject(result, "repoRoot", repo_root->c_str());
  cJSON *files = cJSON_CreateArray();
  for (const GitFileStatus &f : GitService::Local::GetStatus(*repo_root)) {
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
  cJSON_AddStringToObject(result, "diff", GitService::Local::GetFileDiff(target->repo_root, target->rel_path, staged).c_str());
  return result;
}

cJSON *RedactorServer::GitCommits(cJSON *params, cJSON *&error_out)
{
  auto repo_root = DetectRepoRoot();
  if (!repo_root) { error_out = MakeError(-32003, "Not a git repository"); return nullptr; }
  int max_count = GetIntParam(params, "maxCount", 20);

  cJSON *result = cJSON_CreateObject();
  cJSON *commits = cJSON_CreateArray();
  for (const GitCommitInfo &c : GitService::Local::GetCommits(*repo_root, max_count)) {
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
  cJSON_AddBoolToObject(result, "success", GitService::Local::StageFile(target->repo_root, target->rel_path));
  return result;
}

cJSON *RedactorServer::GitUnstage(cJSON *params, cJSON *&error_out)
{
  std::string req_path = GetStringParam(params, "path");
  if (req_path.empty()) { error_out = MakeError(-32602, "Missing required param 'path'"); return nullptr; }

  auto target = ResolveGitPath(req_path);
  if (!target) { error_out = MakeError(-32003, "Not a git repository, or path escapes workspace root"); return nullptr; }

  cJSON *result = cJSON_CreateObject();
  cJSON_AddBoolToObject(result, "success", GitService::Local::UnstageFile(target->repo_root, target->rel_path));
  return result;
}

cJSON *RedactorServer::GitCommit(cJSON *params, cJSON *&error_out)
{
  std::string message = GetStringParam(params, "message");
  if (message.empty()) { error_out = MakeError(-32602, "Missing required param 'message'"); return nullptr; }

  auto repo_root = DetectRepoRoot();
  if (!repo_root) { error_out = MakeError(-32003, "Not a git repository"); return nullptr; }

  cJSON *result = cJSON_CreateObject();
  cJSON_AddBoolToObject(result, "success", GitService::Local::Commit(*repo_root, message));
  return result;
}

cJSON *RedactorServer::GitBranches(cJSON *, cJSON *&error_out)
{
  auto repo_root = DetectRepoRoot();
  if (!repo_root) { error_out = MakeError(-32003, "Not a git repository"); return nullptr; }

  std::string current_branch;
  auto branches = GitService::Local::GetBranches(*repo_root, current_branch);

  cJSON *result = cJSON_CreateObject();
  cJSON_AddStringToObject(result, "currentBranch", current_branch.c_str());
  cJSON *b_arr = cJSON_CreateArray();
  for (const auto &b : branches) {
    cJSON_AddItemToArray(b_arr, cJSON_CreateString(b.c_str()));
  }
  cJSON_AddItemToObject(result, "branches", b_arr);
  return result;
}

cJSON *RedactorServer::GitSwitchBranch(cJSON *params, cJSON *&error_out)
{
  std::string branch = GetStringParam(params, "branch");
  if (branch.empty()) { error_out = MakeError(-32602, "Missing required param 'branch'"); return nullptr; }

  auto repo_root = DetectRepoRoot();
  if (!repo_root) { error_out = MakeError(-32003, "Not a git repository"); return nullptr; }

  cJSON *result = cJSON_CreateObject();
  cJSON_AddBoolToObject(result, "success", GitService::Local::SwitchBranch(*repo_root, branch));
  return result;
}

cJSON *RedactorServer::GitStageAll(cJSON *, cJSON *&error_out)
{
  auto repo_root = DetectRepoRoot();
  if (!repo_root) { error_out = MakeError(-32003, "Not a git repository"); return nullptr; }

  cJSON *result = cJSON_CreateObject();
  cJSON_AddBoolToObject(result, "success", GitService::Local::StageAll(*repo_root));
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
  Box<LspService> &service = lsp_services[connection_id]; // default-constructs an empty Box the first time
  if (!service) service = Box<LspService>::Make(custom_lsp_launches.empty() ? DefaultLspLaunches() : custom_lsp_launches);

  LspClient *client = service->GetClient(*resolved);
  if (!client) {
    error_out = MakeError(-32005, "No language server configured for this file type");
    return nullptr;
  }

  bool relay = cJSON_IsTrue(cJSON_GetObjectItem(params, "relay"));
  if (relay) {
    // The client's own LspClient sends its didOpen (and everything after)
    // through lsp.send; just make sure answers to relayed requests come
    // here rather than being dropped as unknown ids.
    client->json_rpc.raw_tap = [this](std::string_view body) { return this->RelayTap(body); };
  } else {
    client->SendOpenFile({*resolved, content});
  }

  std::string session_id = GenerateServerToken();
  Box<LspSession> session = Box<LspSession>::Make();
  session->connection_id = connection_id;
  session->service_connection_id = connection_id;
  session->path = *resolved;
  session->uri = NormalizePath(*resolved);
  session->client = client;
  session->relay = relay;

  cJSON *result = cJSON_CreateObject();
  cJSON_AddStringToObject(result, "sessionId", session_id.c_str());
  cJSON_AddStringToObject(result, "languageId", client->language_id.c_str());
  cJSON_AddStringToObject(result, "uri", session->uri.c_str());
  cJSON_AddStringToObject(result, "rootUri", NormalizePath(workspace_dir).c_str());
  lsp_sessions.emplace(std::move(session_id), std::move(session));
  return result;
}

void RedactorServer::RelayFlush(LspSession &session)
{
  if (session.client->state != LspState::INIT_DONE) return;
  while (!session.relay_in.empty()) {
    session.client->json_rpc.SendRaw(session.relay_in.front());
    session.relay_in.pop_front();
  }
}

bool RedactorServer::RelayTap(std::string_view body)
{
  JsonDocument json_doc(cJSON_ParseWithLength(body.data(), body.size()));
  cJSON *json = json_doc.root;
  if (!json) return false;
  cJSON *id = cJSON_GetObjectItemCaseSensitive(json, "id");
  bool consumed = false;
  if (cJSON_IsNumber(id) && !cJSON_HasObjectItem(json, "method")) {
    auto pending = relay_ids.find((UZ)id->valuedouble);
    if (pending != relay_ids.end()) {
      auto session = lsp_sessions.find(pending->second.session_id);
      if (session != lsp_sessions.end()) {
        cJSON_SetNumberValue(id, pending->second.client_id);
        if (auto text = JsonPrint(json)) session->second->relay_out.push_back(std::move(*text));
      }
      relay_ids.erase(pending);
      consumed = true;
    }
  }
  return consumed;
}

cJSON *RedactorServer::LspSend(cJSON *params, cJSON *&error_out)
{
  std::string session_id = GetStringParam(params, "sessionId");
  std::string message = GetStringParam(params, "message");
  if (session_id.empty() || message.empty()) { error_out = MakeError(-32602, "Requires 'sessionId' and 'message'"); return nullptr; }

  JsonDocument json_doc(cJSON_Parse(message.c_str()));
  cJSON *json = json_doc.root;
  if (!json) { error_out = MakeError(-32602, "'message' is not JSON"); return nullptr; }

  std::lock_guard<std::mutex> lock(mtx);
  auto it = lsp_sessions.find(session_id);
  if (it == lsp_sessions.end() || !it->second->relay) {
    error_out = MakeError(-32006, "Unknown relay session");
    return nullptr;
  }
  LspSession &session = *it->second;

  cJSON *method = cJSON_GetObjectItemCaseSensitive(json, "method");
  cJSON *id = cJSON_GetObjectItemCaseSensitive(json, "id");
  std::string method_name = cJSON_IsString(method) ? method->valuestring : "";
  if (method_name == "textDocument/didClose") session.relay_closed = true;

  if (cJSON_IsNumber(id) && method_name.size()) {
    // A request: the language server sees an id of ours, so a client's ids
    // can't clash with the ones this server's own LspClient uses.
    UZ relay_id = relay_next_id++;
    relay_ids[relay_id] = {session_id, id->valuedouble};
    cJSON_SetNumberValue(id, (double)relay_id);
  } else if (method_name == "$/cancelRequest") {
    cJSON *target = cJSON_GetObjectItem(cJSON_GetObjectItemCaseSensitive(json, "params"), "id");
    if (cJSON_IsNumber(target)) {
      for (auto &[relay_id, pending] : relay_ids) {
        if (pending.session_id == session_id && pending.client_id == target->valuedouble) {
          cJSON_SetNumberValue(target, (double)relay_id);
          break;
        }
      }
    }
  }

  if (auto text = JsonPrint(json)) session.relay_in.push_back(std::move(*text));
  RelayFlush(session);

  cJSON *result = cJSON_CreateObject();
  cJSON_AddBoolToObject(result, "success", true);
  return result;
}

cJSON *RedactorServer::LspPoll(cJSON *params, cJSON *&error_out)
{
  std::string session_id = GetStringParam(params, "sessionId");
  if (session_id.empty()) { error_out = MakeError(-32602, "Missing required param 'sessionId'"); return nullptr; }

  std::lock_guard<std::mutex> lock(mtx);
  auto it = lsp_sessions.find(session_id);
  if (it == lsp_sessions.end()) { error_out = MakeError(-32006, "Unknown session"); return nullptr; }
  // Answers arrive through the client's Update(); this runs it so a polling
  // client doesn't depend on PumpSessions' tick.
  it->second->client->Update();
  RelayFlush(*it->second);

  cJSON *result = cJSON_CreateObject();
  cJSON *messages = cJSON_CreateArray();
  for (const std::string &m : it->second->relay_out) cJSON_AddItemToArray(messages, cJSON_CreateString(m.c_str()));
  it->second->relay_out.clear();
  cJSON_AddItemToObject(result, "messages", messages);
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

  if (!(it->second->relay && it->second->relay_closed)) it->second->client->SendCloseFile({it->second->path, ""});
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
  // in client->diagnostics_by_uri as LspService::Update() drains them (see
  // PumpSessions); reading the current set here needs no wait/round trip.
  // (client->diagnostics is only the latest publish, maybe another file's.)
  cJSON *result = cJSON_CreateObject();
  cJSON *diags = cJSON_CreateArray();
  static const std::vector<LspDiagnostic> none;
  auto file = it->second->client->diagnostics_by_uri.find(it->second->uri);
  const std::vector<LspDiagnostic> &file_diags =
    file != it->second->client->diagnostics_by_uri.end() && file->second ? *file->second : none;
  for (const LspDiagnostic &d : file_diags) {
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

cJSON *RedactorServer::LspRequestAndWait(cJSON *params, cJSON *&error_out,
  UZ (*send_request)(LspClient *, const std::string &, cJSON *, LspReply))
{
  std::string session_id = GetStringParam(params, "sessionId");
  if (session_id.empty()) { error_out = MakeError(-32602, "Missing required param 'sessionId'"); return nullptr; }

  // Shared with the request's callback rather than on this stack: if the
  // wait below gives up, an answer arriving later still has somewhere to go.
  RefCnt<LspAnswer> answer = RefCnt<LspAnswer>::Make();
  UZ request_id = 0;
  {
    std::lock_guard<std::mutex> lock(mtx);
    auto it = lsp_sessions.find(session_id);
    if (it == lsp_sessions.end()) { error_out = MakeError(-32006, "Unknown session"); return nullptr; }
    request_id = send_request(it->second->client, it->second->path, params, [answer](cJSON *result) {
      answer->result = JsonDocument(result);
    });
  }

  // Lock released *between* poll iterations (not held for the whole wait):
  // other connections' requests can still make progress while this one is
  // waiting — unlike holding it continuously, which for a high-frequency
  // call like completion/hover would be a real throughput problem, not
  // just a theoretical one. Each iteration also calls the session's own
  // client->Update() to drain a response as soon as it arrives, rather
  // than only relying on PumpSessions' own ~50ms boot-loop tick to get to
  // it eventually — both call sites serialize via mtx, so this isn't a
  // race against PumpSessions, just occasionally-redundant extra draining.
  // Whichever drains it, the answer goes to this request's callback (by
  // JSON-RPC id), so another session's request on the same client can't
  // take it.
  //
  // Every iteration re-looks-up the session (rather than trusting a raw
  // LspClient* captured before the loop) so a concurrent lsp.close on this
  // exact session — which only erases the LspSession, never the
  // LspService/LspClient it points into — can't leave this loop holding a
  // pointer into a service PumpSessions has since swept as unreferenced
  // (see PumpSessions' service-sweep and LspSession's comment on why that
  // sweep exists at all).
  auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(kRequestTimeoutSeconds);
  while (std::chrono::steady_clock::now() < deadline) {
    {
      std::lock_guard<std::mutex> lock(mtx);
      auto it = lsp_sessions.find(session_id);
      if (it == lsp_sessions.end()) {
        error_out = MakeError(-32006, "Session closed while waiting for a response");
        return nullptr;
      }
      it->second->client->Update();
      if (answer->result.root) {
        return std::exchange(answer->result.root, nullptr);
      }
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
  }

  {
    std::lock_guard<std::mutex> lock(mtx);
    auto it = lsp_sessions.find(session_id);
    if (it != lsp_sessions.end()) it->second->client->CancelRequest(request_id);
  }
  error_out = MakeError(-32008, "Request timed out");
  return nullptr;
}

cJSON *RedactorServer::LspComplete(cJSON *params, cJSON *&error_out)
{
  return LspRequestAndWait(params, error_out, LspSendCompleteReq);
}

cJSON *RedactorServer::LspHover(cJSON *params, cJSON *&error_out)
{
  return LspRequestAndWait(params, error_out, LspSendHoverReq);
}

cJSON *RedactorServer::LspDefinition(cJSON *params, cJSON *&error_out)
{
  return LspRequestAndWait(params, error_out, LspSendDefinitionReq);
}

cJSON *RedactorServer::LspRename(cJSON *params, cJSON *&error_out)
{
  return LspRequestAndWait(params, error_out, LspSendRenameReq);
}

// ---- dap.* ----

cJSON *RedactorServer::DapStart(cJSON *params, const std::string &connection_id, cJSON *&error_out)
{
  std::string req_path = GetStringParam(params, "path");
  std::string program = GetStringParam(params, "program");
  if (req_path.empty() && program.empty()) {
    error_out = MakeError(-32602, "Provide either 'path' (debug this file) or 'program' (an explicit launch target)");
    return nullptr;
  }

  std::lock_guard<std::mutex> lock(mtx);

  Box<DapSession> session = Box<DapSession>::Make();
  session->connection_id = connection_id;
  session->service = Box<DapService>::Make();

  bool started = false;
  if (!program.empty()) {
    auto resolved_program = ResolveWorkspacePath(program);
    if (!resolved_program) { error_out = MakeError(-32001, "'program' escapes workspace root"); return nullptr; }

    std::vector<std::string> program_args;
    cJSON *args_arr = cJSON_GetObjectItem(params, "programArgs");
    if (args_arr && cJSON_IsArray(args_arr)) {
      for (cJSON *a = args_arr->child; a; a = a->next) {
        if (cJSON_IsString(a)) program_args.push_back(a->valuestring);
      }
    }

    std::string resolved_cwd;
    std::string req_cwd = GetStringParam(params, "cwd");
    if (!req_cwd.empty()) {
      auto rc = ResolveWorkspacePath(req_cwd);
      if (!rc) { error_out = MakeError(-32001, "'cwd' escapes workspace root"); return nullptr; }
      resolved_cwd = *rc;
    } else {
      resolved_cwd = fs::path(*resolved_program).parent_path().string();
    }

    started = session->service->StartDebugging(
      DapService::DetectAdapter(*resolved_program), *resolved_program, program_args, resolved_cwd);
  } else {
    auto resolved_path = ResolveWorkspacePath(req_path);
    if (!resolved_path) { error_out = MakeError(-32001, "Path escapes workspace root"); return nullptr; }

    std::string cpp_debug_target = GetStringParam(params, "cppDebugTarget");
    if (!cpp_debug_target.empty()) {
      auto resolved_target = ResolveWorkspacePath(cpp_debug_target);
      if (!resolved_target) { error_out = MakeError(-32001, "'cppDebugTarget' escapes workspace root"); return nullptr; }
      session->service->cpp_debug_target = *resolved_target;
    }

    started = session->service->StartDebuggingForFile(*resolved_path);
  }

  if (!started) {
    error_out = MakeError(-32007,
      "Failed to start debug session — often a missing adapter binary (lldb-dap/debugpy/...), "
      "or a compiled-language file needing 'cppDebugTarget'");
    return nullptr;
  }

  std::string session_id = GenerateServerToken();
  cJSON *result = cJSON_CreateObject();
  cJSON_AddStringToObject(result, "sessionId", session_id.c_str());
  dap_sessions.emplace(std::move(session_id), std::move(session));
  return result;
}

cJSON *RedactorServer::DapToggleBreakpoint(cJSON *params, cJSON *&error_out)
{
  std::string session_id = GetStringParam(params, "sessionId");
  std::string req_path = GetStringParam(params, "path");
  int line = GetIntParam(params, "line", -1);
  if (session_id.empty() || req_path.empty() || line < 0) {
    error_out = MakeError(-32602, "Requires 'sessionId', 'path' and 'line'");
    return nullptr;
  }

  std::lock_guard<std::mutex> lock(mtx);
  auto it = dap_sessions.find(session_id);
  if (it == dap_sessions.end()) { error_out = MakeError(-32006, "Unknown session"); return nullptr; }

  auto resolved = ResolveWorkspacePath(req_path);
  if (!resolved) { error_out = MakeError(-32001, "Path escapes workspace root"); return nullptr; }

  it->second->service->ToggleBreakpoint(*resolved, line);

  cJSON *result = cJSON_CreateObject();
  cJSON_AddBoolToObject(result, "success", true);
  cJSON_AddBoolToObject(result, "hasBreakpoint", it->second->service->HasBreakpoint(*resolved, line));
  return result;
}

cJSON *RedactorServer::DapBreakpoints(cJSON *params, cJSON *&error_out)
{
  std::string session_id = GetStringParam(params, "sessionId");
  std::string req_path = GetStringParam(params, "path");
  if (session_id.empty() || req_path.empty()) {
    error_out = MakeError(-32602, "Requires 'sessionId' and 'path'");
    return nullptr;
  }

  std::lock_guard<std::mutex> lock(mtx);
  auto it = dap_sessions.find(session_id);
  if (it == dap_sessions.end()) { error_out = MakeError(-32006, "Unknown session"); return nullptr; }

  auto resolved = ResolveWorkspacePath(req_path);
  if (!resolved) { error_out = MakeError(-32001, "Path escapes workspace root"); return nullptr; }

  cJSON *result = cJSON_CreateObject();
  cJSON *lines = cJSON_CreateArray();
  for (int line : it->second->service->GetBreakpointLines(*resolved)) {
    cJSON_AddItemToArray(lines, cJSON_CreateNumber(line));
  }
  cJSON_AddItemToObject(result, "lines", lines);
  return result;
}

cJSON *RedactorServer::DapControl(cJSON *params, cJSON *&error_out, void (DapService::*action)())
{
  std::string session_id = GetStringParam(params, "sessionId");
  if (session_id.empty()) { error_out = MakeError(-32602, "Missing required param 'sessionId'"); return nullptr; }

  std::lock_guard<std::mutex> lock(mtx);
  auto it = dap_sessions.find(session_id);
  if (it == dap_sessions.end()) { error_out = MakeError(-32006, "Unknown session"); return nullptr; }

  (it->second->service.get()->*action)();

  cJSON *result = cJSON_CreateObject();
  cJSON_AddBoolToObject(result, "success", true);
  return result;
}

cJSON *RedactorServer::DapEvaluate(cJSON *params, cJSON *&error_out)
{
  std::string session_id = GetStringParam(params, "sessionId");
  std::string expr = GetStringParam(params, "expression");
  if (session_id.empty() || expr.empty()) {
    error_out = MakeError(-32602, "Requires 'sessionId' and 'expression'");
    return nullptr;
  }

  // shared_ptr, not stack references: on_evaluate_response is invoked
  // later from PumpSessions' thread (inside service->Update()), possibly
  // after this call has already timed out and returned. A by-reference
  // capture into this stack frame would be a use-after-return the moment
  // that happens; shared ownership keeps done/eval_result alive for as
  // long as the callback (which holds its own copy) might still fire.
  // Every access to *done/*eval_result, on either thread, happens under
  // mtx (PumpSessions holds it for the Update() call that invokes the
  // callback; the poll loop below re-acquires it each check) — that's
  // what makes plain bool/string safe here instead of atomics.
  RefCnt<bool> done = RefCnt<bool>::Make(false);
  RefCnt<std::string> eval_result = RefCnt<std::string>::Make();

  {
    std::lock_guard<std::mutex> lock(mtx);
    auto it = dap_sessions.find(session_id);
    if (it == dap_sessions.end()) { error_out = MakeError(-32006, "Unknown session"); return nullptr; }
    if (it->second->service->state != DapSessionState::PAUSED) {
      // EvaluateExpression is a silent no-op outside PAUSED (see
      // DapService.cpp) — this call would otherwise just poll to its full
      // timeout for a callback that was never actually registered.
      error_out = MakeError(-32009, "Can only evaluate while paused");
      return nullptr;
    }
    it->second->service->EvaluateExpression(expr, [done, eval_result](const std::string &r) {
      *eval_result = r;
      *done = true;
    });
  }

  // Lock released between poll iterations, same reasoning and re-lookup-
  // every-iteration safety pattern as LspRequestAndWait — including
  // calling Update() itself each iteration rather than only relying on
  // PumpSessions' own tick (see that function's comment on why). A
  // concurrent dap.stop on this session destroys its DapService/DapClient
  // outright (unlike an LspSession, whose client outlives the session),
  // so the re-lookup below matters here too, not just as a formality.
  auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(kRequestTimeoutSeconds);
  while (std::chrono::steady_clock::now() < deadline) {
    {
      std::lock_guard<std::mutex> lock(mtx);
      auto it = dap_sessions.find(session_id);
      if (it == dap_sessions.end()) {
        error_out = MakeError(-32006, "Session closed while waiting for a response");
        return nullptr;
      }
      it->second->service->Update();
      if (*done) {
        cJSON *result = cJSON_CreateObject();
        cJSON_AddStringToObject(result, "result", eval_result->c_str());
        return result;
      }
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
  }

  // Timed out: clear the callback so a response arriving after we've given
  // up doesn't write into done/eval_result on the assumption anyone's
  // still waiting on them — harmless either way (shared_ptr keeps them
  // alive), but there's no one left to hand the result to.
  {
    std::lock_guard<std::mutex> lock(mtx);
    auto it = dap_sessions.find(session_id);
    if (it != dap_sessions.end() && it->second->service->client) {
      it->second->service->client->on_evaluate_response = nullptr;
    }
  }
  error_out = MakeError(-32008, "Evaluate timed out");
  return nullptr;
}

cJSON *RedactorServer::DapState(cJSON *params, cJSON *&error_out)
{
  std::string session_id = GetStringParam(params, "sessionId");
  if (session_id.empty()) { error_out = MakeError(-32602, "Missing required param 'sessionId'"); return nullptr; }

  std::lock_guard<std::mutex> lock(mtx);
  auto it = dap_sessions.find(session_id);
  if (it == dap_sessions.end()) { error_out = MakeError(-32006, "Unknown session"); return nullptr; }

  DapService *s = it->second->service.get();
  cJSON *result = cJSON_CreateObject();
  cJSON_AddStringToObject(result, "state", DapSessionStateToString(s->state));
  cJSON_AddStringToObject(result, "stoppedFile", s->stopped_file.c_str());
  cJSON_AddNumberToObject(result, "stoppedLine", s->stopped_line);
  cJSON_AddStringToObject(result, "stoppedReason", s->stopped_reason.c_str());
  cJSON_AddStringToObject(result, "stoppedDesc", s->stopped_desc.c_str());
  cJSON_AddNumberToObject(result, "activeThreadId", s->active_thread_id);
  cJSON_AddNumberToObject(result, "activeFrameId", s->active_frame_id);

  cJSON *threads = cJSON_CreateArray();
  for (const DapThread &t : s->threads) {
    cJSON *item = cJSON_CreateObject();
    cJSON_AddNumberToObject(item, "id", t.id);
    cJSON_AddStringToObject(item, "name", t.name.c_str());
    cJSON_AddItemToArray(threads, item);
  }
  cJSON_AddItemToObject(result, "threads", threads);

  cJSON *frames = cJSON_CreateArray();
  for (const DapStackFrame &f : s->stack_frames) {
    cJSON *item = cJSON_CreateObject();
    cJSON_AddNumberToObject(item, "id", f.id);
    cJSON_AddStringToObject(item, "name", f.name.c_str());
    cJSON_AddStringToObject(item, "file", f.file.c_str());
    cJSON_AddNumberToObject(item, "line", f.line);
    cJSON_AddNumberToObject(item, "column", f.column);
    cJSON_AddItemToArray(frames, item);
  }
  cJSON_AddItemToObject(result, "stackFrames", frames);

  cJSON *scopes = cJSON_CreateArray();
  for (const DapScope &sc : s->scopes) {
    cJSON *item = cJSON_CreateObject();
    cJSON_AddStringToObject(item, "name", sc.name.c_str());
    cJSON_AddNumberToObject(item, "variablesReference", sc.variables_reference);
    cJSON_AddBoolToObject(item, "expensive", sc.expensive);
    cJSON_AddItemToArray(scopes, item);
  }
  cJSON_AddItemToObject(result, "scopes", scopes);

  cJSON *vars = cJSON_CreateArray();
  for (const DapVariable &v : s->variables) {
    cJSON *item = cJSON_CreateObject();
    cJSON_AddStringToObject(item, "name", v.name.c_str());
    cJSON_AddStringToObject(item, "value", v.value.c_str());
    cJSON_AddStringToObject(item, "type", v.type.c_str());
    cJSON_AddNumberToObject(item, "variablesReference", v.variables_reference);
    cJSON_AddItemToArray(vars, item);
  }
  cJSON_AddItemToObject(result, "variables", vars);

  // Capped, not the full (already-capped-at-1000-by-DapService) buffer:
  // keeps one poll's payload bounded even right after a chatty program's
  // burst of output.
  cJSON *console = cJSON_CreateArray();
  UZ start = s->console_output.size() > 200 ? s->console_output.size() - 200 : 0;
  for (UZ i = start; i < s->console_output.size(); i++) {
    cJSON_AddItemToArray(console, cJSON_CreateString(s->console_output[i].c_str()));
  }
  cJSON_AddItemToObject(result, "consoleOutput", console);

  return result;
}

cJSON *RedactorServer::DapStop(cJSON *params, cJSON *&error_out)
{
  std::string session_id = GetStringParam(params, "sessionId");
  if (session_id.empty()) { error_out = MakeError(-32602, "Missing required param 'sessionId'"); return nullptr; }

  std::lock_guard<std::mutex> lock(mtx);
  auto it = dap_sessions.find(session_id);
  if (it == dap_sessions.end()) { error_out = MakeError(-32006, "Unknown session"); return nullptr; }

  dap_sessions.erase(it); // ~DapSession's Box<DapService> calls StopDebugging()

  cJSON *result = cJSON_CreateObject();
  cJSON_AddBoolToObject(result, "success", true);
  return result;
}

cJSON *RedactorServer::DapAttach(cJSON *params, const std::string &connection_id, cJSON *&error_out)
{
  std::string session_id = GetStringParam(params, "sessionId");
  if (session_id.empty()) { error_out = MakeError(-32602, "Missing required param 'sessionId'"); return nullptr; }

  std::lock_guard<std::mutex> lock(mtx);
  auto it = dap_sessions.find(session_id);
  if (it == dap_sessions.end()) {
    error_out = MakeError(-32006, "Unknown session (never existed, or its grace period expired)");
    return nullptr;
  }

  it->second->connection_id = connection_id;
  it->second->orphaned = false;

  cJSON *result = cJSON_CreateObject();
  cJSON_AddBoolToObject(result, "success", true);
  cJSON_AddStringToObject(result, "state", DapSessionStateToString(it->second->service->state));
  return result;
}

// ---- term.* ----

cJSON *RedactorServer::TermStart(cJSON *params, const std::string &connection_id, cJSON *&error_out)
{
  int cols = GetIntParam(params, "cols", 80);
  int rows = GetIntParam(params, "rows", 25);
  std::string req_cwd = GetStringParam(params, "cwd");

  std::string cwd = workspace_dir;
  if (!req_cwd.empty()) {
    auto resolved = ResolveWorkspacePath(req_cwd);
    if (!resolved) { error_out = MakeError(-32001, "'cwd' escapes workspace root"); return nullptr; }
    cwd = *resolved;
  }

  std::lock_guard<std::mutex> lock(mtx);
  Box<TermSession> session = Box<TermSession>::Make();
  session->connection_id = connection_id;
  session->tty = Box<Teletype>::Make(std::vector<std::string>{}, cwd, (I16)cols, (I16)rows);

  std::string session_id = GenerateServerToken();
  cJSON *result = cJSON_CreateObject();
  cJSON_AddStringToObject(result, "sessionId", session_id.c_str());
  term_sessions.emplace(std::move(session_id), std::move(session));
  return result;
}

cJSON *RedactorServer::TermWrite(cJSON *params, cJSON *&error_out)
{
  std::string session_id = GetStringParam(params, "sessionId");
  std::string data_b64 = GetStringParam(params, "dataBase64");
  if (session_id.empty()) { error_out = MakeError(-32602, "Missing required param 'sessionId'"); return nullptr; }

  std::lock_guard<std::mutex> lock(mtx);
  auto it = term_sessions.find(session_id);
  if (it == term_sessions.end()) { error_out = MakeError(-32006, "Unknown session"); return nullptr; }

  auto data = Base64::Decode(data_b64);
  if (!data) { error_out = MakeError(-32602, "'dataBase64' is not valid base64"); return nullptr; }

  if (!data->empty()) {
    it->second->tty->Write(data->size(), data->data());
  }

  cJSON *result = cJSON_CreateObject();
  cJSON_AddBoolToObject(result, "success", true);
  return result;
}

cJSON *RedactorServer::TermResize(cJSON *params, cJSON *&error_out)
{
  std::string session_id = GetStringParam(params, "sessionId");
  int cols = GetIntParam(params, "cols", -1);
  int rows = GetIntParam(params, "rows", -1);
  if (session_id.empty() || cols <= 0 || rows <= 0) {
    error_out = MakeError(-32602, "Requires 'sessionId', positive 'cols' and 'rows'");
    return nullptr;
  }

  std::lock_guard<std::mutex> lock(mtx);
  auto it = term_sessions.find(session_id);
  if (it == term_sessions.end()) { error_out = MakeError(-32006, "Unknown session"); return nullptr; }

  it->second->tty->Resize((I16)cols, (I16)rows);

  cJSON *result = cJSON_CreateObject();
  cJSON_AddBoolToObject(result, "success", true);
  return result;
}

cJSON *RedactorServer::TermStop(cJSON *params, cJSON *&error_out)
{
  std::string session_id = GetStringParam(params, "sessionId");
  if (session_id.empty()) { error_out = MakeError(-32602, "Missing required param 'sessionId'"); return nullptr; }

  std::lock_guard<std::mutex> lock(mtx);
  auto it = term_sessions.find(session_id);
  if (it == term_sessions.end()) { error_out = MakeError(-32006, "Unknown session"); return nullptr; }

  term_sessions.erase(it); // ~TermSession's Box<Teletype> kills the shell

  cJSON *result = cJSON_CreateObject();
  cJSON_AddBoolToObject(result, "success", true);
  return result;
}

cJSON *RedactorServer::TermAttach(cJSON *params, const std::string &connection_id, cJSON *&error_out)
{
  std::string session_id = GetStringParam(params, "sessionId");
  if (session_id.empty()) { error_out = MakeError(-32602, "Missing required param 'sessionId'"); return nullptr; }

  std::lock_guard<std::mutex> lock(mtx);
  auto it = term_sessions.find(session_id);
  if (it == term_sessions.end()) {
    error_out = MakeError(-32006, "Unknown session (never existed, or its grace period expired)");
    return nullptr;
  }

  it->second->connection_id = connection_id;
  it->second->orphaned = false;

  cJSON *result = cJSON_CreateObject();
  cJSON_AddBoolToObject(result, "success", true);
  return result;
}

void RedactorServer::OnConnectionClosed(const std::string &connection_id)
{
  if (connection_id.empty()) return;
  std::lock_guard<std::mutex> lock(mtx);
  auto now = std::chrono::steady_clock::now();
  auto orphan = [&](auto &sessions) {
    for (auto &pair : sessions) {
      if (pair.second->connection_id == connection_id) {
        pair.second->orphaned = true;
        pair.second->orphaned_at = now;
        pair.second->connection_id.clear();
      }
    }
  };
  orphan(lsp_sessions);
  orphan(dap_sessions);
  orphan(term_sessions);
}

void RedactorServer::PushNotification(const std::string &connection_id, const std::string &method, cJSON *params)
{
#if !defined(REDACTOR_WEB)
  std::shared_ptr<ix::WebSocket> client;
  {
    auto it = connections.find(connection_id); // called with mtx already held
    if (it != connections.end()) client = it->second.lock();
  }
  if (client) {
    JsonDocument root_doc(cJSON_CreateObject());
    cJSON *root = root_doc.root;
    cJSON_AddStringToObject(root, "jsonrpc", "2.0");
    cJSON_AddStringToObject(root, "method", method.c_str());
    cJSON_AddItemToObject(root, "params", params ? params : cJSON_CreateObject());
    if (auto json = JsonPrint(root)) {
      client->sendText(*json);
    }
    return;
  }
#else
  (void)connection_id; (void)method;
#endif
  if (params) cJSON_Delete(params);
}

void RedactorServer::PumpSessions()
{
  std::lock_guard<std::mutex> lock(mtx);
  for (auto &pair : lsp_services) pair.second->Update();
  for (auto &pair : dap_sessions) pair.second->service->Update();

  for (auto &pair : lsp_sessions) {
    LspSession &session = *pair.second;
    if (!session.relay) continue;
    RelayFlush(session);
#if !defined(REDACTOR_WEB)
    // Pushed only to a live socket; otherwise (a direct client, or a gap
    // while reconnecting) the answers wait for lsp.poll / lsp.attach.
    auto conn = connections.find(session.connection_id);
    if (conn != connections.end() && !conn->second.expired()) {
      while (!session.relay_out.empty()) {
        cJSON *params = cJSON_CreateObject();
        cJSON_AddStringToObject(params, "sessionId", pair.first.c_str());
        cJSON_AddStringToObject(params, "message", session.relay_out.front().c_str());
        PushNotification(session.connection_id, "lsp.message", params);
        session.relay_out.pop_front();
      }
    }
#endif
  }

  auto now = std::chrono::steady_clock::now();

  for (auto it = lsp_sessions.begin(); it != lsp_sessions.end(); ) {
    auto grace_elapsed = std::chrono::duration_cast<std::chrono::seconds>(now - it->second->orphaned_at).count();
    if (it->second->orphaned && grace_elapsed >= kLspSessionGraceSeconds) {
      Doctor::LogInfo("RedactorServer: lsp session %s past its grace period, closing", it->first.c_str());
      if (!(it->second->relay && it->second->relay_closed)) it->second->client->SendCloseFile({it->second->path, ""});
      it = lsp_sessions.erase(it);
    } else {
      ++it;
    }
  }

  // A per-connection LspService (and its language-server processes) whose
  // last referencing session just got erased above (reattached elsewhere,
  // or expired) is now unreachable — no future lsp.open can route to it,
  // since that only ever looks up the *current* connection_id. Sweep it
  // here rather than leaving it running forever; see LspSession's comment
  // on why this can happen (a session that outlives the connection that
  // created its LspService).
  for (auto it = lsp_services.begin(); it != lsp_services.end(); ) {
    bool still_referenced = false;
    for (auto &session_pair : lsp_sessions) {
      if (session_pair.second->service_connection_id == it->first) { still_referenced = true; break; }
    }
    if (!still_referenced) {
      Doctor::LogInfo("RedactorServer: lsp service for connection %s has no sessions left, closing", it->first.c_str());
      it = lsp_services.erase(it);
    } else {
      ++it;
    }
  }

  for (auto it = dap_sessions.begin(); it != dap_sessions.end(); ) {
    auto grace_elapsed = std::chrono::duration_cast<std::chrono::seconds>(now - it->second->orphaned_at).count();
    if (it->second->orphaned && grace_elapsed >= kDapSessionGraceSeconds) {
      Doctor::LogInfo("RedactorServer: dap session %s past its grace period, stopping", it->first.c_str());
      it = dap_sessions.erase(it); // ~DapSession's Box<DapService> calls StopDebugging()
    } else {
      ++it;
    }
  }

  // Terminal output has no pull-friendly accumulated state (§ design doc):
  // drain whatever's available and push it, bounded per tick so one noisy
  // shell can't starve everything else PumpSessions does.
  static constexpr UZ kMaxBytesPerSessionPerTick = 1 << 16;
  U8 buf[4096];
  for (auto it = term_sessions.begin(); it != term_sessions.end(); ) {
    TermSession *session = it->second.get();
    UZ total_read = 0;
    while (total_read < kMaxBytesPerSessionPerTick) {
      auto [ok, n] = session->tty->Read(sizeof(buf), buf);
      if (!ok || n == 0) break;
      if (!session->connection_id.empty()) {
        cJSON *params = cJSON_CreateObject();
        cJSON_AddStringToObject(params, "sessionId", it->first.c_str());
        cJSON_AddStringToObject(params, "dataBase64", Base64::Encode(std::span<const U8>(buf, n)).c_str());
        PushNotification(session->connection_id, "term.output", params);
      }
      total_read += n;
    }

    int exit_code = 0;
    if (session->tty->HasExited(&exit_code)) {
      if (!session->connection_id.empty()) {
        cJSON *params = cJSON_CreateObject();
        cJSON_AddStringToObject(params, "sessionId", it->first.c_str());
        cJSON_AddNumberToObject(params, "exitCode", exit_code);
        PushNotification(session->connection_id, "term.exit", params);
      }
      it = term_sessions.erase(it); // nothing left to reconnect to
      continue;
    }

    auto grace_elapsed = std::chrono::duration_cast<std::chrono::seconds>(now - session->orphaned_at).count();
    if (session->orphaned && grace_elapsed >= kTermSessionGraceSeconds) {
      Doctor::LogInfo("RedactorServer: term session %s past its grace period, stopping", it->first.c_str());
      it = term_sessions.erase(it);
    } else {
      ++it;
    }
  }
}

// ---- dispatch ----

using RouteHandler = cJSON *(*)(RedactorServer &self, cJSON *params, const std::string &connection_id, cJSON *&error_out);

struct RedactorServer::Route
{
  const char *method;
  RouteHandler handler;
};

namespace {

// Adapt a member to RouteHandler. The member pointer is named inside
// RedactorServer::Routes(), where the private members are accessible.
template <auto Member>
cJSON *Plain(RedactorServer &self, cJSON *params, const std::string &, cJSON *&error_out)
{
  return (self.*Member)(params, error_out);
}

template <auto Member>
cJSON *WithConnection(RedactorServer &self, cJSON *params, const std::string &connection_id, cJSON *&error_out)
{
  return (self.*Member)(params, connection_id, error_out);
}

}

auto RedactorServer::Routes() -> const std::vector<Route> &
{
  static const std::vector<Route> routes = {
    {"fs.listDir", Plain<&RedactorServer::FsListDir>},
    {"fs.readFile", Plain<&RedactorServer::FsReadFile>},
    {"fs.writeFile", Plain<&RedactorServer::FsWriteFile>},
    {"fs.stat", Plain<&RedactorServer::FsStat>},
    {"fs.createDir", Plain<&RedactorServer::FsCreateDir>},
    {"fs.rename", Plain<&RedactorServer::FsRename>},
    {"fs.copy", Plain<&RedactorServer::FsCopy>},
    {"fs.remove", Plain<&RedactorServer::FsRemove>},
    {"git.status", Plain<&RedactorServer::GitStatus>},
    {"git.diff", Plain<&RedactorServer::GitDiff>},
    {"git.commits", Plain<&RedactorServer::GitCommits>},
    {"git.stage", Plain<&RedactorServer::GitStage>},
    {"git.unstage", Plain<&RedactorServer::GitUnstage>},
    {"git.commit", Plain<&RedactorServer::GitCommit>},
    {"git.branches", Plain<&RedactorServer::GitBranches>},
    {"git.switchBranch", Plain<&RedactorServer::GitSwitchBranch>},
    {"git.stageAll", Plain<&RedactorServer::GitStageAll>},
    {"lsp.open", WithConnection<&RedactorServer::LspOpen>},
    {"lsp.change", Plain<&RedactorServer::LspChange>},
    {"lsp.close", Plain<&RedactorServer::LspClose>},
    {"lsp.diagnostics", Plain<&RedactorServer::LspDiagnostics>},
    {"lsp.attach", WithConnection<&RedactorServer::LspAttach>},
    {"lsp.complete", Plain<&RedactorServer::LspComplete>},
    {"lsp.hover", Plain<&RedactorServer::LspHover>},
    {"lsp.definition", Plain<&RedactorServer::LspDefinition>},
    {"lsp.rename", Plain<&RedactorServer::LspRename>},
    {"lsp.send", Plain<&RedactorServer::LspSend>},
    {"lsp.poll", Plain<&RedactorServer::LspPoll>},
    {"dap.start", WithConnection<&RedactorServer::DapStart>},
    {"dap.toggleBreakpoint", Plain<&RedactorServer::DapToggleBreakpoint>},
    {"dap.breakpoints", Plain<&RedactorServer::DapBreakpoints>},
    // DapControl takes which DapService action to run; these adapt each one.
    {"dap.continue", [](RedactorServer &self, cJSON *params, const std::string &, cJSON *&error_out) {
      return self.DapControl(params, error_out, &DapService::Continue); }},
    {"dap.stepOver", [](RedactorServer &self, cJSON *params, const std::string &, cJSON *&error_out) {
      return self.DapControl(params, error_out, &DapService::StepOver); }},
    {"dap.stepInto", [](RedactorServer &self, cJSON *params, const std::string &, cJSON *&error_out) {
      return self.DapControl(params, error_out, &DapService::StepInto); }},
    {"dap.stepOut", [](RedactorServer &self, cJSON *params, const std::string &, cJSON *&error_out) {
      return self.DapControl(params, error_out, &DapService::StepOut); }},
    {"dap.pause", [](RedactorServer &self, cJSON *params, const std::string &, cJSON *&error_out) {
      return self.DapControl(params, error_out, &DapService::Pause); }},
    {"dap.evaluate", Plain<&RedactorServer::DapEvaluate>},
    {"dap.state", Plain<&RedactorServer::DapState>},
    {"dap.stop", Plain<&RedactorServer::DapStop>},
    {"dap.attach", WithConnection<&RedactorServer::DapAttach>},
    {"term.start", WithConnection<&RedactorServer::TermStart>},
    {"term.write", Plain<&RedactorServer::TermWrite>},
    {"term.resize", Plain<&RedactorServer::TermResize>},
    {"term.stop", Plain<&RedactorServer::TermStop>},
    {"term.attach", WithConnection<&RedactorServer::TermAttach>},
  };
  return routes;
}

auto RedactorServer::MethodNames() -> std::vector<std::string>
{
  std::vector<std::string> names;
  for (const Route &route : Routes()) names.emplace_back(route.method);
  return names;
}

std::string RedactorServer::HandleJsonRpc(const std::string &raw_json, const std::string &connection_id)
{
  JsonDocument req_doc(cJSON_Parse(raw_json.c_str()));
  cJSON *req = req_doc.root;
  if (!req) {
    return "{\"jsonrpc\":\"2.0\",\"error\":{\"code\":-32700,\"message\":\"Parse error\"},\"id\":null}";
  }

  cJSON *id_item = cJSON_GetObjectItem(req, "id");
  cJSON *method_item = cJSON_GetObjectItem(req, "method");
  cJSON *params_item = cJSON_GetObjectItem(req, "params");
  std::string method = (method_item && cJSON_IsString(method_item)) ? method_item->valuestring : "";

  // JSON-RPC 2.0: a request with no "id" is a notification, never answered.
  if (!id_item) {
    return "";
  }

  JsonDocument resp_doc(cJSON_CreateObject());
  cJSON *resp = resp_doc.root;
  cJSON_AddStringToObject(resp, "jsonrpc", "2.0");
  if (cJSON_IsNumber(id_item)) cJSON_AddNumberToObject(resp, "id", id_item->valuedouble);
  else if (cJSON_IsString(id_item)) cJSON_AddStringToObject(resp, "id", id_item->valuestring);
  else cJSON_AddNullToObject(resp, "id");

  cJSON *error = nullptr;
  cJSON *result = nullptr;
  const Route *route = nullptr;
  for (const Route &candidate : Routes()) {
    if (method == candidate.method) {
      route = &candidate;
      break;
    }
  }
  if (route) result = route->handler(*this, params_item, connection_id, error);
  else error = MakeError(-32601, "Method not found");

  if (error) cJSON_AddItemToObject(resp, "error", error);
  else cJSON_AddItemToObject(resp, "result", result ? result : cJSON_CreateObject());

  std::string response_payload = JsonPrint(resp).value_or("{}");

  return response_payload;
}

std::string RedactorServer::HandleBinary(const std::string &raw_binary)
{
  if (raw_binary.size() >= 5 && (uint8_t)raw_binary[0] == 0x02) {
    uint32_t path_len = ((uint8_t)raw_binary[1] << 24) | ((uint8_t)raw_binary[2] << 16) |
                        ((uint8_t)raw_binary[3] << 8) | (uint8_t)raw_binary[4];
    if (raw_binary.size() >= 5 + path_len) {
      std::string rel_path = raw_binary.substr(5, path_len);
      std::string payload = raw_binary.substr(5 + path_len);
      if (WorkspaceFs::WriteFile(workspace_dir, rel_path, std::span<const U8>((const U8*)payload.data(), payload.size()))) {
        return std::string({(char)0x02, (char)0x01});
      }
    }
  }
  return std::string({(char)0x02, (char)0x00});
}
