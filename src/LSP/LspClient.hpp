#pragma once

#include "LSP/ErrCtx.hpp"
#include "LSP/JsonRpc.hpp"
#include <optional>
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
  std::string_view path;
  std::string_view file;
};

struct LspClientMsgEdit
{
  std::string_view path;
  std::string_view edit;
  LspEditType edit_type;
  I64 from_line;
  I64 from_column;
  I64 to_line;
  I64 to_column;
};

struct LspClientMsgReqComplete
{
  std::string_view text_document_uri;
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

struct LspDiagnostic
{
  std::string msg;
  UZ line_start = 0;
  UZ line_end = 0;
  UZ col_start = 0;
  UZ col_end = 0;
  int severity = 1;
  std::string uri;
};

struct LspCompletion
{
  std::string label;
};

struct LspClientMsgReqDefinition
{
  std::string_view text_document_uri;
  I64 cursor_line;
  I64 cursor_column;
};

struct LspClientMsgReqHover
{
  std::string_view text_document_uri;
  I64 cursor_line;
  I64 cursor_column;
};

struct LspDefinitionResult
{
  std::string path;
  I64 line = 0;
  I64 column = 0;
  bool available = false;
};

struct LspHoverInfo
{
  std::string text;
  I64 line = 0;
  I64 column = 0;
  bool available = false;
};

struct LspClient
{
  ErrCtx errors;
  JsonRpc json_rpc;
  std::vector<LspDiagnostic> diagnostics;
  std::vector<LspCompletion> completions;
  std::optional<LspDefinitionResult> definition;
  std::optional<LspHoverInfo> hover;
  std::string language_id;
  UZ file_version = 0;
  LspState state = LspState::INIT_WAIT;

  LspClient(LspClient &&other) = default;
  LspClient &operator=(LspClient &&other) = default;

  LspClient(const std::vector<std::string> &args);
  ~LspClient();

  auto Update() -> void;

  auto SendOpenFile(const LspClientMsgFile &msg) -> void;
  auto SendEditFile(const LspClientMsgEdit &msg) -> void;
  auto SendChangeFile(const LspClientMsgFile &msg) -> void;
  auto SendCloseFile(const LspClientMsgFile &msg) -> void;
  auto SendReqComplete(const LspClientMsgReqComplete &msg) -> void;
  auto SendReqDefinition(const LspClientMsgReqDefinition &msg) -> void;
  auto SendReqHover(const LspClientMsgReqHover &msg) -> void;
};
