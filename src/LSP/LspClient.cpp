#include "LspClient.hpp"
#include "LSP/MsgQue.hpp"
#include "SDL3/SDL_error.h"
#include "SDL3/SDL_iostream.h"
#include "SDL3/SDL_process.h"
#include "Doctor/Doctor.hpp"
#include "SDL3/SDL_properties.h"
#include "SDL3/SDL_thread.h"
#include "cJSON.h"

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
};

static auto JsonRpcObjDel(JsonRpcObj &obj) -> void
{
  cJSON_Delete(obj.json);
}

static auto JsonRpcParse(MsgQuePacket &packet) -> JsonRpcObj
{
  cJSON *json = cJSON_ParseWithLength((const char*)packet.data, packet.size);

  if (json == nullptr || !cJSON_IsObject(json))
    Doctor::Fatal("LSP: Language server sent invalid JSON response (E0001)");
  cJSON *rpc_ver = cJSON_GetObjectItem(json, "jsonrpc");
  if (rpc_ver == nullptr || !cJSON_IsString(rpc_ver))
    Doctor::Fatal("LSP: Language server sent invalid JSON response (E0002)");
  if (strcmp(cJSON_GetStringValue(rpc_ver), "2.0") != 0)
    Doctor::Fatal("LSP: Language server sent invalid JSON response (E0003)");
  cJSON *msg_id = cJSON_GetObjectItem(json, "id");
  if (msg_id == nullptr || !cJSON_IsNumber(msg_id))
    Doctor::Fatal("LSP: Language server sent invalid JSON response (E0004)");
  cJSON *result = cJSON_GetObjectItem(json, "result");
  if (result == nullptr || !cJSON_IsObject(result))
    Doctor::Fatal("LSP: Language server sent invalid JSON response (E0005)");

  return JsonRpcObj{(UZ)cJSON_GetNumberValue(msg_id), LspMsgt::UNKNOWN, json, result};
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

  MsgQuePacket packet;
  while(MsgQueWait(lsp->msg_in, packet)) {
    Doctor::LogInfo("%.*s\n", packet.size, packet.data);
    if (SDL_WriteIO(in_stream, packet.data, packet.size)<packet.size) {
      Doctor::LogError("IO Error: %s", SDL_GetError());
    }
    
    U8 hdr_buf[256];
    UZ hdr_size = IoReadUntil(out_stream, "\r\n\r\n", hdr_buf, sizeof hdr_buf);

    HttpHdr hdr = JsonRpcHdrParse({hdr_buf, hdr_size});
    U8 *buf = IoReadN(out_stream, hdr.content_length);
    MsgQueSend(lsp->msg_out, {buf, hdr.content_length});
    free(buf);

    MsgQuePacketDel(packet);
  }
  
  Doctor::LogInfo("LSP client: ending");

  // is this really enough?
  SDL_KillProcess(proc, false);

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
  }
};

auto LspClientSend(LspClient *lsp, LspMsgt msgt, cJSON *json)
{
  lsp->id_last++;
  CStr cstr = cJSON_PrintUnformatted(json);
  LspClientSendFmt(lsp, 
    R"({"jsonrpc":"2.0","id":%zu,"method":"%s","params":%s})",
    lsp->id_last, LspMsgtToCStr(msgt), cstr);
  cJSON_free(cstr);
  lsp->ids.Append({msgt, lsp->id_last});
}

auto LspClientRecv(LspClient *lsp, JsonRpcObj &rpc) -> bool
{
  MsgQuePacket packet;
  if (!MsgQuePeek(lsp->msg_out, packet)) {
    return false;
  }
  
  Doctor::LogInfo("Recieved message from clangd: %.*s\n", (int)packet.size, packet.data);

  rpc = JsonRpcParse(packet);
  MsgQuePacketDel(packet);
  for (UZ i = 0; i < lsp->ids.Count(); i++)
    if (lsp->ids.Get(i)->id == rpc.id) {
      rpc.msgt = lsp->ids.Get(i)->typ;
      return true;
    }

  Doctor::Fatal("LSP: Couldn't find the message");
  return false;
}

auto LspClientNew() -> LspClient*
{
  auto *lsp=new LspClient;
  *lsp = {};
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
    cJSON_AddObjectToObject(init_obj, "capabilities");
  LspClientSend(lsp, LspMsgt::INIT_REQ, init_obj);
  cJSON_Delete(init_obj);

  lsp->state = LspState::INIT_SENT;

  return lsp;
}

auto LspClientDrain(LspClient *lsp, Closure<void(LspClientResp&)> callback) -> void
{
  JsonRpcObj rpc_obj;
  while (LspClientRecv(lsp, rpc_obj)) {
    if (rpc_obj.msgt == LspMsgt::INIT_REQ) {
      cJSON *init_ack = cJSON_CreateObject();
      LspClientSend(lsp, LspMsgt::INIT_ACK, init_ack);
      cJSON_Delete(init_ack);
    }
    JsonRpcObjDel(rpc_obj);
  } 
}

auto LspClientDel(LspClient *lsp) -> void
{
  MsgQueDel(lsp->msg_in);
  MsgQueDel(lsp->msg_out);
  SDL_DetachThread(lsp->thread);
  delete lsp;
}
