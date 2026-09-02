#include "LSP/LspClient.hpp"
#include "Doctor/Doctor.hpp"
#include "LSP/JsonReader.hpp"
#include "LSP/JsonRpc.hpp"
#include "LSP/JsonWriter.hpp"
#include "cJSON.h"
#include <cstdio>
#include <string>
#include "Basics/FS.hpp"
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
std::string _DecodePercent(const std::string &input)
{
  std::string result;
  result.reserve(input.size());
  for (size_t i = 0; i < input.size(); i++) {
    if (input[i] == '%' && i + 2 < input.size()) {
      char hi = input[i+1], lo = input[i+2];
      auto hex_val = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
      };
      int h = hex_val(hi), l = hex_val(lo);
      if (h >= 0 && l >= 0) {
        result += (char)(h * 16 + l);
        i += 2;
        continue;
      }
    }
    result += input[i];
  }
  return result;
}

static inline
std::string UriToPath(std::string_view uri)
{
  if (uri.rfind("file://", 0) == 0) {
    std::string path = _DecodePercent(std::string(uri.substr(7)));
#ifdef _WIN32
    if (path.size() >= 3 && path[0] == '/' && isalpha(path[1]) && path[2] == ':') {
      path = path.substr(1);
    }
#endif
    return path;
  }
  return std::string(uri);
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
    reader.GetObject([&](JsonReader obj) {
      std::string uri;
      obj.Key("uri").GetString(uri);
      _LSPAt().Info("Received diagnostics for %s", uri.c_str());
      obj.Key("diagnostics").GetArray([&](JsonReader diagnostics_obj) {
        diagnostics_obj.GetObject([&](JsonReader diag) {
          std::string msg;
          UZ line_start = 0, line_end = 0, col_start = 0, col_end = 0;
          double severity = 1;
          diag.Key("message").GetString(msg);
          diag.Key("range").Key("start").Key("line").GetUZ(line_start);
          diag.Key("range").Key("start").Key("character").GetUZ(col_start);
          diag.Key("range").Key("end").Key("line").GetUZ(line_end);
          diag.Key("range").Key("end").Key("character").GetUZ(col_end);
          diag.Key("severity").GetNumber(severity);

          if (line_start > line_end) {
            _LSPAt().Error("LSP: Invalid diagnostic range (%zu > %zu)", line_start, line_end);
            return;
          }

          LspDiagnostic diagnostic = {};
          diagnostic.msg = msg;
          diagnostic.line_start = line_start;
          diagnostic.line_end = line_end;
          diagnostic.col_start = col_start;
          diagnostic.col_end = col_end;
          diagnostic.severity = (int)severity;
          diagnostic.uri = uri;
          client.diagnostics.push_back(diagnostic);
        });       

        return false;
      });
    });

    if (reader.DumpErrors()) {
      return;
    }
  } else if (rpc_msg.method == "textDocument/completion") {
    _LSPAt().Info("Got completion");
    cJSON *item = nullptr;
    if (cJSON_IsArray(rpc_msg.params)) {
      item = rpc_msg.params->child;
    } else if (cJSON_IsObject(rpc_msg.params)) {
      cJSON *items_obj = cJSON_GetObjectItem(rpc_msg.params, "items");
      item = items_obj ? items_obj->child : nullptr;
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
        const char *label_cstr = cJSON_GetStringValue(label);
        if (label_cstr && strlen(label_cstr) < 100) {
          LspCompletion completion = {};
          /* find if it's a duplicate */
          bool is_duplicate = false;
          std::string label_str = label_cstr;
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
  } else if (rpc_msg.method == "textDocument/definition") {
    _LSPAt().Info("Got definition response");
    cJSON *target = nullptr;
    if (cJSON_IsArray(rpc_msg.params) && cJSON_GetArraySize(rpc_msg.params) > 0) {
      target = cJSON_GetArrayItem(rpc_msg.params, 0);
    } else if (cJSON_IsObject(rpc_msg.params)) {
      target = rpc_msg.params;
    }

    if (target != nullptr) {
      cJSON *uri_item = cJSON_GetObjectItem(target, "uri");
      if (!uri_item) uri_item = cJSON_GetObjectItem(target, "targetUri");

      cJSON *range_item = cJSON_GetObjectItem(target, "range");
      if (!range_item) range_item = cJSON_GetObjectItem(target, "targetRange");
      if (!range_item) range_item = cJSON_GetObjectItem(target, "targetSelectionRange");

      if (uri_item && cJSON_IsString(uri_item) && range_item && cJSON_IsObject(range_item)) {
        cJSON *start_item = cJSON_GetObjectItem(range_item, "start");
        if (start_item && cJSON_IsObject(start_item)) {
          cJSON *line_item = cJSON_GetObjectItem(start_item, "line");
          cJSON *col_item = cJSON_GetObjectItem(start_item, "character");
          if (line_item && col_item) {
            LspDefinitionResult def;
            def.path = UriToPath(cJSON_GetStringValue(uri_item));
            def.line = line_item->valueint;
            def.column = col_item->valueint;
            def.available = true;
            client.definition = def;
            _LSPAt().Info("LSP definition resolved: %s:%lld:%lld", def.path.c_str(), def.line, def.column);
          }
        }
      }
    }
  } else if (rpc_msg.method == "textDocument/hover") {
    _LSPAt().Info("Got hover response");
    if (cJSON_IsObject(rpc_msg.params)) {
      cJSON *contents = cJSON_GetObjectItem(rpc_msg.params, "contents");
      std::string hover_str;
      if (contents) {
        if (cJSON_IsString(contents)) {
          hover_str = cJSON_GetStringValue(contents);
        } else if (cJSON_IsObject(contents)) {
          cJSON *val = cJSON_GetObjectItem(contents, "value");
          if (val && cJSON_IsString(val)) {
            hover_str = cJSON_GetStringValue(val);
          }
        } else if (cJSON_IsArray(contents)) {
          for (cJSON *it = contents->child; it; it = it->next) {
            if (cJSON_IsString(it)) {
              if (!hover_str.empty()) hover_str += "\n";
              hover_str += cJSON_GetStringValue(it);
            } else if (cJSON_IsObject(it)) {
              cJSON *val = cJSON_GetObjectItem(it, "value");
              if (val && cJSON_IsString(val)) {
                if (!hover_str.empty()) hover_str += "\n";
                hover_str += cJSON_GetStringValue(val);
              }
            }
          }
        }
      }

      if (!hover_str.empty()) {
        LspHoverInfo h;
        h.text = hover_str;
        h.available = true;

        cJSON *range_item = cJSON_GetObjectItem(rpc_msg.params, "range");
        if (range_item && cJSON_IsObject(range_item)) {
          cJSON *start_item = cJSON_GetObjectItem(range_item, "start");
          if (start_item && cJSON_IsObject(start_item)) {
            cJSON *line_item = cJSON_GetObjectItem(start_item, "line");
            cJSON *col_item = cJSON_GetObjectItem(start_item, "character");
            if (line_item && col_item) {
              h.line = line_item->valueint;
              h.column = col_item->valueint;
            }
          }
        }

        client.hover = h;
        _LSPAt().Info("LSP hover resolved: %s", hover_str.c_str());
      } else {
        client.hover = std::nullopt;
      }
    } else {
      client.hover = std::nullopt;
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

auto LspClient::SendReqDefinition(const LspClientMsgReqDefinition &msg) -> void
{
  JsonWriter writer;
  writer.BeginObject();
    writer.Key("textDocument").BeginObject();
      writer.Key("uri").String(NormalizePath(msg.text_document_uri));
    writer.EndObject();
    writer.Key("position").BeginObject();
      writer.Key("line").Number(msg.cursor_line);
      writer.Key("character").Number(msg.cursor_column);
    writer.EndObject();
  writer.EndObject();

  this->json_rpc.Send(JsonRpcMsg::Kind::REQUEST, "textDocument/definition", writer);
}

auto LspClient::SendReqHover(const LspClientMsgReqHover &msg) -> void
{
  JsonWriter writer;
  writer.BeginObject();
    writer.Key("textDocument").BeginObject();
      writer.Key("uri").String(NormalizePath(msg.text_document_uri));
    writer.EndObject();
    writer.Key("position").BeginObject();
      writer.Key("line").Number(msg.cursor_line);
      writer.Key("character").Number(msg.cursor_column);
    writer.EndObject();
  writer.EndObject();

  this->json_rpc.Send(JsonRpcMsg::Kind::REQUEST, "textDocument/hover", writer);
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
        writer.Key("hover").BeginObject();
          writer.Key("contentFormat").BeginArray();
            writer.String("markdown");
            writer.String("plaintext");
          writer.EndArray();
        writer.EndObject();
        writer.Key("definition").BeginObject();
          writer.Key("dynamicRegistration").Bool(false);
          writer.Key("linkSupport").Bool(true);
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
