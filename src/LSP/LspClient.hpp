#pragma once

#include "LSP/ErrCtx.hpp"
#include "Rpc/JsonRpc.hpp"
#include <functional>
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

// LSP counts a position's character in UTF-16 code units (the encoding
// every server takes); the editor counts code points. These convert a
// column within `line` (UTF-8); a column past the line's end keeps its
// excess, and one inside a surrogate pair rounds down.
auto LspUtf16Column(std::string_view line, I64 column) -> I64;
auto LspCodepointColumn(std::string_view line, I64 utf16_column) -> I64;

enum class LspState
{
  INIT_WAIT,
  INIT_SENT,
  INIT_DONE,
  // The server process ended, or never started: nothing more is answered,
  // and every request fails (on_result(nullptr)). LspService restarts it.
  EXITED
};

struct LspClientMsgFile
{
  std::string_view path;
  std::string_view file = {};
};

// A didChange: from..to (as before the change) replaced by `edit`.
struct LspClientMsgEdit
{
  std::string_view path;
  std::string_view edit;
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
  std::string uri = {};
  // As the server sent it (its positions in UTF-16): code action requests
  // hand it back.
  std::string json = {};
  std::string source = {};
  std::string code = {};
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

// A command for the server to run (workspace/executeCommand).
struct LspCommand
{
  std::string title;
  std::string command;
  std::string arguments; // a JSON array, as the server sent it; empty: none
};

// Choosing one applies its edit, then runs its command; a server may send
// either or both.
struct LspCodeAction
{
  std::string title;
  std::string kind;
  bool is_preferred = false;
  std::optional<LspWorkspaceEdit> edit;
  std::optional<LspCommand> command;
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
  std::string trigger_char = {};
  bool is_retrigger = false;
};

struct LspClientMsgReqDocumentHighlight
{
  std::string_view text_document_uri;
  I64 cursor_line;
  I64 cursor_column;
};

// One range of a documentHighlight answer: a use of the symbol asked about.
struct LspHighlight
{
  enum class Kind { TEXT = 1, READ = 2, WRITE = 3 };
  I64 start_line = 0;
  I64 start_col = 0;
  I64 end_line = 0;
  I64 end_col = 0;
  Kind kind = Kind::TEXT;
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

// Semantic tokens legend returned by server
struct LspSemanticTokensLegend
{
  std::vector<std::string> token_types;
  std::vector<std::string> token_modifiers;
};

// One semantic token decoded from textDocument/semanticTokens
struct LspSemanticToken
{
  I64 line = 0;
  I64 start_col = 0;
  I64 end_col = 0;
  std::string token_type;
  std::vector<std::string> token_modifiers;
};

// Parse a textDocument/semanticTokens result
auto LspParseSemanticTokens(cJSON *result, const LspSemanticTokensLegend &legend,
                            std::function<std::string_view(I64 line)> get_line) -> std::vector<LspSemanticToken>;

// Inlay hint from textDocument/inlayHint
struct LspInlayHint
{
  enum class Kind { NONE = 0, TYPE = 1, PARAMETER = 2 };
  I64 line = 0;
  I64 column = 0;
  std::string label;
  Kind kind = Kind::NONE;
  bool padding_left = false;
  bool padding_right = false;
};

struct LspClientMsgReqInlayHint
{
  std::string_view text_document_uri;
  I64 start_line = 0;
  I64 start_column = 0;
  I64 end_line = 0;
  I64 end_column = 0;
};

// Parse a textDocument/inlayHint result
auto LspParseInlayHints(cJSON *result) -> std::vector<LspInlayHint>;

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

// Work the server reports doing ($/progress), such as indexing.
struct LspProgress
{
  std::string token;
  std::string title = {};   // "indexing", "Loading workspace"...
  std::string message = {}; // the latest report's detail; may be empty
  int percentage = -1; // 0-100; -1: not reported
};

// "indexing 45%", or "indexing: 12/80" when there's no percentage.
auto LspProgressText(const LspProgress &progress) -> std::string;

// How long an LSP request waits for its answer, in ms (0: forever); the
// client's JsonRpc::timeout_for. See LspClient.cpp for the reasoning.
auto LspRequestTimeoutMs(std::string_view method) -> U64;

// A request waiting for its response, by JSON-RPC id. The answer goes to
// on_result, and only if it still applies: the document it was about has
// the version it was asked at. Otherwise (and on an error response, or no
// answer within LspRequestTimeoutMs) on_result gets nullptr.
struct LspPendingRequest
{
  std::string method;
  std::string uri;          // the document asked about; empty: none (workspace/symbol)
  UZ version = 0;           // that document's version when asked
  bool check_version = true; // false: the answer is used even after an edit
  const void *owner = nullptr;
  std::function<void(cJSON *result)> on_result;
};

// A request's answer, parsed. An error response, or one for a document that
// has changed since, comes as the empty value (no items, std::nullopt).
template <typename T>
using LspOnResult = std::function<void(T result)>;

// Requests take an owner: whatever on_result writes into. A newer request
// of the same method for the same owner supersedes an older one: the older
// is cancelled ($/cancelRequest) and its on_result never runs. An owner
// going away cancels its requests (CancelRequests). No owner (nullptr): the
// request is never superseded; cancel it by id.
//
// Every line and column in and out of LspClient is the editor's: columns
// count code points. LspClient converts them to and from the server's
// UTF-16 with the text of the line they're on (`texts`, or the file on disk
// for a document that isn't open).
struct LspClient
{
  ErrCtx errors;
  JsonRpc json_rpc;
  std::vector<LspDiagnostic> diagnostics;
  std::unordered_map<std::string, RefCnt<std::vector<LspDiagnostic>>> diagnostics_by_uri;
  std::unordered_map<UZ, LspPendingRequest> requests; // by JSON-RPC id
  // Each open document's version (by URI): bumped by every didOpen/didChange,
  // gone on didClose.
  std::unordered_map<std::string, UZ> versions;
  // Each open document's text (by URI), as the server has it, by line:
  // what positions are converted with.
  std::unordered_map<std::string, std::vector<std::string>> texts;
  // Work in progress, oldest first; and how many have ended, so a caller
  // can tell when work it waited on has finished.
  std::vector<LspProgress> progress;
  UZ progress_ended = 0;

  // Applies an edit the server asks for (workspace/applyEdit), which is how
  // commands make theirs, and says whether it did. Unset: refused.
  std::function<bool(const LspWorkspaceEdit &edit)> apply_edit;

  // What the server's initialize answer asks for: didSave notifications,
  // and with the saved text.
  bool wants_save = false;
  bool wants_save_text = false;
  // Whether it answers documentHighlight (documentHighlightProvider).
  bool can_highlight = false;
  // Whether it answers semantic tokens (semanticTokensProvider) and the legend.
  bool can_semantic_tokens = false;
  LspSemanticTokensLegend semantic_tokens_legend;
  // Whether it answers inlay hints (inlayHintProvider).
  bool can_inlay_hints = false;

  std::string name;        // the server's, for showing (LspLaunch::label)
  std::string root;        // the project folder it was started for; empty: none
  std::string language_id;
  LspState state = LspState::INIT_WAIT;
  // Why it's EXITED, for showing: "clangd exited (code 1)".
  std::string status;

  LspClient(LspClient &&other) = default;
  LspClient &operator=(LspClient &&other) = default;

  // `root`: the project folder, sent as the workspace and the server's
  // working directory; empty for none.
  LspClient(RefCnt<std::vector<std::string>> args, const std::string &root = "");
  ~LspClient();

  // Handles what the server sent. Notices when it has exited: the client
  // turns EXITED and fails its pending requests, then and from then on.
  // Returns whether anything that can change the UI happened this tick.
  auto Update() -> bool;

  auto SendOpenFile(const LspClientMsgFile &msg) -> void;
  auto SendEditFile(const LspClientMsgEdit &msg) -> void;
  auto SendChangeFile(const LspClientMsgFile &msg) -> void;
  auto SendCloseFile(const LspClientMsgFile &msg) -> void;
  // didSave, if the server wants it; `file` is the saved text.
  auto SendSaveFile(const LspClientMsgFile &msg) -> void;

  // Each returns the request's id (for CancelRequest).
  auto SendReqComplete(const LspClientMsgReqComplete &msg, const void *owner,
                       LspOnResult<std::vector<LspCompletion>> on_result) -> UZ;
  auto SendReqDefinition(const LspClientMsgReqDefinition &msg, const void *owner,
                         LspOnResult<std::optional<LspDefinitionResult>> on_result) -> UZ;
  auto SendReqDeclaration(const LspClientMsgReqDefinition &msg, const void *owner,
                          LspOnResult<std::optional<LspDefinitionResult>> on_result) -> UZ;
  auto SendReqImplementation(const LspClientMsgReqDefinition &msg, const void *owner,
                             LspOnResult<std::optional<LspDefinitionResult>> on_result) -> UZ;
  auto SendReqTypeDefinition(const LspClientMsgReqDefinition &msg, const void *owner,
                             LspOnResult<std::optional<LspDefinitionResult>> on_result) -> UZ;
  auto SendReqReferences(const LspClientMsgReqReferences &msg, const void *owner,
                         LspOnResult<std::vector<LspLocation>> on_result) -> UZ;
  auto SendReqCodeAction(const LspClientMsgReqCodeAction &msg, const void *owner,
                         LspOnResult<std::vector<LspCodeAction>> on_result) -> UZ;
  auto SendReqRename(const LspClientMsgReqRename &msg, const void *owner,
                     LspOnResult<std::optional<LspWorkspaceEdit>> on_result) -> UZ;
  auto SendReqFormatting(const LspClientMsgReqFormatting &msg, const void *owner,
                         LspOnResult<std::vector<LspTextEdit>> on_result) -> UZ;
  auto SendReqHover(const LspClientMsgReqHover &msg, const void *owner,
                    LspOnResult<std::optional<LspHoverInfo>> on_result) -> UZ;
  auto SendReqSignatureHelp(const LspClientMsgReqSignatureHelp &msg, const void *owner,
                            LspOnResult<std::optional<LspSignatureHelp>> on_result) -> UZ;
  auto SendReqDocumentHighlight(const LspClientMsgReqDocumentHighlight &msg, const void *owner,
                                LspOnResult<std::vector<LspHighlight>> on_result) -> UZ;
  auto SendReqDocumentSymbol(const LspClientMsgReqDocumentSymbol &msg, const void *owner,
                             LspOnResult<std::vector<LspSymbol>> on_result) -> UZ;
  auto SendReqWorkspaceSymbol(const LspClientMsgReqWorkspaceSymbol &msg, const void *owner,
                              LspOnResult<std::vector<LspSymbol>> on_result) -> UZ;
  auto SendReqSemanticTokensFull(std::string_view path, const void *owner,
                                 LspOnResult<std::vector<LspSemanticToken>> on_result) -> UZ;
  auto SendReqInlayHint(const LspClientMsgReqInlayHint &msg, const void *owner,
                        LspOnResult<std::vector<LspInlayHint>> on_result) -> UZ;
  // Runs a code action's command. Its answer isn't used: what it changes
  // comes as workspace/applyEdit.
  auto SendReqExecuteCommand(const LspCommand &command) -> UZ;

  // Drops a pending request: its on_result won't run, and the server is
  // told to stop working on it. Unknown or answered ids are ignored.
  auto CancelRequest(UZ id) -> void;
  // Cancels every pending request for `owner`.
  auto CancelRequests(const void *owner) -> void;
  // The id of `owner`'s pending `method` request; 0 if none.
  auto Pending(const void *owner, std::string_view method) const -> UZ;
  // The document's current version; 0 if it isn't open.
  auto Version(std::string_view path) const -> UZ;

  // Sends a request about `path` (empty: none) and registers on_result for
  // its answer; see LspPendingRequest. The typed SendReq* go through this.
  // The answer's positions come converted (see above); those without a
  // document of their own are taken to be in `path`.
  auto Request(std::string method, std::string_view path, const void *owner,
               JsonWriter &params, std::function<void(cJSON *result)> on_result,
               bool check_version = true) -> UZ;
};
