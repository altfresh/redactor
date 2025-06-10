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

struct HttpHdr
{
  UZ content_length;
};

static const char *_LSP_CALL[] = {
  "clangd",
  NULL
};

static auto IoReadUntil(SDL_IOStream *stream, ConstCStr chk, U8 *buf, UZ buf_size) -> UZ
{
  UZ chk_i = 0;
  UZ buf_i = 0;

  if (buf_size == 0) {
    return 0;
  }

  if (chk[chk_i] && SDL_ReadU8(stream, &buf[buf_i])!=0) {
    if (chk[chk_i] == buf[buf_i])
      chk_i++;
    else
      chk_i=0;
    buf_i++;
  } else {
    return 0;
  }

  while (chk[chk_i] && buf_i<buf_size) {
    SDL_Delay(1);
    while (chk[chk_i] && buf_i<buf_size && SDL_ReadU8(stream, &buf[buf_i])!=0) {
      if (chk[chk_i] == buf[buf_i])
        chk_i++;
      else
        chk_i=0;
      buf_i++;
    }
  }

  if (chk[chk_i] || buf_i>=buf_size) {
    Doctor::Fatal("Exhausted stream buffer (probably for header)");
  }

  return buf_i;
}

static auto IoReadN(SDL_IOStream *stream, UZ n) -> U8*
{
  U8 *buf=(U8*)malloc(n);
  UZ buf_i=0;

  while (buf_i!=n) {
    SDL_Delay(1);
    /* TODO: inefficient to read byte-by-byte, but it's ok for now */
    while (buf_i!=n && SDL_ReadU8(stream, &buf[buf_i])) {
      buf_i++;
    }

    if (SDL_GetIOStatus(stream) == SDL_IO_STATUS_EOF) {
      Doctor::Fatal("IO: Unexpected EOF");
    }
  }

  return buf;
}

static auto JsonRpcHdrParse(Str hdr) -> HttpHdr
{
  // TODO: not a good idea to use sscanf, but it'll do the job for now.
  char *buf=hdr.CopyToCStr();
  HttpHdr header = {};

  if (sscanf(buf, "Content-Length: %zu", &header.content_length)!=1) {
    Doctor::Fatal("LSP: Recieved invalid header");
  }
  free(buf);

  return header;
}

struct JsonRpcObj
{
  UZ id;
  LspMsgt msgt;
  cJSON *json;
  cJSON *response;
  cJSON *params;
};

static auto JsonRpcObjDel(JsonRpcObj &obj) -> void
{
  cJSON_Delete(obj.json);
}

auto LspCStrToMsgt(CStr cstr) -> LspMsgt
{
  if (strcmp(cstr, "textDocument/publishDiagnostics") == 0) {
    return LspMsgt::DIAGNOSTICS;
  }
  return LspMsgt::UNKNOWN;
}

static auto JsonRpcParse(MsgQuePacket &packet) -> JsonRpcObj
{
  cJSON *json = cJSON_ParseWithLength((const char*)packet.data, packet.size);
  LspMsgt method_id = LspMsgt::UNKNOWN;

  if (json == nullptr || !cJSON_IsObject(json))
    Doctor::Fatal("LSP: Language server sent invalid JSON response (E0001)");
  cJSON *rpc_ver = cJSON_GetObjectItem(json, "jsonrpc");
  if (rpc_ver == nullptr || !cJSON_IsString(rpc_ver))
    Doctor::Fatal("LSP: Language server sent invalid JSON response (E0002)");
  if (strcmp(cJSON_GetStringValue(rpc_ver), "2.0") != 0)
    Doctor::Fatal("LSP: Language server sent invalid JSON response (E0003)");
  cJSON *msg_id = cJSON_GetObjectItem(json, "id");
  if (msg_id != nullptr && !cJSON_IsNumber(msg_id))
    Doctor::Fatal("LSP: Language server sent invalid JSON response (E0004)");
  cJSON *result = cJSON_GetObjectItem(json, "result");
  if (result != nullptr && !cJSON_IsObject(result))
    Doctor::Fatal("LSP: Language server sent invalid JSON response (E0005)");
  cJSON *method = cJSON_GetObjectItem(json, "method");
  if (method != nullptr && cJSON_IsString(method))
    method_id = LspCStrToMsgt(cJSON_GetStringValue(method));
  cJSON *params = cJSON_GetObjectItem(json, "params");

  UZ id = 0;
  if (msg_id) {
    id = (UZ)cJSON_GetNumberValue(msg_id);
  }

  return JsonRpcObj{id, method_id, json, result, params};
}

auto LspThreadHandler(void *data) -> int
{
  LspClient *lsp = (LspClient*)data;

  SDL_PropertiesID propid=SDL_CreateProperties();
  SDL_SetPointerProperty(propid, SDL_PROP_PROCESS_CREATE_ARGS_POINTER, _LSP_CALL);
  // SDL_SetNumberProperty(propid, SDL_PROP_PROCESS_CREATE_STDERR_NUMBER, SDL_PROCESS_STDIO_NULL);
  SDL_SetNumberProperty(propid, SDL_PROP_PROCESS_CREATE_STDOUT_NUMBER, SDL_PROCESS_STDIO_APP);
  SDL_SetNumberProperty(propid, SDL_PROP_PROCESS_CREATE_STDIN_NUMBER, SDL_PROCESS_STDIO_APP);

  SDL_Process *proc =SDL_CreateProcessWithProperties(propid);
  if (proc==nullptr)
    Doctor::Fatal("Can't create IO process: %s", SDL_GetError());

  SDL_IOStream *in_stream=SDL_GetProcessInput(proc);
  if (in_stream==nullptr)
    Doctor::Fatal("Can't open IO in-stream: %s", SDL_GetError());

  SDL_IOStream *out_stream=SDL_GetProcessOutput(proc);
  if (out_stream==nullptr)
    Doctor::Fatal("Can't open IO out-stream: %s", SDL_GetError());

  Doctor::LogInfo("LSP client: starting");

  while(MsgQueIsAlive(lsp->msg_in)) {
    MsgQuePacket packet;
    while (MsgQuePeek(lsp->msg_in, packet)) {
      Doctor::LogInfo("%.*s\n", packet.size, packet.data);
      if (SDL_WriteIO(in_stream, packet.data, packet.size)<packet.size) {
        Doctor::LogError("IO Error: %s", SDL_GetError());
      }
    
      MsgQuePacketDel(packet);
    }

    U8 hdr_buf[256];
    UZ hdr_size = IoReadUntil(out_stream, "\r\n\r\n", hdr_buf, sizeof hdr_buf);
    if (hdr_size > 0) {
      HttpHdr hdr = JsonRpcHdrParse({hdr_buf, hdr_size});
      U8 *buf = IoReadN(out_stream, hdr.content_length);
      MsgQueSend(lsp->msg_out, {buf, hdr.content_length});
      free(buf);
    }
      
    SDL_Delay(1);
  }

  Doctor::LogInfo("LSP client: ending");

  MsgQueDel(lsp->msg_in);
  MsgQueDel(lsp->msg_out);

  // is this really enough?
  SDL_KillProcess(proc, true);

  return 0;
}

template<typename... Ts>
auto LspClientSendFmt(LspClient *lsp, const char *fmt, Ts... args)
{
  /* TODO: looks terrible :( */
  UZ siz=snprintf(NULL, 0, fmt, args...);
  UZ buf_siz=siz+1024;
  U8 *buf=(U8*)malloc(buf_siz);
  UZ hdr_siz=snprintf((char*)buf, buf_siz, "Content-Length: %zu\r\n\r\n", siz);
  snprintf((char*)buf+hdr_siz, buf_siz-hdr_siz, fmt, args...);
  MsgQueSend(lsp->msg_in, {buf, hdr_siz+siz});
  free(buf);
}

auto LspClientSendFile()
{

}

auto LspClientSendComplete()
{

}

auto LspMsgtToCStr(LspMsgt msgt) -> ConstCStr
{
  switch (msgt) {
  case LspMsgt::UNKNOWN: return "unknown";
  case LspMsgt::INIT_REQ: return "initialize";
  case LspMsgt::INIT_ACK: return "initialized";
  case LspMsgt::DID_OPEN: return "textDocument/didOpen";
  case LspMsgt::DID_CHANGE: return "textDocument/didChange";
  case LspMsgt::DID_CLOSE: return "textDocument/didClose";
  case LspMsgt::COMPLETION: return "textDocument/completion";
  case LspMsgt::DIAGNOSTICS: return "textDocument/publishDiagnostics";
  }
  Doctor::Fatal("LSP: Unknown message type %d", (int)msgt);
  return "unknown"; // unreachable, but silences compiler warning
}

auto LspClientSend(LspClient *lsp, LspMsgt msgt, cJSON *json, bool is_notification)
{
  CStr cstr = cJSON_PrintUnformatted(json);
  if (is_notification) {
    LspClientSendFmt(lsp,
      R"({"jsonrpc":"2.0","method":"%s","params":%s})",
      LspMsgtToCStr(msgt), cstr);
  } else {
    lsp->id_last++;
    LspClientSendFmt(lsp,
      R"({"jsonrpc":"2.0","id":%zu,"method":"%s","params":%s})",
      lsp->id_last, LspMsgtToCStr(msgt), cstr);
    lsp->ids.Append({msgt, lsp->id_last});
  }
  cJSON_free(cstr);
}

auto LspClientRecv(LspClient *lsp, JsonRpcObj &rpc) -> bool
{
  MsgQuePacket packet;
  if (!MsgQuePeek(lsp->msg_out, packet)) {
    return false;
  }

  Doctor::LogInfo("Recieved message from clangd: %.*s\n", 
    (int)packet.size, packet.data);

  rpc = JsonRpcParse(packet);
  MsgQuePacketDel(packet);
  if (rpc.id == 0)  {
    return true;
  }
  for (UZ i = 0; i < lsp->ids.Count(); i++)
    if (lsp->ids.Get(i)->id == rpc.id) {
      rpc.msgt = lsp->ids.Get(i)->typ;
      return true;
    }

  Doctor::Fatal("LSP: Couldn't find the message");
  return false;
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

  LspClientSend(&client, LspMsgt::DID_OPEN, json, true);

  cJSON_Delete(json);
  free(path);
  free(file);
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

  LspClientSend(&client, LspMsgt::DID_CHANGE, json, true);

  cJSON_Delete(json);
  free(path);
  free(file);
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

  LspClientSend(&client, LspMsgt::DID_CLOSE, json, true);

  cJSON_Delete(json);
  free(path);
  free(file);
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
  lsp->msg_in=MsgQueNew();
  lsp->msg_out=MsgQueNew();
  lsp->ids=Vec<LspMsgId>::Create();
  lsp->thread=SDL_CreateThreadRuntime(
    LspThreadHandler,
    "lsp",
    (void*)lsp,
    (SDL_FunctionPointer)NULL,
    (SDL_FunctionPointer)NULL);

  /* initiate handshake */
  int pid = getpid();
  cJSON *init_obj = cJSON_CreateObject();
  cJSON_AddNumberToObject(init_obj, "processId", pid);
  cJSON_AddNullToObject(init_obj, "rootUri");
  cJSON *capabilities_obj = cJSON_AddObjectToObject(init_obj, "capabilities");
  cJSON *text_document_obj = cJSON_AddObjectToObject(capabilities_obj, "textDocument");
  cJSON *synchronization_obj = cJSON_AddObjectToObject(text_document_obj, "synchronization");
  cJSON_AddBoolToObject(synchronization_obj, "dynamicRegistration", false);

  LspClientSend(lsp, LspMsgt::INIT_REQ, init_obj, false);
  cJSON_Delete(init_obj);

  lsp->state = LspState::INIT_SENT;

  return lsp;
}

auto LspClientDrain(LspClient *lsp, Closure<void(LspClientResp&)> callback) -> void
{
  JsonRpcObj rpc_obj;
  while (LspClientRecv(lsp, rpc_obj)) {
    if (rpc_obj.msgt == LspMsgt::INIT_REQ) {
      cJSON *result = cJSON_CreateObject();
      LspClientSend(lsp, LspMsgt::INIT_ACK, result, true);
      cJSON_Delete(result);
    } else if (rpc_obj.msgt == LspMsgt::DIAGNOSTICS) {
      lsp->strbuf.Reset();
      lsp->diagnostics.Reset();
      cJSON *diagnostics = cJSON_GetObjectItem(rpc_obj.params, "diagnostics");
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

    JsonRpcObjDel(rpc_obj);
  }
}

auto LspClientDel(LspClient *lsp) -> void
{
  MsgQuePreDel(lsp->msg_in);
  MsgQuePreDel(lsp->msg_out);
  int status;
  SDL_WaitThread(lsp->thread, &status);
  lsp->diagnostics.Destroy();
  lsp->strbuf.Destroy();
  delete lsp;
}
