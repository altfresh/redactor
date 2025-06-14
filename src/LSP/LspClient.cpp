#include "LSP/LspClient.hpp"
#include "Basics/StrBuf.hpp"
#include "Doctor/Doctor.hpp"
#include "cJSON.h"
#include <cstdio>
#ifndef _WIN32
#include <unistd.h>
#endif
static const char *_LSP_CALL[] = {
  "clangd",
  NULL
};

static const char *_COMPLETION_KINDS[] = {
  "Text", "Method", "Function", "Constructor", "Field", "Variable", "Class",
  "Interface", "Module", "Property", "Unit", "Value", "Enum", "Keyword",
  "Snippet", "Color", "File", "Reference", "Folder", "EnumMember",
  "Constant", "Struct", "Event", "Operator", "TypeParameter", NULL
};

void NormalizePath(char path_buf[256], Str path)
{
  char path_buf_1[256] = {0};
  for (UZ i = 0; i < 256 && path.data[i]; i++) {
    if (path.data[i] == '\\') {
      path_buf_1[i] = '/';
    } else {
      path_buf_1[i] = path.data[i];
    }
  }
  
  /* TODO: Error handling (or when RAII is going to be added) */
  snprintf(path_buf, 256, "file://%s", path_buf_1);
}

auto LspClient::SendReqComplete(LspClientMsgReqComplete &msg) -> void
{
  cJSON *completion_params = cJSON_CreateObject();
  cJSON *text_document = cJSON_AddObjectToObject(completion_params, "textDocument");
  cJSON *position = cJSON_AddObjectToObject(completion_params, "position");
  char path_buf[256];
  NormalizePath(path_buf, msg.text_document_uri);
  cJSON_AddStringToObject(text_document, "uri", path_buf);
  cJSON_AddNumberToObject(position, "line", msg.cursor_line);
  cJSON_AddNumberToObject(position, "character", msg.cursor_column);

  this->json_rpc->Send(JsonRpcMsg::Kind::REQUEST, "textDocument/completion"_s, completion_params);
}

auto LspClient::SendOpenFile(LspClientMsgFile &msg) -> void
{
  cJSON *json = cJSON_CreateObject();
  cJSON *text_document = cJSON_AddObjectToObject(json, "textDocument");

  /* TODO: Dynamic buffer */

  char path_buf[256];
  NormalizePath(path_buf, msg.path);
  CStr file = msg.file.CopyToCStr();
  cJSON_AddStringToObject(text_document, "uri", path_buf);
  cJSON_AddStringToObject(text_document, "languageId", "cpp");
  cJSON_AddNumberToObject(text_document, "version", ++this->file_version);
  cJSON_AddStringToObject(text_document, "text", file);
  Doctor::LogInfo("LSP: Sending open file request for %s", path_buf);
  free(file);

  this->json_rpc->Send(JsonRpcMsg::Kind::NOTIFICATION, "textDocument/didOpen"_s, json);
}

auto LspClient::SendChangeFile(LspClientMsgFile &msg) -> void
{
  cJSON *json = cJSON_CreateObject();
  cJSON *text_document = cJSON_AddObjectToObject(json, "textDocument");

  /* TODO: Dynamic buffer */
  char path_buf[256];
  NormalizePath(path_buf, msg.path);
  CStr file = msg.file.CopyToCStr();
  cJSON_AddStringToObject(text_document, "uri", path_buf);
  cJSON_AddNumberToObject(text_document, "version", ++this->file_version);
  cJSON *content_changes = cJSON_AddArrayToObject(json, "contentChanges");
  cJSON *change = cJSON_CreateObject();
  cJSON_AddItemToArray(content_changes, change);
  cJSON_AddStringToObject(change, "text", file);
  Doctor::LogInfo("LSP: Sending change file request for %s", path_buf);
  free(file);

  this->json_rpc->Send(JsonRpcMsg::Kind::NOTIFICATION, "textDocument/didChange"_s, json);
}

auto LspClient::SendCloseFile(LspClientMsgFile &msg) -> void
{
  this->file_version = 0;

  cJSON *json = cJSON_CreateObject();
  cJSON *text_document = cJSON_AddObjectToObject(json, "textDocument");

  /* TODO: Dynamic buffer */
  char path_buf[256];
  NormalizePath(path_buf, msg.path);
  CStr file = msg.file.CopyToCStr();
  cJSON_AddStringToObject(text_document, "uri", path_buf);
  Doctor::LogInfo("LSP: Sending close file request for %s", path_buf);
  free(file);

  this->json_rpc->Send(JsonRpcMsg::Kind::NOTIFICATION, "textDocument/didClose"_s, json);
}

auto LspClient::New() -> LspClient*
{
  auto *lsp=new LspClient;
  *lsp = {};
  lsp->diagnostics_strbuf = StrBuf::Create(1<<18);
  lsp->diagnostics = Vec<LspDiagnostic>::Create();
  lsp->completions_strbuf = StrBuf::Create(1<<18);
  lsp->completions = Vec<LspCompletion>::Create();
  lsp->state = LspState::INIT_WAIT;
  lsp->file_version = 0;

  Vec<Str> args = Vec<Str>::Create();
  for (const char **arg = _LSP_CALL; *arg != NULL; arg++) {
    args.Append(Str::FromCStr(*arg));
  }
  lsp->json_rpc = JsonRpc::New(args);
  args.Destroy();

  /* initiate handshake */
  int pid = getpid();
  cJSON *init_obj = cJSON_CreateObject();
  cJSON_AddNumberToObject(init_obj, "processId", pid);
  cJSON_AddNullToObject(init_obj, "rootUri");
  cJSON *capabilities_obj = cJSON_AddObjectToObject(init_obj, "capabilities");
  cJSON *text_document_obj = cJSON_AddObjectToObject(capabilities_obj, "textDocument");
  cJSON *synchronization_obj = cJSON_AddObjectToObject(text_document_obj, "synchronization");
  cJSON *completion_obj = cJSON_AddObjectToObject(text_document_obj, "completion");
  cJSON *completion_item_kind_obj = cJSON_AddArrayToObject(completion_obj, "completionItemKind");
  cJSON *value_set_obj = cJSON_AddObjectToObject(completion_item_kind_obj, "valueSet");
  for (UZ i = 0; _COMPLETION_KINDS[i] != NULL; i++) {
    cJSON_AddItemToArray(value_set_obj, cJSON_CreateNumber(i+1));
  }
  cJSON_AddBoolToObject(synchronization_obj, "dynamicRegistration", false);

  lsp->json_rpc->Send(JsonRpcMsg::Kind::REQUEST, "initialize"_s, init_obj);

  lsp->state = LspState::INIT_SENT;

  return lsp;
}

auto LspClient::Update() -> void
{
  JsonRpcMsg rpc_msg;
  while (this->json_rpc->Recv(rpc_msg)) {
    Doctor::LogInfo("LSP: Recieved RPC message: %.*s", rpc_msg.method.size, rpc_msg.method.data);
    if (rpc_msg.method.Equals("initialize"_s)) {
      cJSON *result = cJSON_CreateObject();
      this->json_rpc->Send(JsonRpcMsg::Kind::NOTIFICATION, "initialized"_s, result);
    } else if (rpc_msg.method.Equals("textDocument/publishDiagnostics"_s)) {
      this->diagnostics_strbuf.Reset();
      this->diagnostics.Reset();
      cJSON *diagnostics = cJSON_GetObjectItem(rpc_msg.params, "diagnostics");
      if (diagnostics == nullptr || !cJSON_IsArray(diagnostics)) {
        Doctor::Fatal("LSP: Invalid diagnostics message (1)");
      }
      if (diagnostics != nullptr && cJSON_IsArray(diagnostics)) {
        for (cJSON *diag = diagnostics->child; diag != nullptr; diag = diag->next) {
          if (cJSON_IsObject(diag)) {
            cJSON *range = cJSON_GetObjectItem(diag, "range");
            cJSON *start = cJSON_GetObjectItem(range, "start");
            cJSON *end = cJSON_GetObjectItem(range, "end");
            cJSON *msg = cJSON_GetObjectItem(diag, "message");
            cJSON *start_line = cJSON_GetObjectItem(start, "line");
            cJSON *end_line = cJSON_GetObjectItem(end, "line");
            if (start_line == nullptr || end_line == nullptr || msg == nullptr ||
                !cJSON_IsNumber(start_line) || !cJSON_IsNumber(end_line) || !cJSON_IsString(msg)) {
              Doctor::Fatal("LSP: Invalid diagnostics message (2)");
            }

            LspDiagnostic diagnostic = {};
            diagnostic.msg = this->diagnostics_strbuf.AddCstr(cJSON_GetStringValue(msg));
            diagnostic.line_start = (UZ)cJSON_GetNumberValue(start_line);
            diagnostic.line_end = (UZ)cJSON_GetNumberValue(end_line);
            this->diagnostics.Append(diagnostic);
            printf("LSP: Recieved diagnostic: %s (%zu-%zu)\n",
              diagnostic.msg.ToCStr(), diagnostic.line_start + 1, diagnostic.line_end + 1);
          }
        }
      }
    } else if (rpc_msg.method.Equals("textDocument/completion"_s)) {
      cJSON *item = nullptr;
      if (cJSON_IsArray(rpc_msg.params)) {
        item = rpc_msg.params->child;
      } else if (cJSON_IsObject(rpc_msg.params)) {
        item = cJSON_GetObjectItem(rpc_msg.params, "items")->child;
      }

      cJSON *start = item;
      while (item && item->next) {
        item = item->next;
      }

      this->completions.Reset();
      this->completions_strbuf.Reset();
      while (item != nullptr) {
        if (this->completions.Count() >= 20) {
          break;
        }
        cJSON *label = cJSON_GetObjectItem(item, "label");
        if (label != nullptr && cJSON_IsString(label)) {
          char *label_str = cJSON_GetStringValue(label);
          if (strlen(label_str) < 100) {
            LspCompletion completion = {};
            /* find if it's a duplicate */
            bool is_duplicate = false;
            Str label_str = Str::FromCStr(cJSON_GetStringValue(label));
            for (UZ i = 0; i < this->completions.Count(); i++) {
              if (this->completions.Get(i).label.Equals(label_str)) {
                is_duplicate = true;
                break;
              }
            }
            if (!is_duplicate) {
              completion.label = this->completions_strbuf.AddCstr(cJSON_GetStringValue(label));
              this->completions.Append(completion);
            }
          }
        } else {
          Doctor::Fatal("LSP: Invalid completion item");
        }
        if (item == start)
          break;
        item = item->prev;
      } 
    }

    this->json_rpc->MsgDel(rpc_msg);
  }
}

auto LspClient::Del() -> void
{
  this->diagnostics.Destroy();
  this->diagnostics_strbuf.Destroy();
  this->completions.Destroy();
  this->completions_strbuf.Destroy();
  this->json_rpc->Del();
  delete this;
}
