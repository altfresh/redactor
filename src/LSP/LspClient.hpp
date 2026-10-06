#pragma once

#include "LSP/ErrCtx.hpp"
#include "LSP/JsonRpc.hpp"
#include <optional>
#include <unordered_map>
#include <SDL3/SDL_process.h>

// file:// URI <-> filesystem path, matching how LspClient tags every
// request/notification and how servers tag diagnostics back. Exported so
// callers outside LspClient (RedactorServer's diagnostics filtering) build
// the exact same URI form rather than reimplementing the platform quirks
// (Windows' file:///, percent-decoding) a second time.
auto NormalizePath(std::string_view path) -> std::string;
auto UriToPath(std::string_view uri) -> std::string;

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
  std::string insert_text;   // insertText from LSP; empty → use label
  bool has_text_edit = false;
  I64 edit_start_line = 0;
  I64 edit_start_col  = 0;
  I64 edit_end_line   = 0;
  I64 edit_end_col    = 0;
  std::string edit_new_text; // textEdit.newText from LSP
};

struct LspLocation
{
  std::string path;
  I64 line = 0;
  I64 column = 0;
  I64 end_line = 0;
  I64 end_column = 0;
};

struct LspTextEdit
{
  I64 start_line = 0;
  I64 start_col = 0;
  I64 end_line = 0;
  I64 end_col = 0;
  std::string new_text;
};

struct LspWorkspaceEdit
{
  std::vector<std::pair<std::string, std::vector<LspTextEdit>>> changes;
  bool available = false;
};

struct LspCodeAction
{
  std::string title;
  std::string kind;
  bool is_preferred = false;
  std::optional<LspWorkspaceEdit> edit;
};

struct LspClientMsgReqDefinition
{
  std::string_view text_document_uri;
  I64 cursor_line;
  I64 cursor_column;
};

struct LspClientMsgReqReferences
{
  std::string_view text_document_uri;
  I64 cursor_line;
  I64 cursor_column;
  bool include_declaration = true;
};

struct LspClientMsgReqCodeAction
{
  std::string_view text_document_uri;
  I64 start_line = 0;
  I64 start_column = 0;
  I64 end_line = 0;
  I64 end_column = 0;
};

struct LspClientMsgReqRename
{
  std::string_view text_document_uri;
  I64 cursor_line;
  I64 cursor_column;
  std::string_view new_name;
};

struct LspClientMsgReqFormatting
{
  std::string_view text_document_uri;
  int tab_size = 2;
  bool insert_spaces = true;
};

struct LspClientMsgReqHover
{
  std::string_view text_document_uri;
  I64 cursor_line;
  I64 cursor_column;
};

struct LspParameterInformation
{
  std::string label;
  size_t label_start = 0;
  size_t label_end = 0;
  bool is_range_offset = false;
  std::string documentation;
};

struct LspSignatureInformation
{
  std::string label;
  std::string documentation;
  std::vector<LspParameterInformation> parameters;
  int active_parameter = -1;
};

struct LspSignatureHelp
{
  std::vector<LspSignatureInformation> signatures;
  int active_signature = 0;
  int active_parameter = 0;
  bool available = false;
};

struct LspClientMsgReqSignatureHelp
{
  std::string_view text_document_uri;
  I64 cursor_line;
  I64 cursor_column;
  std::string trigger_char;
  bool is_retrigger = false;
};

struct LspClientMsgReqDocumentSymbol
{
  std::string_view text_document_uri;
};

struct LspClientMsgReqWorkspaceSymbol
{
  std::string_view query;
};

// One entry of a textDocument/documentSymbol or workspace/symbol response,
// flattened: a hierarchical DocumentSymbol tree becomes a pre-order list
// with depth and the parent's name as container.
struct LspSymbol
{
  std::string name;
  std::string detail;    // DocumentSymbol.detail (e.g. a signature); may be empty
  std::string container; // parent symbol's name, or SymbolInformation.containerName
  int kind = 0;          // LSP SymbolKind, 1-based
  std::string path;
  I64 line = 0;          // selectionRange start (DocumentSymbol) or location.range start
  I64 column = 0;
  int depth = 0;
};

// "Class", "Function", ... for an LSP SymbolKind; "" if out of range.
auto LspSymbolKindName(int kind) -> const char*;
// Parse a documentSymbol result: DocumentSymbol[] (hierarchical) or
// SymbolInformation[] (flat). path is used for DocumentSymbols, which carry
// no uri of their own.
auto LspParseDocumentSymbols(cJSON *result, std::string_view path) -> std::vector<LspSymbol>;
// Parse a workspace/symbol result: SymbolInformation[] or WorkspaceSymbol[].
auto LspParseWorkspaceSymbols(cJSON *result) -> std::vector<LspSymbol>;

struct LspDefinitionResult
{
  std::string path;
  I64 line = 0;
  I64 column = 0;
  bool available = false;
};

// A hover's `contents`, in any of its forms (MarkupContent, MarkedString, an
// array of them), as markdown: code and plain text become fenced code blocks.
auto LspHoverMarkdown(cJSON *contents) -> std::string;

struct LspHoverInfo
{
  std::string text; // markdown (LspHoverMarkdown)
  I64 line = 0;
  I64 column = 0;
  bool available = false;
};

struct LspClient
{
  ErrCtx errors;
  JsonRpc json_rpc;
  std::vector<LspDiagnostic> diagnostics;
  std::unordered_map<std::string, std::vector<LspDiagnostic>> diagnostics_by_uri;
  std::vector<LspCompletion> completions;
  bool completions_available = false;
  std::optional<LspDefinitionResult> definition;
  bool definition_available = false;
  std::optional<LspDefinitionResult> declaration;
  std::optional<LspDefinitionResult> implementation;
  std::optional<LspDefinitionResult> type_definition;
  std::optional<LspHoverInfo> hover;
  bool hover_available = false;
  std::vector<LspLocation> references;
  bool references_available = false;
  std::vector<LspCodeAction> code_actions;
  bool code_actions_available = false;
  std::optional<LspWorkspaceEdit> rename_result;
  bool rename_available = false;
  std::vector<LspTextEdit> formatting_edits;
  bool formatting_available = false;
  std::optional<LspSignatureHelp> signature_help;
  bool signature_help_available = false;
  std::vector<LspSymbol> document_symbols;
  bool document_symbols_available = false;
  std::string document_symbols_path; // the file document_symbols belong to
  std::vector<LspSymbol> workspace_symbols;
  bool workspace_symbols_available = false;

  std::string name;        // the server's, for showing (LspLaunch::label)
  std::string root;        // the project folder it was started for; empty: none
  std::string language_id;
  UZ file_version = 0;
  LspState state = LspState::INIT_WAIT;

  LspClient(LspClient &&other) = default;
  LspClient &operator=(LspClient &&other) = default;

  // `root`: the project folder, sent as the workspace and the server's
  // working directory; empty for none.
  LspClient(const std::vector<std::string> &args, const std::string &root = "");
  ~LspClient();

  auto Update() -> void;

  auto SendOpenFile(const LspClientMsgFile &msg) -> void;
  auto SendEditFile(const LspClientMsgEdit &msg) -> void;
  auto SendChangeFile(const LspClientMsgFile &msg) -> void;
  auto SendCloseFile(const LspClientMsgFile &msg) -> void;
  auto SendReqComplete(const LspClientMsgReqComplete &msg) -> void;
  auto SendReqDefinition(const LspClientMsgReqDefinition &msg) -> void;
  auto SendReqDeclaration(const LspClientMsgReqDefinition &msg) -> void;
  auto SendReqImplementation(const LspClientMsgReqDefinition &msg) -> void;
  auto SendReqTypeDefinition(const LspClientMsgReqDefinition &msg) -> void;
  auto SendReqReferences(const LspClientMsgReqReferences &msg) -> void;
  auto SendReqCodeAction(const LspClientMsgReqCodeAction &msg) -> void;
  auto SendReqRename(const LspClientMsgReqRename &msg) -> void;
  auto SendReqFormatting(const LspClientMsgReqFormatting &msg) -> void;
  auto SendReqHover(const LspClientMsgReqHover &msg) -> void;
  auto SendReqSignatureHelp(const LspClientMsgReqSignatureHelp &msg) -> void;
  auto SendReqDocumentSymbol(const LspClientMsgReqDocumentSymbol &msg) -> void;
  auto SendReqWorkspaceSymbol(const LspClientMsgReqWorkspaceSymbol &msg) -> void;
};
