#ifndef REDACTOR_LSP_CLIENT_HPP
#define REDACTOR_LSP_CLIENT_HPP

#include "Basics/StrBuf.hpp"
#include "LSP/JsonRpc.hpp"
#include <SDL3/SDL_process.h>

enum class LspState
{
  INIT_WAIT,
  INIT_SENT,
  INIT_DONE
};

struct LspClientMsgFile
{
  Str path;
  Str file;
};

struct LspClientMsgReqComplete
{
  Str text_document_uri;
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

struct LspCompletion
{
  Str label;
};

struct LspClient
{
  JsonRpc *json_rpc;

  Vec<LspDiagnostic> diagnostics;
  Vec<LspCompletion> completions;
  StrBuf diagnostics_strbuf;
  StrBuf completions_strbuf;
  UZ file_version;
  LspState state;

  static auto New() -> LspClient*;
  auto Del() -> void;

  auto Update() -> void;

  auto SendOpenFile(LspClientMsgFile &msg) -> void;
  auto SendChangeFile(LspClientMsgFile &msg) -> void;
  auto SendCloseFile(LspClientMsgFile &msg) -> void;
  auto SendReqComplete(LspClientMsgReqComplete &msg) -> void;
};

#endif
