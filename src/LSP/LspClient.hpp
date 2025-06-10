#ifndef REDACTOR_LSP_CLIENT_HPP
#define REDACTOR_LSP_CLIENT_HPP

#include "Basics/StrBuf.hpp"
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
  DIAGNOSTICS,
  COMPLETION,
};

struct LspMsgId
{
  LspMsgt typ;
  UZ id;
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
  union
  {
    LspClientRespComplete complete;
  };
};

struct LspDiagnostic
{
  Str msg;
  UZ line_start;
  UZ line_end;
};

struct LspClient
{
  SDL_Thread *thread;
  MsgQue *msg_in;
  MsgQue *msg_out;
  Vec<LspMsgId> ids;
  Vec<LspDiagnostic> diagnostics;
  StrBuf strbuf;
  UZ id_last;
  UZ file_version;
  LspState state;
};

auto LspClientSendOpenFile(LspClient &client, LspClientMsgFile &msg) -> void;
auto LspClientSendChangeFile(LspClient &client, LspClientMsgFile &msg) -> void;
auto LspClientSendCloseFile(LspClient &client, LspClientMsgFile &msg) -> void;
auto LspClientSendReqComplete(LspClient &client, LspClientMsgReqComplete &msg) -> void;

auto LspClientNew() -> LspClient*;
auto LspClientDrain(LspClient *lsp, Closure<void(LspClientResp &resp)> callback) -> void;
auto LspClientDel(LspClient *lsp) -> void;

#endif
