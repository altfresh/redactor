#include "Services/RemoteClient.hpp"
#include "Services/GitService.hpp"
#include "Doctor/Doctor.hpp"
#include "Basics/Base64.hpp"
#include "LSP/JsonWriter.hpp"

#if !defined(REDACTOR_WEB)
#include <ixwebsocket/IXWebSocket.h>
#endif

#include <chrono>
#include <filesystem>

auto RemotePathUnderMount(std::string_view mount, std::string_view path) -> std::optional<std::string>
{
  if (mount.empty()) return std::nullopt;
  std::string p = std::filesystem::path(path).lexically_normal().generic_string();
  while (p.size() > 1 && p.back() == '/') p.pop_back();
  if (p == mount) return std::string(".");
  if (p.size() > mount.size() && p.starts_with(mount) && p[mount.size()] == '/') return p.substr(mount.size() + 1);
  return std::nullopt;
}

auto RemoteClient::ServerPath(std::string_view path) const -> std::string
{
  if (auto under = RemotePathUnderMount(mount, path)) return *under;
  return std::string(path);
}

RemoteClient::RemoteClient()
{
}

RemoteClient::~RemoteClient()
{
  Disconnect();
}

void RemoteClient::SetState(RemoteConnectionState new_state)
{
  state.store(new_state);
  if (on_state_change) {
    on_state_change(new_state);
  }
}

// Sends on the socket, whichever kind it is.
#if !defined(REDACTOR_WEB)
static void SocketSend(ix::WebSocket &socket, const std::string &text) { socket.sendText(text); }
static void SocketStop(ix::WebSocket &socket) { socket.stop(); }
#elif defined(REDACTOR_WEB_SOCKET)
static void SocketSend(WebSocketThread &socket, const std::string &text) { socket.SendText(text); }
static void SocketStop(WebSocketThread &socket) { socket.Stop(); }
#endif

void RemoteClient::OnSocketOpen()
{
  Doctor::LogInfo("RemoteClient: Connected to %s:%d", host.c_str(), port);
  SetState(RemoteConnectionState::Connected);
  RecoverSessions();
}

void RemoteClient::OnSocketClose(int code, std::string_view reason)
{
  Doctor::LogInfo("RemoteClient: Connection closed (code=%d, reason=%.*s)", code, (int)reason.size(), reason.data());
  if (state.load() == RemoteConnectionState::Connected) {
    SetState(RemoteConnectionState::Reconnecting);
  }
  // Answers to this connection's requests went with it (the server sends
  // them to the old connection), so nothing waits for them past here.
  FailPendingCalls();
}

void RemoteClient::OnSocketError(std::string_view reason)
{
  Doctor::LogError("RemoteClient: Error: %.*s", (int)reason.size(), reason.data());
  if (state.load() == RemoteConnectionState::Connecting) {
    SetState(RemoteConnectionState::Failed);
  }
}

bool RemoteClient::Connect(const std::string &h, int p, const std::string &tok, bool use_tls)
{
  Disconnect();

  this->host = h;
  this->port = p;
  this->token = tok;
  this->secure = use_tls;

#if defined(REDACTOR_REMOTE_SOCKET)
  SetState(RemoteConnectionState::Connecting);

  std::string url = std::string(secure ? "wss://" : "ws://") + host + ":" + std::to_string(port) + "/?token=" + token;
  Box<RemoteSocket> socket = Box<RemoteSocket>::Make();
  // Only Disconnect frees it, on this (the main) thread.
  RemoteSocket *started = socket.get();

#if !defined(REDACTOR_WEB)
  socket->setUrl(url);

  // Enable auto-reconnection for resilience on mobile / dropped connections
  socket->enableAutomaticReconnection();
  socket->setMinWaitBetweenReconnectionRetries(1000);
  socket->setMaxWaitBetweenReconnectionRetries(5000);

  socket->setOnMessageCallback([this](const ix::WebSocketMessagePtr &msg) {
    if (msg->type == ix::WebSocketMessageType::Open) {
      OnSocketOpen();
    } else if (msg->type == ix::WebSocketMessageType::Close) {
      OnSocketClose(msg->closeInfo.code, msg->closeInfo.reason);
    } else if (msg->type == ix::WebSocketMessageType::Error) {
      OnSocketError(msg->errorInfo.reason);
    } else if (msg->type == ix::WebSocketMessageType::Message) {
      HandleIncomingMessage(msg->str);
    }
  });

  {
    std::lock_guard<std::mutex> conn_lock(conn_mtx);
    ws = std::move(socket);
  }
  started->start();
  return true;
#else
  {
    std::lock_guard<std::mutex> conn_lock(conn_mtx);
    ws = std::move(socket);
  }
  // The thread reconnects by itself, as ixwebsocket does.
  bool ok = started->Start(url, [this](WebSocketThread::Event event, std::string_view text, int code) {
    switch (event) {
    case WebSocketThread::Event::OPEN:
      OnSocketOpen();
      break;
    case WebSocketThread::Event::CLOSE:
      OnSocketClose(code, text);
      // A wrong token: the socket won't try again, so this is final.
      if (code == WebSocketThread::kCloseUnauthorized) SetState(RemoteConnectionState::Failed);
      break;
    case WebSocketThread::Event::ERROR:
      OnSocketError(text);
      break;
    case WebSocketThread::Event::MESSAGE:
      HandleIncomingMessage(std::string(text));
      break;
    }
  });
  if (!ok) SetState(RemoteConnectionState::Failed);
  return ok;
#endif
#else
  Doctor::LogError("RemoteClient: no WebSocket in the web build without threads (REDACTOR_WEB_THREADS)");
  SetState(RemoteConnectionState::Failed);
  return false;
#endif
}

void RemoteClient::SetDirectDispatcher(DirectDispatchFn fn, const std::string &cid, DirectBinaryDispatchFn bfn)
{
  Disconnect();
  {
    std::lock_guard<std::mutex> conn_lock(conn_mtx);
    this->direct_dispatch = std::move(fn);
    this->direct_binary_dispatch = std::move(bfn);
    this->connection_id = cid;
  }
  SetState(RemoteConnectionState::Connected);
}

void RemoteClient::Disconnect()
{
  // Taken out under conn_mtx, so no other thread is (or will be) sending
  // through them; freed here, outside it. A dispatcher another thread's Call
  // is running right now is that Call's own copy, and stays until it returns.
#if defined(REDACTOR_REMOTE_SOCKET)
  Box<RemoteSocket> old_ws;
#endif
  DirectDispatchFn old_dispatch;
  DirectBinaryDispatchFn old_binary_dispatch;
  {
    std::lock_guard<std::mutex> conn_lock(conn_mtx);
#if defined(REDACTOR_REMOTE_SOCKET)
    old_ws = std::move(ws);
#endif
    old_dispatch = std::move(direct_dispatch);
    old_binary_dispatch = std::move(direct_binary_dispatch);
    direct_dispatch = nullptr;
    direct_binary_dispatch = nullptr;
  }
#if defined(REDACTOR_REMOTE_SOCKET)
  // Joins the socket's thread. Not under conn_mtx: its callbacks Send.
  if (old_ws) SocketStop(*old_ws);
#endif
  SetState(RemoteConnectionState::Disconnected);
  FailPendingCalls();
}

void RemoteClient::FailPendingCalls()
{
  std::unordered_map<UZ, PendingAsync> failed;
  {
    std::lock_guard<std::mutex> lock(mtx);
    conn_generation++;
    pending_responses.clear();
    pending_done.clear();
    failed.swap(pending_async);
    cv_response.notify_all();
  }
  if (!failed.empty()) {
    Doctor::LogError("RemoteClient: %zu call(s) dropped with the connection", failed.size());
  }
  // Outside mtx: a callback may send again.
  for (auto &pair : failed) {
    if (pair.second.on_reply) pair.second.on_reply(RefCnt<JsonDocument>());
  }
}

void RemoteClient::ExpireAsyncCalls()
{
  std::vector<PendingAsync> expired;
  {
    std::lock_guard<std::mutex> lock(mtx);
    if (pending_async.empty()) return;
    auto now = std::chrono::steady_clock::now();
    for (auto it = pending_async.begin(); it != pending_async.end();) {
      if (it->second.deadline <= now) {
        expired.push_back(std::move(it->second));
        it = pending_async.erase(it);
      } else {
        ++it;
      }
    }
  }
  for (auto &call : expired) {
    Doctor::LogError("RemoteClient: Call '%s' timed out", call.method.c_str());
    if (call.on_reply) call.on_reply(RefCnt<JsonDocument>());
  }
}

std::string RemoteClient::BuildRequestJson(UZ id, const std::string &method, cJSON *params)
{
  JsonDocument doc(cJSON_CreateObject());
  cJSON *root = doc.root;
  cJSON_AddStringToObject(root, "jsonrpc", "2.0");
  cJSON_AddNumberToObject(root, "id", (double)id);
  cJSON_AddStringToObject(root, "method", method.c_str());
  if (params) {
    cJSON_AddItemToObject(root, "params", params);
  }

  std::string result = JsonPrint(root).value_or("");
  return result;
}

RefCnt<JsonDocument> RemoteClient::Call(const std::string &method, cJSON *params, int timeout_ms)
{
  UZ id = next_request_id.fetch_add(1);
  std::string req = BuildRequestJson(id, method, params);

  // A copy: a Disconnect meanwhile mustn't free the one running.
  DirectDispatchFn direct;
  std::string cid;
  {
    std::lock_guard<std::mutex> conn_lock(conn_mtx);
    direct = direct_dispatch;
    if (direct) cid = connection_id;
  }
  if (direct) {
    std::string resp = direct(req, cid);
    if (!resp.empty()) {
      cJSON *doc_root = cJSON_Parse(resp.c_str());
      if (doc_root) {
        return RefCnt<JsonDocument>::Make(doc_root);
      }
    }
    return RefCnt<JsonDocument>();
  }

#if defined(REDACTOR_REMOTE_SOCKET)
  std::unique_lock<std::mutex> lock(mtx);
  UZ generation = conn_generation;
  {
    std::lock_guard<std::mutex> conn_lock(conn_mtx);
    if (!ws || state.load() != RemoteConnectionState::Connected) {
      Doctor::LogError("RemoteClient: Cannot call '%s', not connected", method.c_str());
      return RefCnt<JsonDocument>();
    }
    pending_done[id] = false;
    pending_responses[id] = RefCnt<JsonDocument>();
    SocketSend(*ws, req);
  }

  bool ok = cv_response.wait_for(lock, std::chrono::milliseconds(timeout_ms), [this, id, generation] {
    return pending_done[id] || conn_generation != generation;
  });

  RefCnt<JsonDocument> res;
  if (ok && pending_done[id]) {
    res = pending_responses[id];
  } else {
    Doctor::LogError("RemoteClient: Call '%s' (id=%zu) timed out after %d ms",
                     method.c_str(), (size_t)id, timeout_ms);
  }

  pending_responses.erase(id);
  pending_done.erase(id);
  return res;
#else
  return RefCnt<JsonDocument>();
#endif
}

bool RemoteClient::CallAsync(const std::string &method, cJSON *params, ReplyFn on_reply, int timeout_ms)
{
  ExpireAsyncCalls();
  UZ id = next_request_id.fetch_add(1);
  std::string req = BuildRequestJson(id, method, params);

  DirectDispatchFn direct;
  std::string cid;
  {
    std::lock_guard<std::mutex> conn_lock(conn_mtx);
    direct = direct_dispatch;
    if (direct) cid = connection_id;
  }
  if (direct) {
    // In process, so the answer is here already.
    RefCnt<JsonDocument> reply;
    std::string resp = direct(req, cid);
    if (!resp.empty()) {
      cJSON *doc_root = cJSON_Parse(resp.c_str());
      if (doc_root) reply = RefCnt<JsonDocument>::Make(doc_root);
    }
    if (on_reply) on_reply(reply);
    return true;
  }

#if defined(REDACTOR_REMOTE_SOCKET)
  {
    std::lock_guard<std::mutex> lock(mtx);
    std::lock_guard<std::mutex> conn_lock(conn_mtx);
    if (ws && state.load() == RemoteConnectionState::Connected) {
      // In the map before it's sent, so the answer finds it.
      auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
      pending_async[id] = PendingAsync{method, std::move(on_reply), deadline};
      SocketSend(*ws, req);
      return true;
    }
  }
#else
  (void)timeout_ms;
#endif
  Doctor::LogError("RemoteClient: Cannot call '%s', not connected", method.c_str());
  if (on_reply) on_reply(RefCnt<JsonDocument>());
  return false;
}

void RemoteClient::HandleIncomingMessage(const std::string &raw_json)
{
  ExpireAsyncCalls();
  cJSON *root = cJSON_Parse(raw_json.c_str());
  if (!root) {
    Doctor::LogError("RemoteClient: Failed to parse incoming JSON: %s", raw_json.c_str());
    return;
  }

  cJSON *id_item = cJSON_GetObjectItem(root, "id");
  if (id_item && cJSON_IsNumber(id_item)) {
    UZ id = (UZ)id_item->valuedouble;
    bool is_async = false;
    ReplyFn on_reply;
    {
      std::lock_guard<std::mutex> lock(mtx);
      auto it = pending_done.find(id);
      if (it != pending_done.end()) {
        pending_responses[id] = RefCnt<JsonDocument>::Make(root);
        pending_done[id] = true;
        cv_response.notify_all();
        return;
      }
      auto async_it = pending_async.find(id);
      if (async_it != pending_async.end()) {
        is_async = true;
        on_reply = std::move(async_it->second.on_reply);
        pending_async.erase(async_it);
      }
    }
    if (is_async) {
      // Outside mtx: the callback may send again.
      RefCnt<JsonDocument> reply = RefCnt<JsonDocument>::Make(root);
      if (on_reply) on_reply(reply);
      return;
    }
  }

  // Check for server push notifications
  cJSON *method_item = cJSON_GetObjectItem(root, "method");
  if (method_item && cJSON_IsString(method_item)) {
    std::string method = method_item->valuestring;
    cJSON *params = cJSON_GetObjectItem(root, "params");

    if (method == "term.output" && params) {
      cJSON *sid_item = cJSON_GetObjectItem(params, "sessionId");
      cJSON *data_item = cJSON_GetObjectItem(params, "dataBase64");
      if (sid_item && sid_item->valuestring && data_item && data_item->valuestring) {
        std::string sid = sid_item->valuestring;
        auto decoded = Base64::Decode(data_item->valuestring);
        if (decoded && on_term_output) {
          std::string bytes(decoded->begin(), decoded->end());
          on_term_output(sid, bytes);
        }
      }
    } else if (method == "term.exit" && params) {
      cJSON *sid_item = cJSON_GetObjectItem(params, "sessionId");
      cJSON *code_item = cJSON_GetObjectItem(params, "exitCode");
      if (sid_item && sid_item->valuestring && code_item) {
        if (on_term_exit) {
          on_term_exit(sid_item->valuestring, code_item->valueint);
        }
      }
    } else if (method == "lsp.message" && params) {
      cJSON *sid_item = cJSON_GetObjectItem(params, "sessionId");
      cJSON *msg_item = cJSON_GetObjectItem(params, "message");
      if (cJSON_IsString(sid_item) && cJSON_IsString(msg_item)) {
        LspMessageFn handler;
        {
          std::lock_guard<std::mutex> handlers_lock(lsp_handlers_mtx);
          auto it = lsp_message_handlers.find(sid_item->valuestring);
          if (it != lsp_message_handlers.end()) handler = it->second;
        }
        if (handler) handler(msg_item->valuestring);
      }
    } else if (method == "lsp.diagnostics" && params) {
      cJSON *sid_item = cJSON_GetObjectItem(params, "sessionId");
      cJSON *diags_arr = cJSON_GetObjectItem(params, "diagnostics");
      if (sid_item && sid_item->valuestring && diags_arr && cJSON_IsArray(diags_arr)) {
        if (on_lsp_diagnostics) {
          std::vector<LspDiagnostic> diags;
          int count = cJSON_GetArraySize(diags_arr);
          for (int i = 0; i < count; i++) {
            cJSON *item = cJSON_GetArrayItem(diags_arr, i);
            if (!item) continue;
            LspDiagnostic d;
            cJSON *msg = cJSON_GetObjectItem(item, "message");
            if (msg && msg->valuestring) d.msg = msg->valuestring;
            cJSON *ls = cJSON_GetObjectItem(item, "lineStart");
            if (ls) d.line_start = (UZ)ls->valuedouble;
            cJSON *le = cJSON_GetObjectItem(item, "lineEnd");
            if (le) d.line_end = (UZ)le->valuedouble;
            cJSON *cs = cJSON_GetObjectItem(item, "colStart");
            if (cs) d.col_start = (UZ)cs->valuedouble;
            cJSON *ce = cJSON_GetObjectItem(item, "colEnd");
            if (ce) d.col_end = (UZ)ce->valuedouble;
            cJSON *sev = cJSON_GetObjectItem(item, "severity");
            if (sev) d.severity = sev->valueint;
            diags.push_back(std::move(d));
          }
          on_lsp_diagnostics(sid_item->valuestring, diags);
        }
      }
    }
  }

  cJSON_Delete(root);
}

void RemoteClient::RecoverSessions()
{
  // Runs on the socket's thread (the Open callback), which is also the one
  // that reads responses: a blocking Call here would wait on an answer only
  // this thread can deliver. So the attaches go out without waiting.
  std::vector<std::string> lsp_ids, term_ids;
  {
    std::lock_guard<std::mutex> lock(sessions_mtx);
    for (const auto &pair : active_lsp_sessions) {
      Doctor::LogInfo("RemoteClient: Re-attaching LSP session %s for %s",
                      pair.second.session_id.c_str(), pair.second.path.c_str());
      lsp_ids.push_back(pair.second.session_id);
    }
    for (const auto &pair : active_term_sessions) {
      Doctor::LogInfo("RemoteClient: Re-attaching terminal session %s",
                      pair.second.session_id.c_str());
      term_ids.push_back(pair.second.session_id);
    }
  }
  for (const auto &id : lsp_ids) SendSessionRequest("lsp.attach", id);
  for (const auto &id : term_ids) SendSessionRequest("term.attach", id);
}

bool RemoteClient::Send(const std::string &method, cJSON *params)
{
  UZ id = next_request_id.fetch_add(1);
  std::string req = BuildRequestJson(id, method, params);

  DirectDispatchFn direct;
  std::string cid;
  {
    std::lock_guard<std::mutex> conn_lock(conn_mtx);
#if defined(REDACTOR_REMOTE_SOCKET)
    if (ws && state.load() == RemoteConnectionState::Connected) {
      // The answer finds no pending slot and is dropped by HandleIncomingMessage.
      SocketSend(*ws, req);
      return true;
    }
#endif
    direct = direct_dispatch;
    if (direct) cid = connection_id;
  }
  if (direct) {
    direct(req, cid);
    return true;
  }
  return false;
}

bool RemoteClient::SendSessionRequest(const std::string &method, const std::string &session_id)
{
  cJSON *params = cJSON_CreateObject();
  cJSON_AddStringToObject(params, "sessionId", session_id.c_str());
  return Send(method, params);
}

// --- fs.* helpers ---

auto RemoteClient::FsListDir(const std::string &path) -> std::optional<std::vector<FS::Entry>>
{
  cJSON *params = cJSON_CreateObject();
  cJSON_AddStringToObject(params, "path", path.c_str());

  auto doc = Call("fs.listDir", params);
  if (!doc || !doc->root) return std::nullopt;

  cJSON *result = cJSON_GetObjectItem(doc->root, "result");
  if (!result) return std::nullopt;

  cJSON *entries = cJSON_GetObjectItem(result, "entries");
  if (!entries || !cJSON_IsArray(entries)) return std::nullopt;

  std::vector<FS::Entry> list;
  int count = cJSON_GetArraySize(entries);
  for (int i = 0; i < count; i++) {
    cJSON *item = cJSON_GetArrayItem(entries, i);
    cJSON *p = cJSON_GetObjectItem(item, "path");
    cJSON *is_dir = cJSON_GetObjectItem(item, "isDir");
    cJSON *is_sym = cJSON_GetObjectItem(item, "isSymlink");
    if (p && p->valuestring) {
      list.push_back(FS::Entry{
        .path = p->valuestring,
        .is_dir = is_dir ? (bool)cJSON_IsTrue(is_dir) : false,
        .is_symlink = is_sym ? (bool)cJSON_IsTrue(is_sym) : false
      });
    }
  }
  return list;
}

auto RemoteClient::FsReadFile(const std::string &path) -> std::optional<std::vector<U8>>
{
  cJSON *params = cJSON_CreateObject();
  cJSON_AddStringToObject(params, "path", path.c_str());

  auto doc = Call("fs.readFile", params);
  if (!doc || !doc->root) return std::nullopt;

  cJSON *result = cJSON_GetObjectItem(doc->root, "result");
  if (!result) return std::nullopt;

  cJSON *content = cJSON_GetObjectItem(result, "content");
  if (!content || !content->valuestring) return std::nullopt;

  return Base64::Decode(content->valuestring);
}

auto RemoteClient::FsReadFileString(const std::string &path) -> std::optional<std::string>
{
  auto bytes = FsReadFile(path);
  if (!bytes) return std::nullopt;
  return std::string(bytes->begin(), bytes->end());
}

auto RemoteClient::FsReadFileRange(const std::string &path, U64 offset, U64 length) -> std::optional<FsRange>
{
  cJSON *params = cJSON_CreateObject();
  cJSON_AddStringToObject(params, "path", path.c_str());
  cJSON_AddNumberToObject(params, "offset", (double)offset);
  cJSON_AddNumberToObject(params, "length", (double)length);

  auto doc = Call("fs.readFile", params);
  if (!doc || !doc->root) return std::nullopt;

  cJSON *result = cJSON_GetObjectItem(doc->root, "result");
  if (!result) return std::nullopt;

  cJSON *content = cJSON_GetObjectItem(result, "content");
  if (!content || !content->valuestring) return std::nullopt;

  auto bytes = Base64::Decode(content->valuestring);
  if (!bytes) return std::nullopt;
  cJSON *size = cJSON_GetObjectItem(result, "size");
  if (size && cJSON_IsNumber(size)) return FsRange{std::move(*bytes), (U64)size->valuedouble};

  // The whole file.
  FsRange range{{}, (U64)bytes->size()};
  if (offset < bytes->size()) {
    U64 end = offset + std::min<U64>(length, bytes->size() - offset);
    range.bytes.assign(bytes->begin() + offset, bytes->begin() + end);
  }
  return range;
}

bool RemoteClient::FsWriteFile(const std::string &path, std::span<const U8> bytes)
{
  if (direct_binary_dispatch) {
    if (FsWriteFileBinary(path, bytes)) return true;
  }

  cJSON *params = cJSON_CreateObject();
  cJSON_AddStringToObject(params, "path", path.c_str());
  std::string encoded = Base64::Encode(bytes);
  cJSON_AddStringToObject(params, "content", encoded.c_str());

  auto doc = Call("fs.writeFile", params);
  if (!doc || !doc->root) return false;

  cJSON *result = cJSON_GetObjectItem(doc->root, "result");
  return result != nullptr;
}

bool RemoteClient::FsWriteFile(const std::string &path, std::string_view content)
{
  std::span<const U8> bytes((const U8*)content.data(), content.size());
  return FsWriteFile(path, bytes);
}

bool RemoteClient::FsWriteFileBinary(const std::string &path, std::span<const U8> bytes)
{
  uint32_t path_len = (uint32_t)path.size();
  std::string frame;
  frame.reserve(1 + 4 + path.size() + bytes.size());
  frame.push_back((char)0x02);
  frame.push_back((char)((path_len >> 24) & 0xFF));
  frame.push_back((char)((path_len >> 16) & 0xFF));
  frame.push_back((char)((path_len >> 8) & 0xFF));
  frame.push_back((char)(path_len & 0xFF));
  frame.append(path);
  frame.append((const char*)bytes.data(), bytes.size());

  DirectBinaryDispatchFn direct;
  {
    std::lock_guard<std::mutex> conn_lock(conn_mtx);
#if !defined(REDACTOR_WEB)
    if (!direct_binary_dispatch && ws && state.load() == RemoteConnectionState::Connected) {
      ws->sendBinary(frame);
      return true;
    }
#endif
    direct = direct_binary_dispatch;
  }
  if (direct) {
    std::string resp = direct(frame);
    return resp.size() >= 2 && (uint8_t)resp[0] == 0x02 && (uint8_t)resp[1] == 0x01;
  }
  return false;
}

auto RemoteClient::FsStat(const std::string &path) -> std::optional<FS::Entry>
{
  cJSON *params = cJSON_CreateObject();
  cJSON_AddStringToObject(params, "path", path.c_str());

  auto doc = Call("fs.stat", params);
  if (!doc || !doc->root) return std::nullopt;

  cJSON *result = cJSON_GetObjectItem(doc->root, "result");
  if (!result) return std::nullopt;

  cJSON *exists = cJSON_GetObjectItem(result, "exists");
  if (!exists || !cJSON_IsTrue(exists)) return std::nullopt;

  cJSON *is_dir = cJSON_GetObjectItem(result, "isDir");
  cJSON *is_sym = cJSON_GetObjectItem(result, "isSymlink");
  return FS::Entry{
    .path = path,
    .is_dir = is_dir ? (bool)cJSON_IsTrue(is_dir) : false,
    .is_symlink = is_sym ? (bool)cJSON_IsTrue(is_sym) : false
  };
}

bool RemoteClient::FsExists(const std::string &path)
{
  cJSON *params = cJSON_CreateObject();
  cJSON_AddStringToObject(params, "path", path.c_str());
  cJSON_AddBoolToObject(params, "noFollow", true);
  auto doc = Call("fs.stat", params);
  if (!doc || !doc->root) return false;
  return cJSON_IsTrue(cJSON_GetObjectItem(cJSON_GetObjectItem(doc->root, "result"), "exists"));
}

// A call that only succeeds or fails: "", or why it failed.
auto RemoteClient::CallForError(const std::string &method, cJSON *params) -> std::string
{
  // Longer than the default: a big folder takes a while to copy or delete.
  auto doc = Call(method, params, 30000);
  if (!doc || !doc->root) {
    return IsConnected() ? "The server didn't answer in time; it may still be working on it"
                         : "Not connected to the server";
  }
  if (cJSON_GetObjectItem(doc->root, "result")) return "";
  cJSON *message = cJSON_GetObjectItem(cJSON_GetObjectItem(doc->root, "error"), "message");
  return message && message->valuestring ? message->valuestring : "The server refused";
}

auto RemoteClient::FsCreateDir(const std::string &path) -> std::string
{
  cJSON *params = cJSON_CreateObject();
  cJSON_AddStringToObject(params, "path", path.c_str());
  return CallForError("fs.createDir", params);
}

auto RemoteClient::FsRename(const std::string &from, const std::string &to) -> std::string
{
  cJSON *params = cJSON_CreateObject();
  cJSON_AddStringToObject(params, "from", from.c_str());
  cJSON_AddStringToObject(params, "to", to.c_str());
  return CallForError("fs.rename", params);
}

auto RemoteClient::FsCopy(const std::string &from, const std::string &to) -> std::string
{
  cJSON *params = cJSON_CreateObject();
  cJSON_AddStringToObject(params, "from", from.c_str());
  cJSON_AddStringToObject(params, "to", to.c_str());
  return CallForError("fs.copy", params);
}

auto RemoteClient::FsRemove(const std::string &path) -> std::string
{
  cJSON *params = cJSON_CreateObject();
  cJSON_AddStringToObject(params, "path", path.c_str());
  return CallForError("fs.remove", params);
}

// --- git.* helpers ---

auto RemoteClient::GitStatus() -> std::optional<std::string>
{
  auto doc = Call("git.status", nullptr);
  if (!doc || !doc->root) return std::nullopt;
  cJSON *result = cJSON_GetObjectItem(doc->root, "result");
  if (!result) return std::nullopt;
  return JsonPrint(result);
}

auto RemoteClient::GitDiff(const std::string &path, bool staged) -> std::optional<std::string>
{
  cJSON *params = cJSON_CreateObject();
  if (!path.empty()) {
    cJSON_AddStringToObject(params, "path", path.c_str());
  }
  if (staged) {
    cJSON_AddBoolToObject(params, "staged", true);
  }
  auto doc = Call("git.diff", params);
  if (!doc || !doc->root) return std::nullopt;
  cJSON *result = cJSON_GetObjectItem(doc->root, "result");
  if (!result) return std::nullopt;
  cJSON *diff = cJSON_GetObjectItem(result, "diff");
  if (!diff || !diff->valuestring) return std::nullopt;
  return std::string(diff->valuestring);
}

auto RemoteClient::GitCommits(int max_count) -> std::optional<std::vector<GitCommitInfo>>
{
  cJSON *params = cJSON_CreateObject();
  cJSON_AddNumberToObject(params, "maxCount", max_count);
  auto doc = Call("git.commits", params);
  if (!doc || !doc->root) return std::nullopt;
  cJSON *result = cJSON_GetObjectItem(doc->root, "result");
  if (!result) return std::nullopt;
  cJSON *arr = cJSON_GetObjectItem(result, "commits");
  if (!arr || !cJSON_IsArray(arr)) return std::nullopt;

  std::vector<GitCommitInfo> list;
  int count = cJSON_GetArraySize(arr);
  for (int i = 0; i < count; i++) {
    cJSON *item = cJSON_GetArrayItem(arr, i);
    cJSON *hash = cJSON_GetObjectItem(item, "hash");
    cJSON *short_hash = cJSON_GetObjectItem(item, "shortHash");
    cJSON *author = cJSON_GetObjectItem(item, "author");
    cJSON *date = cJSON_GetObjectItem(item, "date");
    cJSON *summary = cJSON_GetObjectItem(item, "summary");
    list.push_back(GitCommitInfo{
      .hash = (hash && hash->valuestring) ? hash->valuestring : "",
      .short_hash = (short_hash && short_hash->valuestring) ? short_hash->valuestring : "",
      .author = (author && author->valuestring) ? author->valuestring : "",
      .date = (date && date->valuestring) ? date->valuestring : "",
      .summary = (summary && summary->valuestring) ? summary->valuestring : ""
    });
  }
  return list;
}

auto RemoteClient::GitBranches(std::string &current_branch) -> std::optional<std::vector<std::string>>
{
  auto doc = Call("git.branches", nullptr);
  if (!doc || !doc->root) return std::nullopt;
  cJSON *result = cJSON_GetObjectItem(doc->root, "result");
  if (!result) return std::nullopt;
  cJSON *cb = cJSON_GetObjectItem(result, "currentBranch");
  if (cb && cb->valuestring) {
    current_branch = cb->valuestring;
  }
  cJSON *arr = cJSON_GetObjectItem(result, "branches");
  if (!arr || !cJSON_IsArray(arr)) return std::nullopt;

  std::vector<std::string> list;
  int count = cJSON_GetArraySize(arr);
  for (int i = 0; i < count; i++) {
    cJSON *item = cJSON_GetArrayItem(arr, i);
    if (item && item->valuestring) list.push_back(item->valuestring);
  }
  return list;
}

bool RemoteClient::GitSwitchBranch(const std::string &branch)
{
  cJSON *params = cJSON_CreateObject();
  cJSON_AddStringToObject(params, "branch", branch.c_str());
  auto doc = Call("git.switchBranch", params);
  if (!doc || !doc->root) return false;
  cJSON *result = cJSON_GetObjectItem(doc->root, "result");
  if (!result) return false;
  cJSON *succ = cJSON_GetObjectItem(result, "success");
  return succ ? (bool)cJSON_IsTrue(succ) : false;
}

bool RemoteClient::GitStage(const std::string &path)
{
  cJSON *params = cJSON_CreateObject();
  cJSON_AddStringToObject(params, "path", path.c_str());
  auto doc = Call("git.stage", params);
  return doc && doc->root && cJSON_GetObjectItem(doc->root, "result") != nullptr;
}

bool RemoteClient::GitUnstage(const std::string &path)
{
  cJSON *params = cJSON_CreateObject();
  cJSON_AddStringToObject(params, "path", path.c_str());
  auto doc = Call("git.unstage", params);
  return doc && doc->root && cJSON_GetObjectItem(doc->root, "result") != nullptr;
}

bool RemoteClient::GitStageAll()
{
  auto doc = Call("git.stageAll", nullptr);
  return doc && doc->root && cJSON_GetObjectItem(doc->root, "result") != nullptr;
}

bool RemoteClient::GitCommit(const std::string &message)
{
  cJSON *params = cJSON_CreateObject();
  cJSON_AddStringToObject(params, "message", message.c_str());
  auto doc = Call("git.commit", params);
  return doc && doc->root && cJSON_GetObjectItem(doc->root, "result") != nullptr;
}

// --- lsp.* helpers ---

auto RemoteClient::LspOpen(const std::string &path, const std::string &content, const std::string &lang) -> std::optional<std::string>
{
  cJSON *params = cJSON_CreateObject();
  cJSON_AddStringToObject(params, "path", ServerPath(path).c_str());
  cJSON_AddStringToObject(params, "content", content.c_str());
  if (!lang.empty()) {
    cJSON_AddStringToObject(params, "language", lang.c_str());
  }

  auto doc = Call("lsp.open", params);
  if (!doc || !doc->root) return std::nullopt;
  cJSON *result = cJSON_GetObjectItem(doc->root, "result");
  if (!result) return std::nullopt;
  cJSON *sid = cJSON_GetObjectItem(result, "sessionId");
  if (!sid || !sid->valuestring) return std::nullopt;

  std::string session_id = sid->valuestring;
  {
    std::lock_guard<std::mutex> lock(sessions_mtx);
    active_lsp_sessions[path] = TrackedLspSession{.session_id = session_id, .path = path};
  }
  return session_id;
}

bool RemoteClient::LspChange(const std::string &session_id, const std::string &content)
{
  cJSON *params = cJSON_CreateObject();
  cJSON_AddStringToObject(params, "sessionId", session_id.c_str());
  cJSON_AddStringToObject(params, "content", content.c_str());
  auto doc = Call("lsp.change", params);
  return doc && doc->root && cJSON_GetObjectItem(doc->root, "result") != nullptr;
}

bool RemoteClient::LspClose(const std::string &session_id)
{
  cJSON *params = cJSON_CreateObject();
  cJSON_AddStringToObject(params, "sessionId", session_id.c_str());
  auto doc = Call("lsp.close", params);
  std::lock_guard<std::mutex> lock(sessions_mtx);
  for (auto it = active_lsp_sessions.begin(); it != active_lsp_sessions.end(); ++it) {
    if (it->second.session_id == session_id) {
      active_lsp_sessions.erase(it);
      break;
    }
  }
  return doc && doc->root && cJSON_GetObjectItem(doc->root, "result") != nullptr;
}

bool RemoteClient::LspAttach(const std::string &session_id)
{
  cJSON *params = cJSON_CreateObject();
  cJSON_AddStringToObject(params, "sessionId", session_id.c_str());
  auto doc = Call("lsp.attach", params);
  return doc && doc->root && cJSON_GetObjectItem(doc->root, "result") != nullptr;
}

auto RemoteClient::LspComplete(const std::string &session_id, int line, int column) -> RefCnt<JsonDocument>
{
  cJSON *params = cJSON_CreateObject();
  cJSON_AddStringToObject(params, "sessionId", session_id.c_str());
  cJSON_AddNumberToObject(params, "line", line);
  cJSON_AddNumberToObject(params, "column", column);
  return Call("lsp.complete", params);
}

auto RemoteClient::LspOpenRelay(const std::string &path) -> std::optional<LspRelaySession>
{
  cJSON *params = cJSON_CreateObject();
  cJSON_AddStringToObject(params, "path", ServerPath(path).c_str());
  cJSON_AddStringToObject(params, "content", "");
  cJSON_AddBoolToObject(params, "relay", true);
  auto doc = Call("lsp.open", params);
  if (!doc || !doc->root) return std::nullopt;
  cJSON *result = cJSON_GetObjectItem(doc->root, "result");
  if (!result) return std::nullopt;
  auto text = [&](const char *key) -> std::string {
    cJSON *item = cJSON_GetObjectItem(result, key);
    return item && item->valuestring ? item->valuestring : "";
  };
  LspRelaySession session{text("sessionId"), text("uri"), text("rootUri")};
  if (session.session_id.empty()) return std::nullopt;
  std::lock_guard<std::mutex> lock(sessions_mtx);
  active_lsp_sessions[path] = TrackedLspSession{.session_id = session.session_id, .path = path};
  return session;
}

bool RemoteClient::LspSend(const std::string &session_id, const std::string &message)
{
  cJSON *params = cJSON_CreateObject();
  cJSON_AddStringToObject(params, "sessionId", session_id.c_str());
  cJSON_AddStringToObject(params, "message", message.c_str());
  auto doc = Call("lsp.send", params);
  return doc && doc->root && cJSON_GetObjectItem(doc->root, "result") != nullptr;
}

auto RemoteClient::LspPoll(const std::string &session_id) -> std::vector<std::string>
{
  std::vector<std::string> out;
  cJSON *params = cJSON_CreateObject();
  cJSON_AddStringToObject(params, "sessionId", session_id.c_str());
  auto doc = Call("lsp.poll", params);
  if (!doc || !doc->root) return out;
  cJSON *result = cJSON_GetObjectItem(doc->root, "result");
  cJSON *messages = result ? cJSON_GetObjectItem(result, "messages") : nullptr;
  if (!cJSON_IsArray(messages)) return out;
  for (cJSON *m = messages->child; m; m = m->next) {
    if (m->valuestring) out.push_back(m->valuestring);
  }
  return out;
}

void RemoteClient::SetLspMessageHandler(const std::string &session_id, LspMessageFn fn)
{
  std::lock_guard<std::mutex> lock(lsp_handlers_mtx);
  lsp_message_handlers[session_id] = std::move(fn);
}

void RemoteClient::ClearLspMessageHandler(const std::string &session_id)
{
  std::lock_guard<std::mutex> lock(lsp_handlers_mtx);
  lsp_message_handlers.erase(session_id);
}

auto RemoteClient::LspHover(const std::string &session_id, int line, int column) -> RefCnt<JsonDocument>
{
  cJSON *params = cJSON_CreateObject();
  cJSON_AddStringToObject(params, "sessionId", session_id.c_str());
  cJSON_AddNumberToObject(params, "line", line);
  cJSON_AddNumberToObject(params, "column", column);
  return Call("lsp.hover", params);
}

auto RemoteClient::LspDefinition(const std::string &session_id, int line, int column) -> RefCnt<JsonDocument>
{
  cJSON *params = cJSON_CreateObject();
  cJSON_AddStringToObject(params, "sessionId", session_id.c_str());
  cJSON_AddNumberToObject(params, "line", line);
  cJSON_AddNumberToObject(params, "column", column);
  return Call("lsp.definition", params);
}

auto RemoteClient::LspRename(const std::string &session_id, int line, int column, const std::string &new_name) -> RefCnt<JsonDocument>
{
  cJSON *params = cJSON_CreateObject();
  cJSON_AddStringToObject(params, "sessionId", session_id.c_str());
  cJSON_AddNumberToObject(params, "line", line);
  cJSON_AddNumberToObject(params, "column", column);
  cJSON_AddStringToObject(params, "newName", new_name.c_str());
  return Call("lsp.rename", params);
}

auto RemoteClient::LspDiagnostics(const std::string &session_id) -> std::optional<std::vector<LspDiagnostic>>
{
  cJSON *params = cJSON_CreateObject();
  cJSON_AddStringToObject(params, "sessionId", session_id.c_str());
  auto doc = Call("lsp.diagnostics", params);
  if (!doc || !doc->root) return std::nullopt;
  cJSON *result = cJSON_GetObjectItem(doc->root, "result");
  if (!result) return std::nullopt;
  cJSON *diags_arr = cJSON_GetObjectItem(result, "diagnostics");
  if (!diags_arr || !cJSON_IsArray(diags_arr)) return std::nullopt;

  std::vector<LspDiagnostic> list;
  int count = cJSON_GetArraySize(diags_arr);
  for (int i = 0; i < count; i++) {
    cJSON *item = cJSON_GetArrayItem(diags_arr, i);
    if (!item) continue;
    LspDiagnostic d;
    cJSON *msg = cJSON_GetObjectItem(item, "message");
    if (msg && msg->valuestring) d.msg = msg->valuestring;
    cJSON *ls = cJSON_GetObjectItem(item, "lineStart");
    if (ls) d.line_start = (UZ)ls->valuedouble;
    cJSON *le = cJSON_GetObjectItem(item, "lineEnd");
    if (le) d.line_end = (UZ)le->valuedouble;
    cJSON *cs = cJSON_GetObjectItem(item, "colStart");
    if (cs) d.col_start = (UZ)cs->valuedouble;
    cJSON *ce = cJSON_GetObjectItem(item, "colEnd");
    if (ce) d.col_end = (UZ)ce->valuedouble;
    cJSON *sev = cJSON_GetObjectItem(item, "severity");
    if (sev) d.severity = sev->valueint;
    list.push_back(std::move(d));
  }
  return list;
}

// --- dap.* helpers ---

auto RemoteClient::DapStart(const std::string &path, const std::string &program,
                            const std::vector<std::string> &args, const std::string &cwd,
                            const std::string &cpp_target) -> std::optional<std::string>
{
  cJSON *params = cJSON_CreateObject();
  if (!path.empty()) cJSON_AddStringToObject(params, "path", path.c_str());
  if (!program.empty()) cJSON_AddStringToObject(params, "program", program.c_str());
  if (!cwd.empty()) cJSON_AddStringToObject(params, "cwd", cwd.c_str());
  if (!cpp_target.empty()) cJSON_AddStringToObject(params, "cppDebugTarget", cpp_target.c_str());
  if (!args.empty()) {
    cJSON *arr = cJSON_CreateArray();
    for (const auto &a : args) cJSON_AddItemToArray(arr, cJSON_CreateString(a.c_str()));
    cJSON_AddItemToObject(params, "programArgs", arr);
  }
  auto doc = Call("dap.start", params);
  if (!doc || !doc->root) return std::nullopt;
  cJSON *result = cJSON_GetObjectItem(doc->root, "result");
  if (!result) return std::nullopt;
  cJSON *sid = cJSON_GetObjectItem(result, "sessionId");
  if (!sid || !sid->valuestring) return std::nullopt;
  return sid->valuestring;
}

auto RemoteClient::DapToggleBreakpoint(const std::string &session_id, const std::string &path, int line) -> std::optional<bool>
{
  cJSON *params = cJSON_CreateObject();
  cJSON_AddStringToObject(params, "sessionId", session_id.c_str());
  cJSON_AddStringToObject(params, "path", path.c_str());
  cJSON_AddNumberToObject(params, "line", line);
  auto doc = Call("dap.toggleBreakpoint", params);
  if (!doc || !doc->root) return std::nullopt;
  cJSON *result = cJSON_GetObjectItem(doc->root, "result");
  if (!result) return std::nullopt;
  cJSON *has = cJSON_GetObjectItem(result, "hasBreakpoint");
  if (!has) return std::nullopt;
  return (bool)cJSON_IsTrue(has);
}

auto RemoteClient::DapBreakpoints(const std::string &session_id, const std::string &path) -> std::optional<std::vector<int>>
{
  cJSON *params = cJSON_CreateObject();
  cJSON_AddStringToObject(params, "sessionId", session_id.c_str());
  cJSON_AddStringToObject(params, "path", path.c_str());
  auto doc = Call("dap.breakpoints", params);
  if (!doc || !doc->root) return std::nullopt;
  cJSON *result = cJSON_GetObjectItem(doc->root, "result");
  if (!result) return std::nullopt;
  cJSON *lines = cJSON_GetObjectItem(result, "lines");
  if (!lines || !cJSON_IsArray(lines)) return std::nullopt;
  std::vector<int> res;
  int sz = cJSON_GetArraySize(lines);
  for (int i = 0; i < sz; i++) {
    cJSON *item = cJSON_GetArrayItem(lines, i);
    if (item && cJSON_IsNumber(item)) res.push_back(item->valueint);
  }
  return res;
}

bool RemoteClient::DapContinue(const std::string &session_id)
{
  cJSON *params = cJSON_CreateObject();
  cJSON_AddStringToObject(params, "sessionId", session_id.c_str());
  auto doc = Call("dap.continue", params);
  return doc && doc->root && cJSON_GetObjectItem(doc->root, "result") != nullptr;
}

bool RemoteClient::DapStepOver(const std::string &session_id)
{
  cJSON *params = cJSON_CreateObject();
  cJSON_AddStringToObject(params, "sessionId", session_id.c_str());
  auto doc = Call("dap.stepOver", params);
  return doc && doc->root && cJSON_GetObjectItem(doc->root, "result") != nullptr;
}

bool RemoteClient::DapStepInto(const std::string &session_id)
{
  cJSON *params = cJSON_CreateObject();
  cJSON_AddStringToObject(params, "sessionId", session_id.c_str());
  auto doc = Call("dap.stepInto", params);
  return doc && doc->root && cJSON_GetObjectItem(doc->root, "result") != nullptr;
}

bool RemoteClient::DapStepOut(const std::string &session_id)
{
  cJSON *params = cJSON_CreateObject();
  cJSON_AddStringToObject(params, "sessionId", session_id.c_str());
  auto doc = Call("dap.stepOut", params);
  return doc && doc->root && cJSON_GetObjectItem(doc->root, "result") != nullptr;
}

bool RemoteClient::DapPause(const std::string &session_id)
{
  cJSON *params = cJSON_CreateObject();
  cJSON_AddStringToObject(params, "sessionId", session_id.c_str());
  auto doc = Call("dap.pause", params);
  return doc && doc->root && cJSON_GetObjectItem(doc->root, "result") != nullptr;
}

auto RemoteClient::DapEvaluate(const std::string &session_id, const std::string &expr) -> std::optional<std::string>
{
  cJSON *params = cJSON_CreateObject();
  cJSON_AddStringToObject(params, "sessionId", session_id.c_str());
  cJSON_AddStringToObject(params, "expression", expr.c_str());
  auto doc = Call("dap.evaluate", params);
  if (!doc || !doc->root) return std::nullopt;
  cJSON *result = cJSON_GetObjectItem(doc->root, "result");
  if (!result) return std::nullopt;
  cJSON *r = cJSON_GetObjectItem(result, "result");
  if (!r || !r->valuestring) return std::nullopt;
  return r->valuestring;
}

auto RemoteClient::DapState(const std::string &session_id) -> RefCnt<JsonDocument>
{
  cJSON *params = cJSON_CreateObject();
  cJSON_AddStringToObject(params, "sessionId", session_id.c_str());
  return Call("dap.state", params);
}

bool RemoteClient::DapStop(const std::string &session_id)
{
  cJSON *params = cJSON_CreateObject();
  cJSON_AddStringToObject(params, "sessionId", session_id.c_str());
  auto doc = Call("dap.stop", params);
  return doc && doc->root && cJSON_GetObjectItem(doc->root, "result") != nullptr;
}

bool RemoteClient::DapAttach(const std::string &session_id)
{
  cJSON *params = cJSON_CreateObject();
  cJSON_AddStringToObject(params, "sessionId", session_id.c_str());
  auto doc = Call("dap.attach", params);
  return doc && doc->root && cJSON_GetObjectItem(doc->root, "result") != nullptr;
}

// --- term.* helpers ---

// For the term.* calls nobody waits on. An empty reply (not connected, timed
// out, connection gone) was logged where it failed.
static void LogTermFailure(const char *method, const std::string &session_id, const RefCnt<JsonDocument> &reply)
{
  if (!reply || !reply->root || cJSON_GetObjectItem(reply->root, "result")) return;
  cJSON *error = cJSON_GetObjectItem(reply->root, "error");
  cJSON *message = error ? cJSON_GetObjectItem(error, "message") : nullptr;
  Doctor::LogError("RemoteClient: %s for session %s failed: %s", method, session_id.c_str(),
                   cJSON_IsString(message) ? message->valuestring : "no result");
}

auto RemoteClient::TermStart(int cols, int rows) -> std::optional<std::string>
{
  cJSON *params = cJSON_CreateObject();
  cJSON_AddNumberToObject(params, "cols", cols);
  cJSON_AddNumberToObject(params, "rows", rows);

  auto doc = Call("term.start", params);
  if (!doc || !doc->root) return std::nullopt;
  cJSON *result = cJSON_GetObjectItem(doc->root, "result");
  if (!result) return std::nullopt;
  cJSON *sid = cJSON_GetObjectItem(result, "sessionId");
  if (!sid || !sid->valuestring) return std::nullopt;

  std::string session_id = sid->valuestring;
  std::lock_guard<std::mutex> lock(sessions_mtx);
  active_term_sessions[session_id] = TrackedTermSession{.session_id = session_id, .cols = cols, .rows = rows};
  return session_id;
}

bool RemoteClient::TermWrite(const std::string &session_id, const std::string &data)
{
  cJSON *params = cJSON_CreateObject();
  cJSON_AddStringToObject(params, "sessionId", session_id.c_str());
  std::span<const U8> bytes((const U8*)data.data(), data.size());
  std::string encoded = Base64::Encode(bytes);
  cJSON_AddStringToObject(params, "dataBase64", encoded.c_str());
  // Each keystroke went through a blocking Call: a round trip on the UI
  // thread. Nothing here needs the answer, so it's only logged if bad.
  return CallAsync("term.write", params, [session_id](RefCnt<JsonDocument> reply) {
    LogTermFailure("term.write", session_id, reply);
  });
}

bool RemoteClient::TermResize(const std::string &session_id, int cols, int rows)
{
  cJSON *params = cJSON_CreateObject();
  cJSON_AddStringToObject(params, "sessionId", session_id.c_str());
  cJSON_AddNumberToObject(params, "cols", cols);
  cJSON_AddNumberToObject(params, "rows", rows);
  {
    // The size asked for, without waiting to hear it was applied.
    std::lock_guard<std::mutex> lock(sessions_mtx);
    auto it = active_term_sessions.find(session_id);
    if (it != active_term_sessions.end()) {
      it->second.cols = cols;
      it->second.rows = rows;
    }
  }
  return CallAsync("term.resize", params, [session_id](RefCnt<JsonDocument> reply) {
    LogTermFailure("term.resize", session_id, reply);
  });
}

bool RemoteClient::TermStop(const std::string &session_id)
{
  cJSON *params = cJSON_CreateObject();
  cJSON_AddStringToObject(params, "sessionId", session_id.c_str());
  auto doc = Call("term.stop", params);
  {
    std::lock_guard<std::mutex> lock(sessions_mtx);
    active_term_sessions.erase(session_id);
  }
  return doc && doc->root && cJSON_GetObjectItem(doc->root, "result") != nullptr;
}

bool RemoteClient::TermAttach(const std::string &session_id)
{
  cJSON *params = cJSON_CreateObject();
  cJSON_AddStringToObject(params, "sessionId", session_id.c_str());
  auto doc = Call("term.attach", params);
  return doc && doc->root && cJSON_GetObjectItem(doc->root, "result") != nullptr;
}
