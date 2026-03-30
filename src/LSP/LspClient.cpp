#include "LSP/LspClient.hpp"
#include "Doctor/Doctor.hpp"
#include "LSP/JsonReader.hpp"
#include "LSP/JsonRpc.hpp"
#include "LSP/JsonWriter.hpp"
#include "cJSON.h"
#include <cstdio>
#include <string>
#include "Basics/FS.hpp"
#include "Basics/EventBus.hpp"
#include "Redactor/Events.hpp"
#ifndef _WIN32
#include <unistd.h>
#endif

static inline
Doctor::LogContext _LSPAt()
{
  return Doctor::At("LSP");
}

static const char *_COMPLETION_KINDS[] = {
  "Text", "Method", "Function", "Constructor", "Field", "Variable", "Class",
  "Interface", "Module", "Property", "Unit", "Value", "Enum", "Keyword",
  "Snippet", "Color", "File", "Reference", "Folder", "EnumMember",
  "Constant", "Struct", "Event", "Operator", "TypeParameter", NULL
};

static inline
std::string NormalizePath(std::string_view path)
{
  std::string path_str = FS::ResolveVirtualPath(path);

  for (auto &c : path_str) {
    if (c == '\\') {
      c = '/';
    }
  }
#ifdef _WIN32
  /* ugh, this stupid shit */
  return "file:///"+path_str;
#else
  return "file://"+path_str;
#endif
}

static inline
void HandleMethod(LspClient &client, JsonRpcMsg &rpc_msg)
{
  JsonReader::Errors errors;

  if (rpc_msg.method == "initialize") {
    JsonWriter writer;
    client.json_rpc.SendNow(JsonRpcMsg::Kind::NOTIFICATION, "initialized", writer);
    client.json_rpc.Unlock();
  } else if (rpc_msg.method == "textDocument/publishDiagnostics") {
    JsonReader reader(rpc_msg.params, errors);
    client.diagnostics.clear();
    std::string file_path;
    reader.GetObject([&](JsonReader obj) {
      std::string uri;
      obj.Key("uri").GetString(uri);
      if (uri.rfind("file://", 0) == 0) {
        file_path = uri.substr(7);
      }
      _LSPAt().Info("Received diagnostics for %s", uri.c_str());
      obj.Key("diagnostics").GetArray([&](JsonReader diagnostics_obj) {
        diagnostics_obj.GetObject([&](JsonReader diag) {
          std::string msg;
          UZ line_start, line_end;
          diag.Key("message").GetString(msg);
          diag.Key("range").Key("start").Key("line").GetUZ(line_start);
          diag.Key("range").Key("end").Key("line").GetUZ(line_end);

          if (line_start > line_end) {
            _LSPAt().Error("LSP: Invalid diagnostic range (%zu > %zu)", line_start, line_end);
            return;
          }

          LspDiagnostic diagnostic = {};
          diagnostic.msg = msg;
          diagnostic.line_start = line_start;
          diagnostic.line_end = line_end;
          client.diagnostics.push_back(diagnostic);
        });       

        return false;
      });
    });

    if (reader.DumpErrors()) {
      return;
    }

    if (!file_path.empty()) {
      Diagnostics::Diagnostic evt_diag;
      evt_diag.line = client.diagnostics[0].line_start;
      evt_diag.col = 0;
      evt_diag.end_col = 0;
      evt_diag.severity = "error";
      evt_diag.message = client.diagnostics[0].msg;
      EventBus::Instance().Publish(Diagnostics{
        .path = file_path,
        .diagnostics = {evt_diag}
      });
    }
  } else if (rpc_msg.method == "textDocument/completion") {
    _LSPAt().Info("Got completion");
    cJSON *item = nullptr;
    if (cJSON_IsArray(rpc_msg.params)) {
      item = rpc_msg.params->child;
    } else if (cJSON_IsObject(rpc_msg.params)) {
      item = cJSON_GetObjectItem(rpc_msg.params, "items")->child;
    } else {
      _LSPAt().Error("LSP: Invalid completion item");
      return;
    }

    client.completions.clear();
    while (item != nullptr) {
      if (client.completions.size() >= 20) {
        break;
      }
      cJSON *label = cJSON_GetObjectItem(item, "label");
      if (label != nullptr && cJSON_IsString(label)) {
        char *label_str = cJSON_GetStringValue(label);
        if (strlen(label_str) < 100) {
          LspCompletion completion = {};
          /* find if it's a duplicate */
          bool is_duplicate = false;
          std::string label_str = cJSON_GetStringValue(label);
          for (UZ i = 0; i < client.completions.size(); i++) {
            if (client.completions[i].label == label_str) {
              is_duplicate = true;
              break;
            }
          }
          if (!is_duplicate) {
            completion.label = label_str;
            client.completions.push_back(completion);
          }
        }
      } else {
        _LSPAt().Error("LSP: Invalid completion item");
      }

      item = item->next;
    } 
  }
}

auto LspClient::SendReqComplete(const LspClientMsgReqComplete &msg) -> void
{
  JsonWriter writer;
  writer.BeginObject();
    writer.Key("context").BeginObject();
      writer.Key("triggerKind").Number((double)LspTriggerKind::INVOKE);
    writer.EndObject();
    writer.Key("textDocument").BeginObject();
      writer.Key("uri").String(NormalizePath(msg.text_document_uri));
      writer.Key("languageId").String(this->language_id);
      writer.Key("version").Number(this->file_version);
    writer.EndObject();
    writer.Key("position").BeginObject();
      writer.Key("line").Number(msg.cursor_line);
      writer.Key("character").Number(msg.cursor_column);
    writer.EndObject();
  writer.EndObject();

  this->json_rpc.Send(JsonRpcMsg::Kind::REQUEST, "textDocument/completion", writer);
}

auto LspClient::SendOpenFile(const LspClientMsgFile &msg) -> void
{
  JsonWriter writer;
  writer.BeginObject();
    writer.Key("textDocument").BeginObject();
      writer.Key("uri").String(NormalizePath(msg.path));
      writer.Key("languageId").String(this->language_id);
      writer.Key("version").Number(++this->file_version);
      writer.Key("text").String(msg.file);
    writer.EndObject();
  writer.EndObject();

  this->json_rpc.Send(JsonRpcMsg::Kind::NOTIFICATION, "textDocument/didOpen", writer);
}

auto LspClient::SendEditFile(const LspClientMsgEdit &msg) -> void
{
  JsonWriter writer;
  writer.BeginObject();
    writer.Key("textDocument").BeginObject();
      writer.Key("uri").String(NormalizePath(msg.path));
      writer.Key("languageId").String(this->language_id);
      writer.Key("version").Number(++this->file_version);
    writer.EndObject();
    writer.Key("contentChanges").BeginArray();
    writer.BeginObject();
      writer.Key("range").BeginObject();
        writer.Key("start").BeginObject();
          writer.Key("line").Number(msg.from_line);
          writer.Key("character").Number(msg.from_column);
        writer.EndObject();
        writer.Key("end").BeginObject();
          writer.Key("line").Number(msg.to_line);
          writer.Key("character").Number(msg.to_column);
        writer.EndObject();
      writer.EndObject();
      writer.Key("text").String(msg.edit);
    writer.EndObject();
  writer.EndArray();

  this->json_rpc.Send(JsonRpcMsg::Kind::NOTIFICATION, "textDocument/didChange", writer);
}

auto LspClient::SendChangeFile(const LspClientMsgFile &msg) -> void
{
  JsonWriter writer;
  writer.BeginObject();
    writer.Key("textDocument").BeginObject();
      writer.Key("uri").String(NormalizePath(msg.path));
      writer.Key("languageId").String(this->language_id);
      writer.Key("version").Number(++this->file_version);
    writer.EndObject();
    writer.Key("contentChanges").BeginArray();
    writer.BeginObject();
      writer.Key("text").String(msg.file);
    writer.EndObject();
  writer.EndArray();

  this->json_rpc.Send(JsonRpcMsg::Kind::NOTIFICATION, "textDocument/didChange", writer);
}

auto LspClient::SendCloseFile(const LspClientMsgFile &msg) -> void
{
  this->file_version = 0;

  JsonWriter writer;
  writer.BeginObject();
    writer.Key("textDocument").BeginObject();
      writer.Key("uri").String(NormalizePath(msg.path));
      writer.Key("languageId").String(this->language_id);
      writer.Key("version").Number(++this->file_version);
    writer.EndObject();
  writer.EndObject();

  this->json_rpc.Send(JsonRpcMsg::Kind::NOTIFICATION, "textDocument/didClose", writer);
}

LspClient::LspClient(const std::vector<std::string> &args) : json_rpc(args)
{
  _LSPAt().Info("LSP: Initializing LSP client");

  /* initiate handshake */
  int pid = getpid();
  
  JsonWriter writer;

  writer.BeginObject();
    writer.Key("processId").Number(pid);
    writer.Key("rootUri").Null();
    writer.Key("capabilities").BeginObject();
      writer.Key("general").BeginObject();
        writer.Key("positionEncodings").BeginArray();
          writer.String("utf-8");
        writer.EndArray();
      writer.EndObject();
      writer.Key("textDocument").BeginObject();
        writer.Key("synchronization").BeginObject();
        writer.EndObject();
        writer.Key("completion").BeginObject();
          writer.Key("completionItemKind").BeginArray();
            for (UZ i = 0; _COMPLETION_KINDS[i] != NULL; i++) {
              writer.Number(i + 1);
            }
          writer.EndArray();
          writer.Key("dynamicRegistration").Bool(false);
        writer.EndObject();
      writer.EndObject();
    writer.EndObject();
  writer.EndObject();
  
  this->json_rpc.Send(JsonRpcMsg::Kind::REQUEST, "initialize", writer);
  this->json_rpc.Lock();
  this->state = LspState::INIT_SENT;
}

auto LspClient::Update() -> void
{
  JsonRpcMsg rpc_msg;
  while (this->json_rpc.Recv(rpc_msg)) {
    _LSPAt().Info("LSP: Received RPC message: %s", rpc_msg.method.c_str());
    
#if 0
      char *msg = cJSON_PrintUnformatted(rpc_msg.json);
      _LSPAt().Info("LSP: Received message: %s", msg);
      cJSON_free(msg);
#endif

    if (rpc_msg.error != nullptr) {
      cJSON *msg = cJSON_GetObjectItem(rpc_msg.error, "message");
      _LSPAt().Error("LSP: Received error: %s", cJSON_GetStringValue(msg));
    } else {
      HandleMethod(*this, rpc_msg);
    }
  }
}

LspClient::~LspClient()
{
}
