#include "ClaudeBridge.hpp"
#include "LSP/JsonWriter.hpp"
#include "Basics/FS.hpp"
#include "Basics/SameToken.hpp"
#include "Doctor/Doctor.hpp"
#include "cJSON.h"

#include <cctype>
#include <filesystem>
#include <random>
#include <sstream>
#include <iomanip>
#include <iostream>

#ifdef _WIN32
#include <process.h>
#else
#include <unistd.h>
#endif

#if !defined(REDACTOR_WEB)
#include <ixwebsocket/IXWebSocketServer.h>
#include <ixwebsocket/IXWebSocket.h>
#include <ixwebsocket/IXUuid.h>
#include <ixwebsocket/IXGetFreePort.h>
#endif

static std::string GenerateRandomToken() {
  std::random_device rd;
  std::mt19937_64 gen(rd());
  std::uniform_int_distribution<uint64_t> dis;
  uint64_t part1 = dis(gen);
  uint64_t part2 = dis(gen);

  std::ostringstream ss;
  ss << std::hex << std::setfill('0') << std::setw(16) << part1 << std::setw(16) << part2;
  return ss.str();
}

ClaudeBridge::ClaudeBridge(MainInbox *main_inbox) : inbox(main_inbox) {}

ClaudeBridge::~ClaudeBridge() {
  Stop();
}

std::string ClaudeBridge::NormalizeWorkspaceDir(const std::string &ws_dir) {
  std::string dir = ws_dir;
  if (dir.empty()) {
    std::error_code ec;
    dir = std::filesystem::current_path(ec).string();
  } else {
    std::error_code ec;
    std::filesystem::path abs = std::filesystem::absolute(dir, ec);
    if (!ec) dir = abs.lexically_normal().string();
  }
  // Node's path.resolve() (used by the Claude CLI for workspace matching) strips
  // trailing separators; keep ours in sync so folder-equality checks still match.
  while (dir.size() > 1 && (dir.back() == '/' || dir.back() == '\\')) {
    dir.pop_back();
  }
  return dir;
}

void ClaudeBridge::WriteLockFile() {
#if !defined(REDACTOR_WEB)
  // Discovery lockfile at ~/.claude/ide/<port>.lock
  std::string home_dir;
  const char *h = getenv("HOME");
  if (h) home_dir = h;
#ifdef _WIN32
  const char *userprofile = getenv("USERPROFILE");
  if (userprofile) home_dir = userprofile;
#endif

  if (!home_dir.empty()) {
    // The lockfile holds the auth token: only this user may read it.
    std::string dir = home_dir + "/.claude/ide";
    if (FS::Local::CreatePrivateDir(dir)) {
      lockfile_path = dir + "/" + std::to_string(port) + ".lock";

      JsonDocument root(cJSON_CreateObject());
      cJSON_AddNumberToObject(root.root, "port", port);
      cJSON *folders = cJSON_CreateArray();
      cJSON_AddItemToArray(folders, cJSON_CreateString(this->workspace_dir.c_str()));
      cJSON_AddItemToObject(root.root, "workspaceFolders", folders);
      cJSON_AddStringToObject(root.root, "ideName", "Redactor");
      cJSON_AddStringToObject(root.root, "transport", "ws");
      cJSON_AddNumberToObject(root.root, "pid", (double)
#ifdef _WIN32
        _getpid()
#else
        getpid()
#endif
      );
      cJSON_AddBoolToObject(root.root, "runningInWindows",
#ifdef _WIN32
        true
#else
        false
#endif
      );
      cJSON_AddStringToObject(root.root, "authToken", this->token.c_str());

      if (auto s = JsonPrint(root.root)) {
        FS::Local::WritePrivateFile(lockfile_path, {(U8*)s->data(), s->size()});
      }
    }
  }
#endif
}

void ClaudeBridge::SetWorkspaceDir(const std::string &dir) {
  if (dir == workspace_given) return;
  workspace_given = dir;
  std::string normalized = NormalizeWorkspaceDir(dir);
  if (normalized == workspace_dir) return;
  workspace_dir = normalized;
  Doctor::LogInfo("ClaudeBridge: workspace is now %s", workspace_dir.c_str());
#if !defined(REDACTOR_WEB)
  if (running) WriteLockFile();
#endif
}

bool ClaudeBridge::Start(const std::string &ws_dir, int explicit_port) {
  std::lock_guard<std::mutex> lock(mtx);
  if (running) return true;
  if (!inbox) {
    Doctor::LogError("ClaudeBridge: no MainInbox to hand messages to the main thread");
    return false;
  }

  this->workspace_given = ws_dir;
  this->workspace_dir = NormalizeWorkspaceDir(ws_dir);

  this->token = GenerateRandomToken();

#if !defined(REDACTOR_WEB)
  int listen_port = (explicit_port > 0) ? explicit_port : ix::getFreePort();
  server = Box<ix::WebSocketServer>::Make(listen_port, "127.0.0.1");
  auto res = server->listen();
  if (!res.first) {
    Doctor::LogError("ClaudeBridge: Failed to listen on 127.0.0.1:%d: %s", listen_port, res.second.c_str());
    server = Box<ix::WebSocketServer>();
    return false;
  }

  this->port = listen_port;

  WriteLockFile();

  // What this session's callbacks post with: Stop cancels it, so whatever
  // they posted and is still waiting is dropped.
  this->session = CancelToken();
  server->setOnConnectionCallback([this, inbox = this->inbox, session = this->session](std::weak_ptr<ix::WebSocket> weak_ws,
                                         std::shared_ptr<ix::ConnectionState> connection_state) {
    auto ws = weak_ws.lock();
    if (!ws) return;
    std::string connection_id = connection_state->getId();
    ws->setOnMessageCallback([this, inbox, session, weak_ws, connection_id](const ix::WebSocketMessagePtr &msg) {
      auto ws_conn = weak_ws.lock();
      if (!ws_conn) return;
      if (msg->type == ix::WebSocketMessageType::Open) {
        Doctor::LogInfo("ClaudeBridge: incoming connection, uri=%s headers=%d",
                         msg->openInfo.uri.c_str(), (int)msg->openInfo.headers.size());
        for (auto &kv : msg->openInfo.headers) {
          // The auth header carries the token: name it, never print it.
          // Header names are case-insensitive; the map keeps the client's case.
          std::string name = kv.first;
          for (char &c : name) c = (char)std::tolower((unsigned char)c);
          bool secret = name == "x-claude-code-ide-authorization";
          Doctor::LogInfo("ClaudeBridge:   header %s = %s", kv.first.c_str(),
                          secret ? "<redacted>" : kv.second.c_str());
        }
        // Claude Code always sends the lockfile's token in this header. Without
        // it, any local process (or a web page, through the browser) that
        // finds the port could drive the editor.
        auto it = msg->openInfo.headers.find("x-claude-code-ide-authorization");
        if (it == msg->openInfo.headers.end()) {
          Doctor::LogError("ClaudeBridge: rejecting connection, no auth header");
          ws_conn->close(4001, "Unauthorized token");
          return;
        }
        if (!SameToken(it->second, this->token)) {
          Doctor::LogError("ClaudeBridge: rejecting connection, token mismatch");
          ws_conn->close(4001, "Unauthorized token");
          return;
        }
        Doctor::LogInfo("ClaudeBridge: connection accepted");
        std::lock_guard<std::mutex> client_lock(this->mtx);
        this->accepted_connections.insert(connection_id);
        this->active_client = weak_ws;
        // A new client hasn't seen any selection yet: let the next
        // NotifySelectionChanged through even if it matches the last one.
        this->has_last_selection = false;
      } else if (msg->type == ix::WebSocketMessageType::Message) {
        // Frames sent along with a rejected handshake arrive before its
        // asynchronous close: drop them unread (and unlogged).
        {
          std::lock_guard<std::mutex> client_lock(this->mtx);
          if (this->accepted_connections.count(connection_id) == 0) return;
        }
        Doctor::LogInfo("ClaudeBridge: message in: %s", msg->str.c_str());
        inbox->Post(session, [this, weak_ws, raw = msg->str] { this->HandleMessage(weak_ws, raw); });
      } else if (msg->type == ix::WebSocketMessageType::Close) {
        Doctor::LogInfo("ClaudeBridge: connection closed, code=%d reason=%s",
                         (int)msg->closeInfo.code, msg->closeInfo.reason.c_str());
        std::lock_guard<std::mutex> client_lock(this->mtx);
        this->accepted_connections.erase(connection_id);
        if (this->active_client.lock() == ws_conn) {
          this->active_client.reset();
        }
      } else if (msg->type == ix::WebSocketMessageType::Error) {
        Doctor::LogError("ClaudeBridge: connection error: %s", msg->errorInfo.reason.c_str());
      }
    });
  });

  server->start();
#endif

  this->running = true;
  Doctor::LogInfo("ClaudeBridge: Started Claude IDE server on port %d", this->port);
  return true;
}

void ClaudeBridge::Stop() {
  {
    std::lock_guard<std::mutex> lock(mtx);
    if (!running) return;
    this->running = false;
    // Before the server stops: what its threads post from here on, and
    // what they posted and is still waiting, is never handled.
    session.Cancel();
#if !defined(REDACTOR_WEB)
    active_client.reset();
    accepted_connections.clear();
#endif
  }

#if !defined(REDACTOR_WEB)
  // Not under mtx: stopping joins the connection threads, and a closing
  // connection's callback takes mtx (as RedactorServer::Stop). Only the
  // destructor stops it: ix's stop() closes the listening socket without
  // forgetting it, so a stop() before the destructor's closed that fd number
  // twice, by then maybe another thread's socket or pipe.
  server = Box<ix::WebSocketServer>();
#endif
  {
    std::lock_guard<std::mutex> lock(mtx);
    has_last_selection = false;
  }

  if (!lockfile_path.empty()) {
    std::remove(lockfile_path.c_str());
    lockfile_path.clear();
  }

  Doctor::LogInfo("ClaudeBridge: Stopped Claude IDE server");
}

#if !defined(REDACTOR_WEB)
void ClaudeBridge::HandleMessage(const std::weak_ptr<ix::WebSocket> &client, const std::string &raw) {
  inbox->AssertMainThread();
  // A deferred tool's reply runs on the main thread too (openDiff once the
  // user decides, the PR tools from the job pool's done callback);
  // sendText is safe from any thread anyway.
  auto send_later = [client](const std::string &response) {
    Doctor::LogInfo("ClaudeBridge: deferred message out: %s", response.c_str());
    if (auto c = client.lock()) c->sendText(response);
  };
  std::string response = HandleJsonRpc(raw, send_later);
  if (response.empty()) return;
  Doctor::LogInfo("ClaudeBridge: message out: %s", response.c_str());
  if (auto c = client.lock()) c->sendText(response);
}
#endif

static std::string _CbStrArg(cJSON *args, const char *key) {
  cJSON *item = args ? cJSON_GetObjectItem(args, key) : nullptr;
  return (item && cJSON_IsString(item)) ? item->valuestring : "";
}

// MCP tools/call result: one text content item per string.
static cJSON *_CbToolResult(const std::vector<std::string> &texts) {
  cJSON *result = cJSON_CreateObject();
  cJSON *content_arr = cJSON_CreateArray();
  for (const auto &text : texts) {
    cJSON *content_item = cJSON_CreateObject();
    cJSON_AddStringToObject(content_item, "type", "text");
    cJSON_AddStringToObject(content_item, "text", text.c_str());
    cJSON_AddItemToArray(content_arr, content_item);
  }
  cJSON_AddItemToObject(result, "content", content_arr);
  return result;
}

static std::string _CbDeferredResponse(const std::string &id_json, const std::vector<std::string> &texts) {
  JsonDocument resp(cJSON_CreateObject());
  cJSON_AddStringToObject(resp.root, "jsonrpc", "2.0");
  cJSON *id = cJSON_Parse(id_json.c_str());
  cJSON_AddItemToObject(resp.root, "id", id ? id : cJSON_CreateNull());
  cJSON_AddItemToObject(resp.root, "result", _CbToolResult(texts));
  return JsonPrint(resp.root).value_or("{}");
}

std::string ClaudeBridge::HandleJsonRpc(const std::string &raw_json,
                                        std::function<void(const std::string &)> send_later) {
  JsonDocument req(cJSON_Parse(raw_json.c_str()));
  if (!req.root) {
    return "{\"jsonrpc\":\"2.0\",\"error\":{\"code\":-32700,\"message\":\"Parse error\"},\"id\":null}";
  }

  cJSON *id_item = cJSON_GetObjectItem(req.root, "id");
  cJSON *method_item = cJSON_GetObjectItem(req.root, "method");
  cJSON *params_item = cJSON_GetObjectItem(req.root, "params");

  std::string method = (method_item && cJSON_IsString(method_item)) ? method_item->valuestring : "";

  // JSON-RPC 2.0: a request with no "id" member is a notification and must
  // never receive a response, regardless of method or outcome.
  if (!id_item) {
    return "";
  }

  bool deferred = false;
  JsonDocument resp(cJSON_CreateObject());
  cJSON_AddStringToObject(resp.root, "jsonrpc", "2.0");

  if (cJSON_IsNumber(id_item)) {
    cJSON_AddNumberToObject(resp.root, "id", id_item->valuedouble);
  } else if (cJSON_IsString(id_item)) {
    cJSON_AddStringToObject(resp.root, "id", id_item->valuestring);
  } else {
    cJSON_AddNullToObject(resp.root, "id");
  }

  if (method == "initialize") {
    cJSON *result = cJSON_CreateObject();
    cJSON_AddStringToObject(result, "protocolVersion", "2024-11-05");

    cJSON *caps = cJSON_CreateObject();
    cJSON_AddItemToObject(caps, "tools", cJSON_CreateObject());
    cJSON_AddItemToObject(result, "capabilities", caps);

    cJSON *server_info = cJSON_CreateObject();
    cJSON_AddStringToObject(server_info, "name", "Redactor");
    cJSON_AddStringToObject(server_info, "version", "1.0.0");
    cJSON_AddItemToObject(result, "serverInfo", server_info);

    cJSON_AddItemToObject(resp.root, "result", result);
  } else if (method == "ping") {
    cJSON_AddItemToObject(resp.root, "result", cJSON_CreateObject());
  } else if (method == "tools/list") {
    cJSON *result = cJSON_CreateObject();
    cJSON *tools_arr = cJSON_CreateArray();

    auto add_tool = [&](const char *name, const char *desc, cJSON *props, cJSON *required) {
      cJSON *tool = cJSON_CreateObject();
      cJSON_AddStringToObject(tool, "name", name);
      cJSON_AddStringToObject(tool, "description", desc);
      cJSON *schema = cJSON_CreateObject();
      cJSON_AddStringToObject(schema, "type", "object");
      cJSON_AddItemToObject(schema, "properties", props ? props : cJSON_CreateObject());
      if (required) {
        cJSON_AddItemToObject(schema, "required", required);
      }
      cJSON_AddItemToObject(tool, "inputSchema", schema);
      cJSON_AddItemToArray(tools_arr, tool);
    };

    // 1. getCurrentSelection
    add_tool("getCurrentSelection", "Get the user's active editor selection, cursor range, and file path in Redactor", nullptr, nullptr);

    // 2. getOpenEditors
    add_tool("getOpenEditors", "Get the list of currently open tabs and files in Redactor", nullptr, nullptr);

    // 3. getWorkspaceFolders
    add_tool("getWorkspaceFolders", "Get the workspace root directories opened in Redactor", nullptr, nullptr);

    // 4. getDiagnostics
    {
      cJSON *props = cJSON_CreateObject();
      cJSON *uri_prop = cJSON_CreateObject();
      cJSON_AddStringToObject(uri_prop, "type", "string");
      cJSON_AddStringToObject(uri_prop, "description", "Optional file URI (file://...) or path to get diagnostics for; omit for all files");
      cJSON_AddItemToObject(props, "uri", uri_prop);
      add_tool("getDiagnostics", "Get language server diagnostics (errors, warnings) in Redactor", props, nullptr);
    }

    // 5. openFile
    {
      cJSON *props = cJSON_CreateObject();
      cJSON *path_prop = cJSON_CreateObject();
      cJSON_AddStringToObject(path_prop, "type", "string");
      cJSON_AddItemToObject(props, "path", path_prop);
      cJSON *line_prop = cJSON_CreateObject();
      cJSON_AddStringToObject(line_prop, "type", "integer");
      cJSON_AddItemToObject(props, "line", line_prop);
      cJSON *col_prop = cJSON_CreateObject();
      cJSON_AddStringToObject(col_prop, "type", "integer");
      cJSON_AddItemToObject(props, "column", col_prop);

      cJSON *req_arr = cJSON_CreateArray();
      cJSON_AddItemToArray(req_arr, cJSON_CreateString("path"));
      add_tool("openFile", "Open a file tab in Redactor and focus it, optionally navigating to a line and column", props, req_arr);
    }

    // 6. openDiff (blocks until the user saves or rejects the proposal)
    {
      cJSON *props = cJSON_CreateObject();
      const char *string_args[] = {"old_file_path", "new_file_path", "new_file_contents", "tab_name"};
      cJSON *req_arr = cJSON_CreateArray();
      for (const char *arg : string_args) {
        cJSON *prop = cJSON_CreateObject();
        cJSON_AddStringToObject(prop, "type", "string");
        cJSON_AddItemToObject(props, arg, prop);
        cJSON_AddItemToArray(req_arr, cJSON_CreateString(arg));
      }
      add_tool("openDiff", "Show proposed file contents in a Redactor review tab and wait for the user to save or reject them", props, req_arr);
    }

    // 7. saveDocument
    {
      cJSON *props = cJSON_CreateObject();
      cJSON *path_prop = cJSON_CreateObject();
      cJSON_AddStringToObject(path_prop, "type", "string");
      cJSON_AddItemToObject(props, "path", path_prop);

      cJSON *req_arr = cJSON_CreateArray();
      cJSON_AddItemToArray(req_arr, cJSON_CreateString("path"));
      add_tool("saveDocument", "Save a file in Redactor", props, req_arr);
    }

    // 8. closeAllDiffTabs
    add_tool("closeAllDiffTabs", "Close all open diff tabs in Redactor", nullptr, nullptr);

    // 8b. close_tab
    {
      cJSON *props = cJSON_CreateObject();
      cJSON *tab_prop = cJSON_CreateObject();
      cJSON_AddStringToObject(tab_prop, "type", "string");
      cJSON_AddItemToObject(props, "tab_name", tab_prop);
      cJSON *req_arr = cJSON_CreateArray();
      cJSON_AddItemToArray(req_arr, cJSON_CreateString("tab_name"));
      add_tool("close_tab", "Close the Redactor review tab opened by openDiff with this tab_name", props, req_arr);
    }

    // 9. findReferences
    {
      cJSON *props = cJSON_CreateObject();
      cJSON *path_prop = cJSON_CreateObject();
      cJSON_AddStringToObject(path_prop, "type", "string");
      cJSON_AddItemToObject(props, "path", path_prop);
      cJSON *line_prop = cJSON_CreateObject();
      cJSON_AddStringToObject(line_prop, "type", "integer");
      cJSON_AddItemToObject(props, "line", line_prop);
      cJSON *col_prop = cJSON_CreateObject();
      cJSON_AddStringToObject(col_prop, "type", "integer");
      cJSON_AddItemToObject(props, "column", col_prop);

      cJSON *req_arr = cJSON_CreateArray();
      cJSON_AddItemToArray(req_arr, cJSON_CreateString("path"));
      cJSON_AddItemToArray(req_arr, cJSON_CreateString("line"));
      cJSON_AddItemToArray(req_arr, cJSON_CreateString("column"));
      add_tool("findReferences", "Find all references to the symbol at the given file location using LSP", props, req_arr);
    }

    // 10. getCodeActions
    {
      cJSON *props = cJSON_CreateObject();
      cJSON *path_prop = cJSON_CreateObject();
      cJSON_AddStringToObject(path_prop, "type", "string");
      cJSON_AddItemToObject(props, "path", path_prop);
      cJSON *start_l = cJSON_CreateObject();
      cJSON_AddStringToObject(start_l, "type", "integer");
      cJSON_AddItemToObject(props, "startLine", start_l);
      cJSON *start_c = cJSON_CreateObject();
      cJSON_AddStringToObject(start_c, "type", "integer");
      cJSON_AddItemToObject(props, "startColumn", start_c);
      cJSON *end_l = cJSON_CreateObject();
      cJSON_AddStringToObject(end_l, "type", "integer");
      cJSON_AddItemToObject(props, "endLine", end_l);
      cJSON *end_c = cJSON_CreateObject();
      cJSON_AddStringToObject(end_c, "type", "integer");
      cJSON_AddItemToObject(props, "endColumn", end_c);

      cJSON *req_arr = cJSON_CreateArray();
      cJSON_AddItemToArray(req_arr, cJSON_CreateString("path"));
      add_tool("getCodeActions", "Get available code actions and quick fixes for a file range using LSP", props, req_arr);
    }

    // 11. formatDocument
    {
      cJSON *props = cJSON_CreateObject();
      cJSON *path_prop = cJSON_CreateObject();
      cJSON_AddStringToObject(path_prop, "type", "string");
      cJSON_AddItemToObject(props, "path", path_prop);

      cJSON *req_arr = cJSON_CreateArray();
      cJSON_AddItemToArray(req_arr, cJSON_CreateString("path"));
      add_tool("formatDocument", "Format a document using the configured LSP language server", props, req_arr);
    }

    // 12. renameSymbol
    {
      cJSON *props = cJSON_CreateObject();
      cJSON *path_prop = cJSON_CreateObject();
      cJSON_AddStringToObject(path_prop, "type", "string");
      cJSON_AddItemToObject(props, "path", path_prop);
      cJSON *line_prop = cJSON_CreateObject();
      cJSON_AddStringToObject(line_prop, "type", "integer");
      cJSON_AddItemToObject(props, "line", line_prop);
      cJSON *col_prop = cJSON_CreateObject();
      cJSON_AddStringToObject(col_prop, "type", "integer");
      cJSON_AddItemToObject(props, "column", col_prop);
      cJSON *name_prop = cJSON_CreateObject();
      cJSON_AddStringToObject(name_prop, "type", "string");
      cJSON_AddItemToObject(props, "newName", name_prop);

      cJSON *req_arr = cJSON_CreateArray();
      cJSON_AddItemToArray(req_arr, cJSON_CreateString("path"));
      cJSON_AddItemToArray(req_arr, cJSON_CreateString("line"));
      cJSON_AddItemToArray(req_arr, cJSON_CreateString("column"));
      cJSON_AddItemToArray(req_arr, cJSON_CreateString("newName"));
      add_tool("renameSymbol", "Rename the symbol across the workspace using LSP", props, req_arr);
    }

    // 13. getSignatureHelp
    {
      cJSON *props = cJSON_CreateObject();
      cJSON *path_prop = cJSON_CreateObject();
      cJSON_AddStringToObject(path_prop, "type", "string");
      cJSON_AddItemToObject(props, "path", path_prop);
      cJSON *line_prop = cJSON_CreateObject();
      cJSON_AddStringToObject(line_prop, "type", "integer");
      cJSON_AddItemToObject(props, "line", line_prop);
      cJSON *col_prop = cJSON_CreateObject();
      cJSON_AddStringToObject(col_prop, "type", "integer");
      cJSON_AddItemToObject(props, "column", col_prop);

      cJSON *req_arr = cJSON_CreateArray();
      cJSON_AddItemToArray(req_arr, cJSON_CreateString("path"));
      cJSON_AddItemToArray(req_arr, cJSON_CreateString("line"));
      cJSON_AddItemToArray(req_arr, cJSON_CreateString("column"));
      add_tool("getSignatureHelp", "Get active function signatures, parameter hints, and documentation at cursor position using LSP", props, req_arr);
    }

    // getPullRequests / planPrMerge (read-only: nothing here merges)
    add_tool("getPullRequests", "List the open GitHub pull requests of the workspace's repository as stacks (bottom first), with draft, checks and conflict state. Read-only.", nullptr, nullptr);
    {
      cJSON *props = cJSON_CreateObject();
      cJSON *pr_prop = cJSON_CreateObject();
      cJSON_AddStringToObject(pr_prop, "type", "integer");
      cJSON_AddStringToObject(pr_prop, "description", "Plan the merge of the stack from its bottom PR up to and including this pull request number");
      cJSON_AddItemToObject(props, "pr", pr_prop);
      cJSON *req_arr = cJSON_CreateArray();
      cJSON_AddItemToArray(req_arr, cJSON_CreateString("pr"));
      add_tool("planPrMerge", "Show the gh commands that would merge a stack of pull requests, in order. Runs nothing: only the user can merge, from the Pull Requests sidebar in Redactor.", props, req_arr);
    }

    cJSON_AddItemToObject(result, "tools", tools_arr);
    cJSON_AddItemToObject(resp.root, "result", result);
  } else if (method == "tools/call") {
    cJSON *name_item = cJSON_GetObjectItem(params_item, "name");
    cJSON *args_item = cJSON_GetObjectItem(params_item, "arguments");
    std::string tool_name = (name_item && cJSON_IsString(name_item)) ? name_item->valuestring : "";

    std::string text_output;

    if (tool_name == "getCurrentSelection") {
      text_output = ToolGetCurrentSelection();
    } else if (tool_name == "getOpenEditors") {
      text_output = ToolGetOpenEditors();
    } else if (tool_name == "getWorkspaceFolders") {
      text_output = ToolGetWorkspaceFolders();
    } else if (tool_name == "getDiagnostics") {
      std::string uri;
      if (args_item) {
        cJSON *u = cJSON_GetObjectItem(args_item, "uri");
        if (u && cJSON_IsString(u)) uri = u->valuestring;
      }
      text_output = ToolGetDiagnostics(uri);
    } else if (tool_name == "openFile") {
      std::string path;
      int line = 1, col = 0;
      if (args_item) {
        cJSON *p = cJSON_GetObjectItem(args_item, "path");
        if (p && cJSON_IsString(p)) path = p->valuestring;
        cJSON *l = cJSON_GetObjectItem(args_item, "line");
        if (l && cJSON_IsNumber(l)) line = (int)l->valuedouble;
        cJSON *c = cJSON_GetObjectItem(args_item, "column");
        if (c && cJSON_IsNumber(c)) col = (int)c->valuedouble;
      }
      text_output = ToolOpenFile(path, line, col);
    } else if (tool_name == "openDiff") {
      std::string old_path = _CbStrArg(args_item, "old_file_path");
      std::string new_path = _CbStrArg(args_item, "new_file_path");
      std::string contents = _CbStrArg(args_item, "new_file_contents");
      std::string tab_name = _CbStrArg(args_item, "tab_name");
      // Older Redactor clients send {path, newContent}.
      if (new_path.empty()) new_path = _CbStrArg(args_item, "path");
      if (contents.empty()) contents = _CbStrArg(args_item, "newContent");
      if (old_path.empty()) old_path = new_path;
      if (tab_name.empty()) tab_name = new_path;

      if (delegates.openDiff && send_later && !new_path.empty()) {
        std::string id_json = JsonPrint(id_item).value_or("null");
        delegates.openDiff(old_path, new_path, contents, tab_name,
                           [id_json, send_later](const std::vector<std::string> &texts) {
                             send_later(_CbDeferredResponse(id_json, texts));
                           });
        deferred = true;
        goto finish_response;
      }
      // Nowhere to show it (no UI, or no way to answer later).
      text_output = "DIFF_REJECTED";
    } else if (tool_name == "getPullRequests" || tool_name == "planPrMerge") {
      bool plan = tool_name == "planPrMerge";
      cJSON *pr_arg = args_item ? cJSON_GetObjectItem(args_item, "pr") : nullptr;
      int upto = cJSON_IsNumber(pr_arg) ? (int)pr_arg->valuedouble : 0;
      bool available = plan ? (bool)delegates.planPrMerge : (bool)delegates.getPullRequests;
      if (plan && upto <= 0) {
        text_output = "{\"success\":false,\"message\":\"pr (a pull request number) is required\"}";
      } else if (available && send_later) {
        std::string id_json = JsonPrint(id_item).value_or("null");
        ClaudeToolReply reply = [id_json, send_later](const std::vector<std::string> &texts) {
          send_later(_CbDeferredResponse(id_json, texts));
        };
        if (plan) delegates.planPrMerge(upto, reply);
        else delegates.getPullRequests(reply);
        deferred = true;
        goto finish_response;
      } else {
        text_output = "{\"success\":false,\"message\":\"Pull requests are not available here\"}";
      }
    } else if (tool_name == "saveDocument") {
      std::string path;
      if (args_item) {
        cJSON *p = cJSON_GetObjectItem(args_item, "path");
        if (p && cJSON_IsString(p)) path = p->valuestring;
      }
      text_output = ToolSaveDocument(path);
    } else if (tool_name == "close_tab") {
      text_output = ToolCloseTab(_CbStrArg(args_item, "tab_name"));
    } else if (tool_name == "closeAllDiffTabs") {
      text_output = ToolCloseAllDiffTabs();
    } else if (tool_name == "findReferences") {
      std::string path;
      int line = 0, col = 0;
      if (args_item) {
        cJSON *p = cJSON_GetObjectItem(args_item, "path");
        if (p && cJSON_IsString(p)) path = p->valuestring;
        cJSON *l = cJSON_GetObjectItem(args_item, "line");
        if (l && cJSON_IsNumber(l)) line = (int)l->valuedouble;
        cJSON *c = cJSON_GetObjectItem(args_item, "column");
        if (c && cJSON_IsNumber(c)) col = (int)c->valuedouble;
      }
      text_output = ToolFindReferences(path, line, col);
    } else if (tool_name == "getCodeActions") {
      std::string path;
      int start_l = 0, start_c = 0, end_l = 0, end_c = 0;
      if (args_item) {
        cJSON *p = cJSON_GetObjectItem(args_item, "path");
        if (p && cJSON_IsString(p)) path = p->valuestring;
        cJSON *sl = cJSON_GetObjectItem(args_item, "startLine");
        if (sl && cJSON_IsNumber(sl)) start_l = (int)sl->valuedouble;
        cJSON *sc = cJSON_GetObjectItem(args_item, "startColumn");
        if (sc && cJSON_IsNumber(sc)) start_c = (int)sc->valuedouble;
        cJSON *el = cJSON_GetObjectItem(args_item, "endLine");
        if (el && cJSON_IsNumber(el)) end_l = (int)el->valuedouble;
        cJSON *ec = cJSON_GetObjectItem(args_item, "endColumn");
        if (ec && cJSON_IsNumber(ec)) end_c = (int)ec->valuedouble;
      }
      text_output = ToolGetCodeActions(path, start_l, start_c, end_l, end_c);
    } else if (tool_name == "formatDocument") {
      std::string path;
      if (args_item) {
        cJSON *p = cJSON_GetObjectItem(args_item, "path");
        if (p && cJSON_IsString(p)) path = p->valuestring;
      }
      text_output = ToolFormatDocument(path);
    } else if (tool_name == "renameSymbol") {
      std::string path, new_name;
      int line = 0, col = 0;
      if (args_item) {
        cJSON *p = cJSON_GetObjectItem(args_item, "path");
        if (p && cJSON_IsString(p)) path = p->valuestring;
        cJSON *l = cJSON_GetObjectItem(args_item, "line");
        if (l && cJSON_IsNumber(l)) line = (int)l->valuedouble;
        cJSON *c = cJSON_GetObjectItem(args_item, "column");
        if (c && cJSON_IsNumber(c)) col = (int)c->valuedouble;
        cJSON *n = cJSON_GetObjectItem(args_item, "newName");
        if (n && cJSON_IsString(n)) new_name = n->valuestring;
      }
      text_output = ToolRenameSymbol(path, line, col, new_name);
    } else if (tool_name == "getSignatureHelp") {
      std::string path;
      int line = 0, col = 0;
      if (args_item) {
        cJSON *p = cJSON_GetObjectItem(args_item, "path");
        if (p && cJSON_IsString(p)) path = p->valuestring;
        cJSON *l = cJSON_GetObjectItem(args_item, "line");
        if (l && cJSON_IsNumber(l)) line = (int)l->valuedouble;
        cJSON *c = cJSON_GetObjectItem(args_item, "column");
        if (c && cJSON_IsNumber(c)) col = (int)c->valuedouble;
      }
      text_output = ToolGetSignatureHelp(path, line, col);
    } else {
      cJSON *err = cJSON_CreateObject();
      cJSON_AddNumberToObject(err, "code", -32601);
      cJSON_AddStringToObject(err, "message", ("Unknown tool: " + tool_name).c_str());
      cJSON_AddItemToObject(resp.root, "error", err);
      goto finish_response;
    }

    cJSON_AddItemToObject(resp.root, "result", _CbToolResult({text_output}));
  } else {
    cJSON *err = cJSON_CreateObject();
    cJSON_AddNumberToObject(err, "code", -32601);
    cJSON_AddStringToObject(err, "message", "Method not found");
    cJSON_AddItemToObject(resp.root, "error", err);
  }

finish_response:
  if (deferred) {
    return "";
  }
  std::string response_payload = JsonPrint(resp.root).value_or("{}");
  return response_payload;
}

std::string ClaudeBridge::ToolGetCurrentSelection() {
  if (delegates.getCurrentSelection) {
    return delegates.getCurrentSelection();
  }
  return "{\"success\":false,\"message\":\"No active editor found\"}";
}

std::string ClaudeBridge::ToolGetOpenEditors() {
  if (delegates.getOpenEditors) {
    return delegates.getOpenEditors();
  }
  return "{\"editors\":[]}";
}

std::string ClaudeBridge::ToolGetWorkspaceFolders() {
  if (delegates.getWorkspaceFolders) {
    return delegates.getWorkspaceFolders();
  }
  JsonDocument root(cJSON_CreateObject());
  cJSON *folders_arr = cJSON_CreateArray();
  std::string ws = this->workspace_dir.empty() ? "." : this->workspace_dir;
  cJSON_AddItemToArray(folders_arr, cJSON_CreateString(ws.c_str()));
  cJSON_AddItemToObject(root.root, "workspaceFolders", folders_arr);

  return JsonPrint(root.root).value_or("{}");
}

std::string ClaudeBridge::ToolGetDiagnostics(const std::string &uri_filter) {
  if (delegates.getDiagnostics) {
    return delegates.getDiagnostics(uri_filter);
  }
  return "[]";
}

std::string ClaudeBridge::ToolOpenFile(const std::string &path, int line, int col) {
  if (delegates.openFile) {
    return delegates.openFile(path, line, col);
  }
  if (path.empty()) {
    return "{\"success\":false,\"error\":\"File path cannot be empty\"}";
  }
  JsonDocument r(cJSON_CreateObject());
  cJSON_AddBoolToObject(r.root, "success", true);
  cJSON_AddStringToObject(r.root, "path", path.c_str());
  return JsonPrint(r.root).value_or("{}");
}

std::string ClaudeBridge::ToolSaveDocument(const std::string &path) {
  if (delegates.saveDocument) {
    return delegates.saveDocument(path);
  }
  if (path.empty()) {
    return "{\"success\":false,\"error\":\"File path cannot be empty\"}";
  }
  JsonDocument r(cJSON_CreateObject());
  cJSON_AddBoolToObject(r.root, "success", true);
  cJSON_AddStringToObject(r.root, "path", path.c_str());
  return JsonPrint(r.root).value_or("{}");
}

std::string ClaudeBridge::ToolCloseTab(const std::string &tab_name) {
  if (delegates.closeTab) {
    return delegates.closeTab(tab_name);
  }
  return "TAB_CLOSED";
}

std::string ClaudeBridge::ToolCloseAllDiffTabs() {
  if (delegates.closeAllDiffTabs) {
    return delegates.closeAllDiffTabs();
  }
  return "CLOSED_0_DIFF_TABS";
}

std::string ClaudeBridge::ToolFindReferences(const std::string &path, int line, int column) {
  if (delegates.findReferences) {
    return delegates.findReferences(path, line, column);
  }
  return "{\"references\":[]}";
}

std::string ClaudeBridge::ToolGetCodeActions(const std::string &path, int start_l, int start_c, int end_l, int end_c) {
  if (delegates.getCodeActions) {
    return delegates.getCodeActions(path, start_l, start_c, end_l, end_c);
  }
  return "{\"codeActions\":[]}";
}

std::string ClaudeBridge::ToolFormatDocument(const std::string &path) {
  if (delegates.formatDocument) {
    return delegates.formatDocument(path);
  }
  return "{\"success\":false,\"error\":\"Format document delegate not set\"}";
}

std::string ClaudeBridge::ToolRenameSymbol(const std::string &path, int line, int column, const std::string &new_name) {
  if (delegates.renameSymbol) {
    return delegates.renameSymbol(path, line, column, new_name);
  }
  return "{\"success\":false,\"error\":\"Rename symbol delegate not set\"}";
}

std::string ClaudeBridge::ToolGetSignatureHelp(const std::string &path, int line, int column) {
  if (delegates.getSignatureHelp) {
    return delegates.getSignatureHelp(path, line, column);
  }
  return "{\"signatures\":[]}";
}

void ClaudeBridge::SendNotification(const std::string &method, cJSON *params) {
#if !defined(REDACTOR_WEB)
  std::shared_ptr<ix::WebSocket> client;
  {
    std::lock_guard<std::mutex> lock(mtx);
    client = active_client.lock();
  }

  if (client) {
    JsonDocument root(cJSON_CreateObject());
    cJSON_AddStringToObject(root.root, "jsonrpc", "2.0");
    cJSON_AddStringToObject(root.root, "method", method.c_str());
    cJSON_AddItemToObject(root.root, "params", params ? params : cJSON_CreateObject());

    if (auto json = JsonPrint(root.root)) {
      client->sendText(*json);
    }
    return;
  }
#endif
  if (params) cJSON_Delete(params);
}

bool ClaudeBridge::HasClient() const {
#if !defined(REDACTOR_WEB)
  std::lock_guard<std::mutex> lock(mtx);
  return !active_client.expired();
#else
  return false;
#endif
}

void ClaudeBridge::NotifySelectionChanged(const std::string &file, int start_line, int start_col,
                                           int end_line, int end_col, const std::string &selected_text) {
  {
    std::lock_guard<std::mutex> lock(mtx);
    if (has_last_selection && last_selection_file == file &&
        last_selection_start_line == start_line && last_selection_start_col == start_col &&
        last_selection_end_line == end_line && last_selection_end_col == end_col) {
      return;
    }
    has_last_selection = true;
    last_selection_file = file;
    last_selection_start_line = start_line;
    last_selection_start_col = start_col;
    last_selection_end_line = end_line;
    last_selection_end_col = end_col;
  }

  cJSON *params = SelectionToJson(file, start_line, start_col, end_line, end_col, selected_text);
  SendNotification("selection_changed", params);
}

static std::string AbsolutePath(const std::string &file) {
  if (file.empty()) return file;
  std::error_code ec;
  std::filesystem::path abs = std::filesystem::absolute(file, ec);
  return ec ? file : abs.lexically_normal().string();
}

cJSON *ClaudeBridge::SelectionToJson(const std::string &file, int start_line, int start_col,
                                     int end_line, int end_col, const std::string &selected_text) {
  std::string path = AbsolutePath(file);
  cJSON *root = cJSON_CreateObject();
  cJSON_AddStringToObject(root, "text", selected_text.c_str());
  cJSON_AddStringToObject(root, "filePath", path.c_str());
  cJSON_AddStringToObject(root, "fileUrl", ("file://" + path).c_str());

  cJSON *sel = cJSON_CreateObject();
  cJSON *start_obj = cJSON_CreateObject();
  cJSON_AddNumberToObject(start_obj, "line", start_line);
  cJSON_AddNumberToObject(start_obj, "character", start_col);
  cJSON_AddItemToObject(sel, "start", start_obj);
  cJSON *end_obj = cJSON_CreateObject();
  cJSON_AddNumberToObject(end_obj, "line", end_line);
  cJSON_AddNumberToObject(end_obj, "character", end_col);
  cJSON_AddItemToObject(sel, "end", end_obj);
  cJSON_AddBoolToObject(sel, "isEmpty", start_line == end_line && start_col == end_col);
  cJSON_AddItemToObject(root, "selection", sel);
  return root;
}

void ClaudeBridge::NotifyAtMentioned(const std::string &file, int start_line, int end_line,
                                      const std::string &selected_text) {
  cJSON *params = cJSON_CreateObject();
  // The CLI only reads filePath/lineStart/lineEnd (0-based; it adds 1 itself).
  (void)selected_text;
  cJSON_AddStringToObject(params, "filePath", AbsolutePath(file).c_str());
  cJSON_AddNumberToObject(params, "lineStart", start_line);
  cJSON_AddNumberToObject(params, "lineEnd", end_line);

  SendNotification("at_mentioned", params);
}
