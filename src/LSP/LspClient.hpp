#ifndef REDACTOR_LSP_CLIENT_HPP
#define REDACTOR_LSP_CLIENT_HPP

#include "LSP/ErrCtx.hpp"
#include "LSP/JsonRpc.hpp"
#include <SDL3/SDL_process.h>

enum class LspState
{
  INIT_WAIT,
  INIT_SENT,
  INIT_DONE
};

enum class LspEditType
{
  REMOVE,
  INSERT,
};

struct LspClientMsgFile
{
  Str path;
  Str file;
};

struct LspClientMsgEdit
{
  Str path;
  Str edit;
  LspEditType edit_type;
  I64 from_line;
  I64 from_column;
  I64 to_line;
  I64 to_column;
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

enum class LspTriggerKind
{
  INVOKE = 1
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
  std::string msg;
  UZ line_start;
  UZ line_end;
};

struct LspCompletion
{
  std::string label;
};

struct LspClient
{
  ErrCtx errors;
  JsonRpc json_rpc;
  std::vector<LspDiagnostic> diagnostics;
  std::vector<LspCompletion> completions;
  std::string language_id;
  UZ file_version = 0;
  LspState state = LspState::INIT_WAIT;

  LspClient(LspClient &&other) = default;
  LspClient &operator=(LspClient &&other) = default;

  LspClient(const std::vector<std::string> &args);
  ~LspClient();

  auto Update() -> void;

  auto SendOpenFile(LspClientMsgFile &msg) -> void;
  auto SendEditFile(LspClientMsgEdit &msg) -> void;
  auto SendChangeFile(LspClientMsgFile &msg) -> void;
  auto SendCloseFile(LspClientMsgFile &msg) -> void;
  auto SendReqComplete(LspClientMsgReqComplete &msg) -> void;
};

#endif
