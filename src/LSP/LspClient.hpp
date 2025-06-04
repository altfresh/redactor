#ifndef REDACTOR_LSP_CLIENT_HPP
#define REDACTOR_LSP_CLIENT_HPP

#include "LSP/MsgQue.hpp"
#include <SDL3/SDL_process.h>

enum class LspState
{
  INIT_WAIT,
  INIT_SENT,
  INIT_DONE
};

enum class LspMsgt
{
  UNKNOWN,
  INIT_REQ,
  INIT_ACK,
  DID_OPEN,
  DID_CHANGE,
  DID_CLOSE,
  COMPLETION,
};

struct LspMsgId
{
  LspMsgt typ;
  UZ id;
};

struct LspClient
{
  SDL_Thread *thread;
  MsgQue *msg_in;
  MsgQue *msg_out;
  Vec<LspMsgId> ids;
  UZ id_last;
  LspState state;
};

struct LspClientMsgFile
{
  Str path;
  Str file;
};

struct LspClientMsgReqComplete
{
  I64 cursor_line;
  I64 cursor_column;
};

enum class LspClientRespt
{
  COMPLETE,
};

struct LspClientRespComplete
{
  Vec<Str> completions;
};

struct LspClientResp
{
  LspClientRespt typ;
  union {
    LspClientRespComplete complete;
  };
};

// auto LspClientSendOpenFile(LspClientMsgFile &msg);
// auto LspClientSendChangeFile(LspClientMsgFile &msg);
// auto LspClientSendCloseFile(LspClientMsgFile &msg);
// auto LspClientSendReqComplete(LspClientMsgReqComplete &msg);

auto LspClientNew() -> LspClient*;
auto LspClientDrain(LspClient *lsp, Closure<void(LspClientResp &resp)> callback) -> void;
auto LspClientDel(LspClient *lsp) -> void;

#endif
