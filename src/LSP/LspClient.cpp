#include "LspClient.hpp"
#include "LSP/MsgQue.hpp"
#include "SDL3/SDL_error.h"
#include "SDL3/SDL_iostream.h"
#include "SDL3/SDL_process.h"
#include "Doctor/Doctor.hpp"
#include "SDL3/SDL_properties.h"
#include "SDL3/SDL_thread.h"
#include <thread>

static const char *_LSP_CALL[] = {
  "clangd",
  NULL
};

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
      Doctor::LogError("IO Error: %s\n", SDL_GetError());
    }
    u8 val;
    while (true) {
      SDL_Delay(1);
      while (SDL_ReadU8(out_stream, &val) != 0) {
        Doctor::LogInfo("%c", val);
      }
    }
    Doctor::LogInfo("recv: %.*s", (int)packet.size, (char*)packet.data);
    MsgQuePacketDel(packet);
  }
  
  Doctor::LogInfo("LSP client: ending");

  // is this really enough?
  SDL_KillProcess(proc, false);

  return 0;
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
  char msg[1024];
  usz msg_len = snprintf(msg, 1024, R"({"jsonrpc":"2.0","id":1,"method":"initialize","params":{"processId":%d,"capabilities":{}}})", pid);
  char pck[1024];
  usz pck_len = snprintf(pck, 1024, "Content-Length: %zu\r\n\r\n%s", msg_len, msg);

  MsgQueSend(lsp->msg_in, {pck, pck_len});

  return lsp;
}

auto LspClientDel(LspClient *lsp) -> void
{
  MsgQueDel(lsp->msg_in);
  MsgQueDel(lsp->msg_out);
  SDL_DetachThread(lsp->thread);
  delete lsp;
}
