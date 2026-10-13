#include "RemoteLspBridge.hpp"
#include "LSP/LspClient.hpp"
#include "Redactor/RemoteClient.hpp"
#include "Doctor/Doctor.hpp"
#include "Basics/RefCnt.hpp"
#include "cJSON.h"
#include <chrono>

namespace {

// What LspClient's own writes to msg_in look like: "Content-Length: n\r\n\r\n{body}".
auto _BridgeBody(const MsgQue::Packet &packet) -> std::string
{
  std::string text((const char *)packet.data(), packet.size());
  size_t split = text.find("\r\n\r\n");
  return split == std::string::npos ? text : text.substr(split + 4);
}

void _BridgeReplaceAll(std::string &text, const std::string &from, const std::string &to)
{
  if (from.empty() || from == to) return;
  for (size_t at = 0; (at = text.find(from, at)) != std::string::npos; at += to.size()) {
    text.replace(at, from.size(), to);
  }
}

auto _BridgePrint(cJSON *json) -> std::string
{
  char *printed = cJSON_PrintUnformatted(json);
  std::string out = printed ? printed : "";
  if (printed) cJSON_free(printed);
  return out;
}

auto _BridgeWithSlash(std::string uri) -> std::string
{
  if (!uri.empty() && uri.back() != '/') uri += '/';
  return uri;
}

} // namespace

RemoteLspBridge::RemoteLspBridge(LspClient *client_ptr, RemoteClient *remote_ptr, std::string path_in)
  : client(client_ptr), remote(remote_ptr), path(std::move(path_in))
{
  this->local_uri = NormalizePath(this->path);
  this->inbox = RefCnt<Inbox>::Make();
  this->thread = std::thread([this] { this->Run(); });
}

RemoteLspBridge::~RemoteLspBridge()
{
  this->stop = true;
  if (this->thread.joinable()) this->thread.join();

  // The client's last messages (didClose, when its editor went away first).
  this->DrainOutgoing();

  std::string id = this->SessionId();
  if (!id.empty() && this->remote) {
    this->remote->ClearLspMessageHandler(id);
    if (this->remote->IsConnected()) this->remote->LspClose(id);
  }
}

auto RemoteLspBridge::SessionId() const -> std::string
{
  std::lock_guard<std::mutex> lock(this->mtx);
  return this->session_id;
}

auto RemoteLspBridge::TranslateUris(std::string message, bool to_server) const -> std::string
{
  std::string local_file, server_file, local_dir, server_dir;
  {
    std::lock_guard<std::mutex> lock(this->mtx);
    local_file = this->local_uri;
    server_file = this->server_uri;
    local_dir = this->local_root;
    server_dir = this->server_root;
  }
  if (server_file.empty()) return message;

  const std::string &from_file = to_server ? local_file : server_file;
  const std::string &to_file = to_server ? server_file : local_file;
  // Quoted: "main.cpp" must not match inside "main.cpp.bak".
  _BridgeReplaceAll(message, "\"" + from_file + "\"", "\"" + to_file + "\"");
  if (!local_dir.empty() && !server_dir.empty()) {
    _BridgeReplaceAll(message, "\"" + (to_server ? local_dir : server_dir), "\"" + (to_server ? server_dir : local_dir));
  }
  return message;
}

void RemoteLspBridge::Inject(const std::string &body)
{
  client->json_rpc.shared->msg_out.Send({(U8 *)body.data(), body.size()});
}

void RemoteLspBridge::Handle(std::string_view body)
{
  cJSON *json = cJSON_ParseWithLength(body.data(), body.size());
  if (!json) return;

  cJSON *method_item = cJSON_GetObjectItemCaseSensitive(json, "method");
  cJSON *id = cJSON_GetObjectItemCaseSensitive(json, "id");
  std::string method = cJSON_IsString(method_item) ? method_item->valuestring : "";

  auto reply = [&](cJSON *result, cJSON *error) {
    cJSON *response = cJSON_CreateObject();
    cJSON_AddStringToObject(response, "jsonrpc", "2.0");
    cJSON_AddItemToObject(response, "id", cJSON_Duplicate(id, 1));
    if (error) cJSON_AddItemToObject(response, "error", error);
    else cJSON_AddItemToObject(response, "result", result);
    this->Inject(_BridgePrint(response));
    cJSON_Delete(response);
  };

  if (method == "initialize" && id) {
    // The server's language server is long initialized; say what this
    // client needs to know to behave (positions in UTF-16, save notices).
    cJSON *capabilities = cJSON_CreateObject();
    cJSON_AddStringToObject(capabilities, "positionEncoding", "utf-16");
    cJSON *sync = cJSON_CreateObject();
    cJSON_AddBoolToObject(sync, "openClose", true);
    cJSON_AddNumberToObject(sync, "change", 1);
    cJSON_AddItemToObject(sync, "save", cJSON_CreateObject());
    cJSON_AddItemToObject(capabilities, "textDocumentSync", sync);
    cJSON_AddBoolToObject(capabilities, "documentHighlightProvider", true);
    cJSON *result = cJSON_CreateObject();
    cJSON_AddItemToObject(result, "capabilities", capabilities);
    reply(result, nullptr);
  } else if (method == "initialized" || method == "exit") {
    // Nothing to tell a server that's already running.
  } else if (method == "shutdown" && id) {
    reply(cJSON_CreateNull(), nullptr);
  } else {
    if (method == "textDocument/didOpen" && this->SessionId().empty()) {
      bool tried;
      {
        std::lock_guard<std::mutex> lock(this->mtx);
        tried = this->open_failed;
      }
      if (!tried) {
        auto opened = this->remote->LspOpenRelay(this->path);
        std::lock_guard<std::mutex> lock(this->mtx);
        if (!opened) {
          this->open_failed = true;
          Doctor::LogWarning("RemoteLspBridge: the server has no language server for %s", this->path.c_str());
        } else {
          this->session_id = opened->session_id;
          this->server_uri = opened->uri;
          this->server_root = _BridgeWithSlash(opened->root_uri);
          // The workspace folder, as the client names it: its URI for the
          // file, minus the file's place within the workspace.
          std::string within = this->server_uri.starts_with(this->server_root)
            ? this->server_uri.substr(this->server_root.size()) : "";
          if (!within.empty() && this->local_uri.ends_with(within)) {
            this->local_root = this->local_uri.substr(0, this->local_uri.size() - within.size());
          }
          RefCnt<Inbox> mailbox = this->inbox;
          this->remote->SetLspMessageHandler(this->session_id, [mailbox](const std::string &message) {
            std::lock_guard<std::mutex> inbox_lock(mailbox->mtx);
            mailbox->messages.push_back(message);
          });
        }
      }
    }

    if (this->SessionId().empty()) {
      // Nowhere to send it: fail a request instead of leaving it pending.
      if (id) reply(nullptr, [&] {
        cJSON *error = cJSON_CreateObject();
        cJSON_AddNumberToObject(error, "code", -32002);
        cJSON_AddStringToObject(error, "message", "No language server for this file on the server");
        return error;
      }());
    } else {
      this->remote->LspSend(this->SessionId(), this->TranslateUris(std::string(body), true));
    }
  }
  cJSON_Delete(json);
}

void RemoteLspBridge::DrainOutgoing()
{
  MsgQue::Packet packet;
  while (client->json_rpc.shared->msg_in.Peek(packet)) {
    this->Handle(_BridgeBody(packet));
  }
}

void RemoteLspBridge::PollDiagnostics()
{
  std::string id = this->SessionId();
  if (id.empty()) return;
  auto diagnostics = this->remote->LspDiagnostics(id);
  if (!diagnostics) return;

  cJSON *list = cJSON_CreateArray();
  for (const LspDiagnostic &d : *diagnostics) {
    cJSON *item = cJSON_CreateObject();
    cJSON *range = cJSON_CreateObject();
    auto position = [](UZ line, UZ column) {
      cJSON *p = cJSON_CreateObject();
      cJSON_AddNumberToObject(p, "line", (double)line);
      cJSON_AddNumberToObject(p, "character", (double)column);
      return p;
    };
    cJSON_AddItemToObject(range, "start", position(d.line_start, d.col_start));
    cJSON_AddItemToObject(range, "end", position(d.line_end, d.col_end));
    cJSON_AddItemToObject(item, "range", range);
    cJSON_AddNumberToObject(item, "severity", d.severity);
    cJSON_AddStringToObject(item, "message", d.msg.c_str());
    cJSON_AddItemToArray(list, item);
  }
  std::string shown = _BridgePrint(list);
  if (shown == this->last_diagnostics) {
    cJSON_Delete(list);
    return;
  }
  this->last_diagnostics = shown;

  cJSON *params = cJSON_CreateObject();
  cJSON_AddStringToObject(params, "uri", this->local_uri.c_str());
  cJSON_AddItemToObject(params, "diagnostics", list);
  cJSON *note = cJSON_CreateObject();
  cJSON_AddStringToObject(note, "jsonrpc", "2.0");
  cJSON_AddStringToObject(note, "method", "textDocument/publishDiagnostics");
  cJSON_AddItemToObject(note, "params", params);
  this->Inject(_BridgePrint(note));
  cJSON_Delete(note);
}

void RemoteLspBridge::Run()
{
  using Clock = std::chrono::steady_clock;
  auto last_poll = Clock::now();
  auto last_diagnostics_poll = Clock::now();

  while (!this->stop) {
    this->DrainOutgoing();

    std::deque<std::string> pushed;
    {
      std::lock_guard<std::mutex> lock(this->inbox->mtx);
      pushed.swap(this->inbox->messages);
    }
    for (const std::string &message : pushed) this->Inject(this->TranslateUris(message, false));

    auto now = Clock::now();
    std::string id = this->SessionId();
    // A direct (in-process) client has no socket to push to it.
    if (!id.empty() && this->remote->IsDirect() && now - last_poll >= std::chrono::milliseconds(20)) {
      last_poll = now;
      for (const std::string &message : this->remote->LspPoll(id)) {
        this->Inject(this->TranslateUris(message, false));
      }
    }
    if (now - last_diagnostics_poll >= std::chrono::milliseconds(300)) {
      last_diagnostics_poll = now;
      this->PollDiagnostics();
    }

    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
}
