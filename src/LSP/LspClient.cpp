#include "LspClient.hpp"
#include "LSP/MsgQue.hpp"
#include "SDL3/SDL_error.h"
#include "SDL3/SDL_iostream.h"
#include "SDL3/SDL_process.h"
#include "Doctor/Doctor.hpp"
#include "SDL3/SDL_properties.h"
#include "SDL3/SDL_thread.h"
#include <thread>

struct HttpHdr
{
  usz content_length;
};

static const char *_LSP_CALL[] = {
  "clangd",
  NULL
};

static auto IoReadUntil(SDL_IOStream *stream, const_cstr chk, u8 *buf, usz buf_size) -> usz
{
  usz chk_i = 0;
  usz buf_i = 0;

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

static auto IoReadN(SDL_IOStream *stream, usz n) -> u8*
{
  u8 *buf=(u8*)malloc(n);
  usz buf_i=0;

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

static auto JsonRpcHdrParse(str hdr) -> HttpHdr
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
    if (SDL_WriteIO(in_stream, packet.data, packet.size)<packet.size) {
      Doctor::LogError("IO Error: %s", SDL_GetError());
    }
    
    u8 hdr_buf[256];
    usz hdr_size = IoReadUntil(out_stream, "\r\n\r\n", hdr_buf, sizeof hdr_buf);

    HttpHdr hdr = JsonRpcHdrParse({hdr_buf, hdr_size});
    u8 *buf = IoReadN(out_stream, hdr.content_length);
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
  usz siz=snprintf(NULL, 0, fmt, args...);
  usz buf_siz=siz+1024;
  u8 *buf=(u8*)malloc(buf_siz);
  usz hdr_siz=snprintf((char*)buf, buf_siz, "Content-Length: %zu\r\n\r\n", siz);
  snprintf((char*)buf+hdr_siz, buf_siz-hdr_siz, fmt, args...);
  MsgQueSend(lsp->msg_in, {buf, hdr_siz+siz});
  free(buf);
}

auto LspClientNew() -> LspClient*
{
  auto *lsp=new LspClient;

  lsp->msg_in=MsgQueNew();
  lsp->msg_out=MsgQueNew();
  lsp->thread=SDL_CreateThreadRuntime(
    LspThreadHandler,
    "lsp",
    (void*)lsp,
    (SDL_FunctionPointer)NULL,
    (SDL_FunctionPointer)NULL);

  int pid = getpid();
  LspClientSendFmt(lsp, 
    R"({"jsonrpc":"2.0","id":1,"method":"initialize","params":{"processId":%d,"capabilities":{}}})",
    pid);

  return lsp;
}

auto LspClientDrain(LspClient *lsp) -> void
{
  MsgQuePacket packet;
  while (MsgQuePeek(lsp->msg_out, packet)) {
    Doctor::LogInfo("Recieved message from clangd: %.*s\n", (int)packet.size, packet.data);
    MsgQuePacketDel(packet);
  } 
}

auto LspClientDel(LspClient *lsp) -> void
{
  MsgQueDel(lsp->msg_in);
  MsgQueDel(lsp->msg_out);
  SDL_DetachThread(lsp->thread);
  delete lsp;
}
