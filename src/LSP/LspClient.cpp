#include "LspClient.hpp"
#include "Basics/StrBuf.hpp"
#include "LSP/MsgQue.hpp"
#include "SDL3/SDL_error.h"
#include "SDL3/SDL_iostream.h"
#include "SDL3/SDL_process.h"
#include "Doctor/Doctor.hpp"
#include "SDL3/SDL_properties.h"
#include "SDL3/SDL_thread.h"
#include "cJSON.h"
#include <cstdio>
#ifndef _WIN32
#include <unistd.h>
#endif
static const char *_LSP_CALL[] = {
  "clangd",
  NULL
};


auto LspClientSendFile()
{

}

auto LspClientSendComplete()
{

}


auto LspClientSendOpenFile(LspClient &client, LspClientMsgFile &msg) -> void
{
  cJSON *json = cJSON_CreateObject();
  cJSON *text_document = cJSON_AddObjectToObject(json, "textDocument");

  /* TODO: Dynamic buffer */
  char path_buf[256];
  CStr path = msg.path.CopyToCStr();
  for (UZ i = 0; path[i]; i++) {
    if (path[i] == '\\') {
      path[i] = '/';
    }
  }
  snprintf(path_buf, 256, "file://%s", path);
  CStr file = msg.file.CopyToCStr();
  cJSON_AddStringToObject(text_document, "uri", path_buf);
  cJSON_AddStringToObject(text_document, "languageId", "cpp");
  cJSON_AddNumberToObject(text_document, "version", ++client.file_version);
  cJSON_AddStringToObject(text_document, "text", file);
  Doctor::LogInfo("LSP: Sending open file request for %s", path);
  free(path);
  free(file);

  client.json_rpc->Send(JsonRpcMsg::Kind::NOTIFICATION, "textDocument/didOpen"_s, json);


}

auto LspClientSendChangeFile(LspClient &client, LspClientMsgFile &msg) -> void
{
  cJSON *json = cJSON_CreateObject();
  cJSON *text_document = cJSON_AddObjectToObject(json, "textDocument");

  /* TODO: Dynamic buffer */
  char path_buf[256];
  CStr path = msg.path.CopyToCStr();
  for (UZ i = 0; path[i]; i++) {
    if (path[i] == '\\') {
      path[i] = '/';
    }
  }
  snprintf(path_buf, 256, "file://%s", path);
  CStr file = msg.file.CopyToCStr();
  cJSON_AddStringToObject(text_document, "uri", path_buf);
  cJSON_AddNumberToObject(text_document, "version", ++client.file_version);
  cJSON *content_changes = cJSON_AddArrayToObject(json, "contentChanges");
  cJSON *change = cJSON_CreateObject();
  cJSON_AddItemToArray(content_changes, change);
  cJSON_AddStringToObject(change, "text", file);
  Doctor::LogInfo("LSP: Sending change file request for %s", path);
  free(path);
  free(file);

  client.json_rpc->Send(JsonRpcMsg::Kind::NOTIFICATION, "textDocument/didChange"_s, json);
}

auto LspClientSendCloseFile(LspClient &client, LspClientMsgFile &msg) -> void
{
  client.file_version = 0;

  cJSON *json = cJSON_CreateObject();
  cJSON *text_document = cJSON_AddObjectToObject(json, "textDocument");

  /* TODO: Dynamic buffer */
  char path_buf[256];
  CStr path = msg.path.CopyToCStr();
  for (UZ i = 0; path[i]; i++) {
    if (path[i] == '\\') {
      path[i] = '/';
    }
  }
  snprintf(path_buf, 256, "file://%s", path);
  CStr file = msg.file.CopyToCStr();
  cJSON_AddStringToObject(text_document, "uri", path_buf);
  Doctor::LogInfo("LSP: Sending close file request for %s", path);
  free(path);
  free(file);

  client.json_rpc->Send(JsonRpcMsg::Kind::NOTIFICATION, "textDocument/didClose"_s, json);

  cJSON_Delete(json);
}

auto LspClientSendReqComplete(LspClient &client, LspClientMsgReqComplete &msg) -> void
{

}

auto LspClientNew() -> LspClient*
{
  auto *lsp=new LspClient;
  *lsp = {};
  lsp->strbuf = StrBuf::Create(1<<16);
  lsp->diagnostics = Vec<LspDiagnostic>::Create();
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
  cJSON_AddBoolToObject(synchronization_obj, "dynamicRegistration", false);

  lsp->json_rpc->Send(JsonRpcMsg::Kind::REQUEST, "initialize"_s, init_obj);

  lsp->state = LspState::INIT_SENT;

  return lsp;
}

auto LspClientDrain(LspClient *lsp, Closure<void(LspClientResp&)> callback) -> void
{
  JsonRpcMsg rpc_msg;
  while (lsp->json_rpc->Recv(rpc_msg)) {
    Doctor::LogInfo("LSP: Recieved RPC message: %.*s", rpc_msg.method.size, rpc_msg.method.data);
    if (rpc_msg.method.Equals("initialize"_s)) {
      cJSON *result = cJSON_CreateObject();
      lsp->json_rpc->Send(JsonRpcMsg::Kind::NOTIFICATION, "initialized"_s, result);
    } else if (rpc_msg.method.Equals("textDocument/publishDiagnostics"_s)) {
      lsp->strbuf.Reset();
      lsp->diagnostics.Reset();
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
            diagnostic.msg = lsp->strbuf.AddCstr(cJSON_GetStringValue(msg));
            diagnostic.line_start = (UZ)cJSON_GetNumberValue(start_line);
            diagnostic.line_end = (UZ)cJSON_GetNumberValue(end_line);
            lsp->diagnostics.Append(diagnostic);
            printf("LSP: Recieved diagnostic: %s (%zu-%zu)\n",
              diagnostic.msg.ToCStr(), diagnostic.line_start + 1, diagnostic.line_end + 1);
          }
        }
      }
    }

    lsp->json_rpc->MsgDel(rpc_msg);
  }
}

auto LspClientDel(LspClient *lsp) -> void
{
  lsp->diagnostics.Destroy();
  lsp->strbuf.Destroy();
  lsp->json_rpc->Del();
  delete lsp;
}
