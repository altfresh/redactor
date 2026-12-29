#include "LSP/LspClient.hpp"
#include "Doctor/Doctor.hpp"
#include "LSP/JsonReader.hpp"
#include "Rpc/JsonRpc.hpp"
#include "LSP/JsonWriter.hpp"
#include "cJSON.h"
#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include "Basics/FS.hpp"
#include "Basics/Utf8.hpp"
#ifndef _WIN32
#include <unistd.h>
#endif

static inline
Doctor::LogContext _LSPAt()
{
  return Doctor::At("LSP");
}

static const char *_COMPLETION_KINDS[] = {
  "Text", "Method", "Function", "Constructor", "Field", "Variable", "Class",
  "Interface", "Module", "Property", "Unit", "Value", "Enum", "Keyword",
  "Snippet", "Color", "File", "Reference", "Folder", "EnumMember",
  "Constant", "Struct", "Event", "Operator", "TypeParameter", NULL
};

// Percent-encodes everything outside RFC 3986's unreserved set, except '/'
// (kept as the path separator) and ':' (kept literal for a Windows drive
// letter, e.g. "C:") — matching what real LSP servers send back in
// publishDiagnostics URIs. Without this, a path containing a space (or
// any other character needing escaping) round-tripped as literal bytes,
// so NormalizePath's own output never matched a server's own URIs for
// that file — a real, previously-unnoticed bug: nothing compared a
// request URI against a *response* URI byte-for-byte until RedactorServer
// (LspClient's own request/response matching goes by id, not by URI
// equality — see JsonRpc.hpp's pending-id table).
static inline
std::string _EncodePercent(const std::string &input)
{
  static const char *hex = "0123456789ABCDEF";
  std::string result;
  result.reserve(input.size());
  for (unsigned char c : input) {
    bool is_safe =
      (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
      c == '-' || c == '.' || c == '_' || c == '~' || c == '/' || c == ':';
    if (is_safe) {
      result += (char)c;
    } else {
      result += '%';
      result += hex[(c >> 4) & 0xF];
      result += hex[c & 0xF];
    }
  }
  return result;
}

// Declared in LspClient.hpp (not static): RedactorServer reuses this to
// build the same file:// URI form LSP diagnostics come back tagged with,
// rather than re-deriving the Windows file:/// quirk a second time.
std::string NormalizePath(std::string_view path)
{
  std::string path_str = FS::ResolveVirtualPath(path);

  for (auto &c : path_str) {
    if (c == '\\') {
      c = '/';
    }
  }
  path_str = _EncodePercent(path_str);
#ifdef _WIN32
  /* ugh, this stupid shit */
  return "file:///"+path_str;
#else
  return "file://"+path_str;
#endif
}

static inline
std::string _DecodePercent(const std::string &input)
{
  std::string result;
  result.reserve(input.size());
  for (size_t i = 0; i < input.size(); i++) {
    if (input[i] == '%' && i + 2 < input.size()) {
      char hi = input[i+1], lo = input[i+2];
      auto hex_val = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
      };
      int h = hex_val(hi), l = hex_val(lo);
      if (h >= 0 && l >= 0) {
        result += (char)(h * 16 + l);
        i += 2;
        continue;
      }
    }
    result += input[i];
  }
  return result;
}

std::string UriToPath(std::string_view uri)
{
  if (uri.rfind("file://", 0) == 0) {
    std::string path = _DecodePercent(std::string(uri.substr(7)));
#ifdef _WIN32
    if (path.size() >= 3 && path[0] == '/' && isalpha(path[1]) && path[2] == ':') {
      path = path.substr(1);
    }
#endif
    return path;
  }
  return std::string(uri);
}

// The bytes of the code point starting at s[0], at least 1 (a stray
// continuation byte counts alone) and at most what's left.
static inline UZ _CodepointBytes(std::string_view s)
{
  UZ n = Utf8::GlyphLength(s.data());
  return std::clamp<UZ>(n, 1, s.size());
}

auto LspUtf16Column(std::string_view line, I64 column) -> I64
{
  I64 units = 0;
  while (column > 0 && !line.empty()) {
    UZ n = _CodepointBytes(line);
    units += n == 4 ? 2 : 1; // beyond U+FFFF: a surrogate pair
    line.remove_prefix(n);
    column--;
  }
  return units + column;
}

auto LspCodepointColumn(std::string_view line, I64 utf16_column) -> I64
{
  I64 column = 0;
  while (utf16_column > 0 && !line.empty()) {
    UZ n = _CodepointBytes(line);
    I64 units = n == 4 ? 2 : 1;
    if (units > utf16_column) return column;
    utf16_column -= units;
    line.remove_prefix(n);
    column++;
  }
  return column + utf16_column;
}

// The byte offset of UTF-16 offset `units` into `s` (signature labels).
static UZ _Utf16ToByte(std::string_view s, I64 units)
{
  UZ byte = 0;
  while (units > 0 && byte < s.size()) {
    UZ n = _CodepointBytes(s.substr(byte));
    units -= n == 4 ? 2 : 1;
    byte += n;
  }
  return byte;
}

static std::vector<std::string> _SplitLines(std::string_view text)
{
  std::vector<std::string> lines;
  size_t start = 0;
  for (size_t nl; (nl = text.find('\n', start)) != std::string_view::npos; start = nl + 1) {
    lines.emplace_back(text.substr(start, nl - start));
  }
  lines.emplace_back(text.substr(start));
  return lines;
}

// The lines positions in a document are counted on, by URI: an open
// document's from LspClient::texts, any other's from its file, read once.
struct _DocLines
{
  const LspClient &client;
  std::unordered_map<std::string, std::vector<std::string>> from_disk;

  auto Line(const std::string &uri, I64 line) -> std::string_view
  {
    const std::vector<std::string> *lines = nullptr;
    if (auto open = client.texts.find(uri); open != client.texts.end()) {
      lines = &open->second;
    } else {
      auto [read, inserted] = from_disk.try_emplace(uri);
      if (inserted) {
        std::ifstream in(UriToPath(uri), std::ios::binary);
        if (in) read->second = _SplitLines(std::string(std::istreambuf_iterator<char>(in), {}));
      }
      lines = &read->second;
    }
    if (line < 0 || line >= (I64)lines->size()) return {};
    return (*lines)[line];
  }
};

// An editor position's column for the server. `uri` is the document's
// NormalizePath output, which callers already have: normalizing again here
// would resolve the path on disk for every position written.
static I64 _ServerColumn(const LspClient &client, const std::string &uri, I64 line, I64 column)
{
  _DocLines lines{client, {}};
  return LspUtf16Column(lines.Line(uri, line), column);
}

// Turns every Position ({line, character}) in a server message into the
// editor's columns, in place. A position is in the document its nearest
// enclosing object names (uri, targetUri, textDocument.uri, a key of a
// WorkspaceEdit's changes), else in `uri`.
static void _PositionsFromServer(cJSON *json, const std::string &uri, _DocLines &lines)
{
  if (cJSON_IsArray(json)) {
    for (cJSON *it = json->child; it; it = it->next) _PositionsFromServer(it, uri, lines);
    return;
  }
  if (!cJSON_IsObject(json)) return;

  cJSON *line = cJSON_GetObjectItem(json, "line");
  cJSON *character = cJSON_GetObjectItem(json, "character");
  if (cJSON_IsNumber(line) && cJSON_IsNumber(character)) {
    if (character->valuedouble <= 0) return; // the same in any encoding: no text needed
    std::string_view text = lines.Line(uri, (I64)line->valuedouble);
    cJSON_SetNumberValue(character, (double)LspCodepointColumn(text, (I64)character->valuedouble));
    return;
  }

  std::string own = uri;
  if (const char *u = cJSON_GetStringValue(cJSON_GetObjectItem(json, "uri"))) {
    own = u;
  } else if (const char *target = cJSON_GetStringValue(cJSON_GetObjectItem(json, "targetUri"))) {
    own = target;
  } else if (const char *doc = cJSON_GetStringValue(cJSON_GetObjectItem(cJSON_GetObjectItem(json, "textDocument"), "uri"))) {
    own = doc;
  }
  for (cJSON *it = json->child; it; it = it->next) {
    std::string_view key = it->string ? it->string : "";
    if (key == "data") continue; // the server's own, handed back as it is
    if (key == "changes" && cJSON_IsObject(it)) {
      for (cJSON *file = it->child; file; file = file->next) {
        _PositionsFromServer(file, file->string ? file->string : own, lines);
      }
    } else if (key == "originSelectionRange") {
      // A LocationLink's: in the document asked about, not the target.
      _PositionsFromServer(it, uri, lines);
    } else {
      _PositionsFromServer(it, own, lines);
    }
  }
}

static inline LspTextEdit _ParseTextEdit(cJSON *edit_item)
{
  LspTextEdit edit = {};
  if (!edit_item || !cJSON_IsObject(edit_item)) return edit;
  cJSON *range = cJSON_GetObjectItem(edit_item, "range");
  if (range && cJSON_IsObject(range)) {
    cJSON *start = cJSON_GetObjectItem(range, "start");
    cJSON *end = cJSON_GetObjectItem(range, "end");
    if (start && cJSON_IsObject(start)) {
      cJSON *l = cJSON_GetObjectItem(start, "line");
      cJSON *c = cJSON_GetObjectItem(start, "character");
      if (l) edit.start_line = l->valueint;
      if (c) edit.start_col = c->valueint;
    }
    if (end && cJSON_IsObject(end)) {
      cJSON *l = cJSON_GetObjectItem(end, "line");
      cJSON *c = cJSON_GetObjectItem(end, "character");
      if (l) edit.end_line = l->valueint;
      if (c) edit.end_col = c->valueint;
    }
  }
  cJSON *new_text = cJSON_GetObjectItem(edit_item, "newText");
  if (new_text && cJSON_IsString(new_text)) {
    edit.new_text = cJSON_GetStringValue(new_text);
  }
  return edit;
}

static inline LspWorkspaceEdit _ParseWorkspaceEdit(cJSON *ws_obj)
{
  LspWorkspaceEdit ws_edit = {};
  if (!ws_obj || !cJSON_IsObject(ws_obj)) return ws_edit;

  // 1. Check "changes": { "uri": [ TextEdit, ... ] }
  cJSON *changes = cJSON_GetObjectItem(ws_obj, "changes");
  if (changes && cJSON_IsObject(changes)) {
    for (cJSON *it = changes->child; it; it = it->next) {
      if (it->string && cJSON_IsArray(it)) {
        std::string path = UriToPath(it->string);
        std::vector<LspTextEdit> edits;
        for (cJSON *edit_it = it->child; edit_it; edit_it = edit_it->next) {
          edits.push_back(_ParseTextEdit(edit_it));
        }
        ws_edit.changes.push_back({path, std::move(edits)});
      }
    }
  }

  // 2. Check "documentChanges": [ { "textDocument": { "uri": "..." }, "edits": [ TextEdit, ... ] } ]
  cJSON *doc_changes = cJSON_GetObjectItem(ws_obj, "documentChanges");
  if (doc_changes && cJSON_IsArray(doc_changes)) {
    for (cJSON *it = doc_changes->child; it; it = it->next) {
      if (cJSON_IsObject(it)) {
        cJSON *text_doc = cJSON_GetObjectItem(it, "textDocument");
        cJSON *edits_arr = cJSON_GetObjectItem(it, "edits");
        if (text_doc && edits_arr && cJSON_IsArray(edits_arr)) {
          cJSON *uri = cJSON_GetObjectItem(text_doc, "uri");
          if (uri && cJSON_IsString(uri)) {
            std::string path = UriToPath(cJSON_GetStringValue(uri));
            std::vector<LspTextEdit> edits;
            for (cJSON *edit_it = edits_arr->child; edit_it; edit_it = edit_it->next) {
              edits.push_back(_ParseTextEdit(edit_it));
            }
            ws_edit.changes.push_back({path, std::move(edits)});
          }
        }
      }
    }
  }

  ws_edit.available = !ws_edit.changes.empty();
  return ws_edit;
}

static const char *_SYMBOL_KINDS[] = {
  "File", "Module", "Namespace", "Package", "Class", "Method", "Property",
  "Field", "Constructor", "Enum", "Interface", "Function", "Variable",
  "Constant", "String", "Number", "Boolean", "Array", "Object", "Key", "Null",
  "EnumMember", "Struct", "Event", "Operator", "TypeParameter", NULL
};
static constexpr int _SYMBOL_KIND_COUNT = (int)(sizeof(_SYMBOL_KINDS) / sizeof(_SYMBOL_KINDS[0])) - 1;

auto LspSymbolKindName(int kind) -> const char*
{
  if (kind < 1 || kind > _SYMBOL_KIND_COUNT) return "";
  return _SYMBOL_KINDS[kind - 1];
}

// Reads range.start into line/column; leaves them untouched if absent.
static inline void _ParseRangeStart(cJSON *range, I64 &line, I64 &column)
{
  if (!range || !cJSON_IsObject(range)) return;
  cJSON *start = cJSON_GetObjectItem(range, "start");
  if (!start || !cJSON_IsObject(start)) return;
  cJSON *l = cJSON_GetObjectItem(start, "line");
  cJSON *c = cJSON_GetObjectItem(start, "character");
  if (l && cJSON_IsNumber(l)) line = l->valueint;
  if (c && cJSON_IsNumber(c)) column = c->valueint;
}

static inline std::string _GetString(cJSON *obj, const char *key)
{
  cJSON *item = cJSON_GetObjectItem(obj, key);
  if (item && cJSON_IsString(item)) return cJSON_GetStringValue(item);
  return "";
}

// SymbolInformation / WorkspaceSymbol: { name, kind, containerName?, location: { uri, range? } }
static inline bool _ParseSymbolInformation(cJSON *item, LspSymbol &sym)
{
  sym.name = _GetString(item, "name");
  if (sym.name.empty()) return false;
  cJSON *kind = cJSON_GetObjectItem(item, "kind");
  if (kind && cJSON_IsNumber(kind)) sym.kind = kind->valueint;
  sym.container = _GetString(item, "containerName");
  cJSON *location = cJSON_GetObjectItem(item, "location");
  if (location && cJSON_IsObject(location)) {
    std::string uri = _GetString(location, "uri");
    if (!uri.empty()) sym.path = UriToPath(uri);
    _ParseRangeStart(cJSON_GetObjectItem(location, "range"), sym.line, sym.column);
  }
  return true;
}

static void _FlattenDocumentSymbols(cJSON *arr, std::string_view path, const std::string &container,
                                    int depth, std::vector<LspSymbol> &out)
{
  for (cJSON *it = arr->child; it; it = it->next) {
    if (!cJSON_IsObject(it)) continue;
    LspSymbol sym;
    sym.name = _GetString(it, "name");
    if (sym.name.empty()) continue;
    sym.detail = _GetString(it, "detail");
    cJSON *kind = cJSON_GetObjectItem(it, "kind");
    if (kind && cJSON_IsNumber(kind)) sym.kind = kind->valueint;
    sym.container = container;
    sym.path = std::string(path);
    sym.depth = depth;
    // selectionRange is the name itself; range covers the whole body
    // (including leading comments), so it's only the fallback.
    _ParseRangeStart(cJSON_GetObjectItem(it, "range"), sym.line, sym.column);
    _ParseRangeStart(cJSON_GetObjectItem(it, "selectionRange"), sym.line, sym.column);
    std::string name = sym.name;
    out.push_back(std::move(sym));

    cJSON *children = cJSON_GetObjectItem(it, "children");
    if (children && cJSON_IsArray(children)) {
      _FlattenDocumentSymbols(children, path, name, depth + 1, out);
    }
  }
}

auto LspParseDocumentSymbols(cJSON *result, std::string_view path) -> std::vector<LspSymbol>
{
  std::vector<LspSymbol> symbols;
  if (!result || !cJSON_IsArray(result)) return symbols;

  // The two shapes can't be mixed within one response, so the first
  // element decides: SymbolInformation has a location, DocumentSymbol a
  // selectionRange.
  cJSON *first = result->child;
  if (first && cJSON_IsObject(first) && cJSON_GetObjectItem(first, "location")) {
    for (cJSON *it = result->child; it; it = it->next) {
      if (!cJSON_IsObject(it)) continue;
      LspSymbol sym;
      if (_ParseSymbolInformation(it, sym)) {
        if (sym.path.empty()) sym.path = std::string(path);
        symbols.push_back(std::move(sym));
      }
    }
  } else {
    _FlattenDocumentSymbols(result, path, "", 0, symbols);
  }
  return symbols;
}

auto LspParseWorkspaceSymbols(cJSON *result) -> std::vector<LspSymbol>
{
  std::vector<LspSymbol> symbols;
  if (!result || !cJSON_IsArray(result)) return symbols;
  for (cJSON *it = result->child; it; it = it->next) {
    if (!cJSON_IsObject(it)) continue;
    LspSymbol sym;
    if (_ParseSymbolInformation(it, sym) && !sym.path.empty()) {
      symbols.push_back(std::move(sym));
    }
  }
  return symbols;
}

auto LspParseSemanticTokens(cJSON *result, const LspSemanticTokensLegend &legend,
                            std::function<std::string_view(I64 line)> get_line) -> std::vector<LspSemanticToken>
{
  std::vector<LspSemanticToken> tokens;
  if (!result || !cJSON_IsObject(result)) return tokens;

  cJSON *data = cJSON_GetObjectItem(result, "data");
  if (!data || !cJSON_IsArray(data)) return tokens;

  I64 current_line = 0;
  I64 current_utf16_col = 0;

  cJSON *it = data->child;
  while (it) {
    if (!it || !it->next || !it->next->next || !it->next->next->next || !it->next->next->next->next) break;
    cJSON *c_dline = it;
    cJSON *c_dstart = it->next;
    cJSON *c_len = it->next->next;
    cJSON *c_type = it->next->next->next;
    cJSON *c_mods = it->next->next->next->next;
    it = c_mods->next;

    if (!cJSON_IsNumber(c_dline) || !cJSON_IsNumber(c_dstart) || !cJSON_IsNumber(c_len) ||
        !cJSON_IsNumber(c_type) || !cJSON_IsNumber(c_mods)) {
      continue;
    }

    I64 delta_line = (I64)c_dline->valuedouble;
    I64 delta_start = (I64)c_dstart->valuedouble;
    I64 length = (I64)c_len->valuedouble;
    UZ type_idx = (UZ)c_type->valuedouble;
    U32 mod_bits = (U32)c_mods->valuedouble;

    if (delta_line > 0) {
      current_line += delta_line;
      current_utf16_col = delta_start;
    } else {
      current_utf16_col += delta_start;
    }

    std::string_view line_text = get_line ? get_line(current_line) : "";
    I64 start_col = LspCodepointColumn(line_text, current_utf16_col);
    I64 end_col = LspCodepointColumn(line_text, current_utf16_col + length);

    LspSemanticToken tok;
    tok.line = current_line;
    tok.start_col = start_col;
    tok.end_col = end_col;

    if (type_idx < legend.token_types.size()) {
      tok.token_type = legend.token_types[type_idx];
    }

    for (UZ m = 0; m < legend.token_modifiers.size(); m++) {
      if (mod_bits & (1u << m)) {
        tok.token_modifiers.push_back(legend.token_modifiers[m]);
      }
    }

    tokens.push_back(std::move(tok));
  }

  return tokens;
}

auto LspParseInlayHints(cJSON *result) -> std::vector<LspInlayHint>
{
  std::vector<LspInlayHint> hints;
  if (!result || !cJSON_IsArray(result)) return hints;

  for (cJSON *it = result->child; it; it = it->next) {
    if (!cJSON_IsObject(it)) continue;

    cJSON *pos = cJSON_GetObjectItem(it, "position");
    if (!pos || !cJSON_IsObject(pos)) continue;

    cJSON *c_line = cJSON_GetObjectItem(pos, "line");
    cJSON *c_col = cJSON_GetObjectItem(pos, "character");
    if (!cJSON_IsNumber(c_line) || !cJSON_IsNumber(c_col)) continue;

    LspInlayHint hint;
    hint.line = (I64)c_line->valuedouble;
    hint.column = (I64)c_col->valuedouble;

    cJSON *label = cJSON_GetObjectItem(it, "label");
    if (cJSON_IsString(label)) {
      hint.label = label->valuestring ? label->valuestring : "";
    } else if (cJSON_IsArray(label)) {
      // InlayHintLabelPart[]
      for (cJSON *part = label->child; part; part = part->next) {
        if (cJSON_IsObject(part)) {
          cJSON *val = cJSON_GetObjectItem(part, "value");
          if (cJSON_IsString(val) && val->valuestring) {
            hint.label += val->valuestring;
          }
        }
      }
    }

    if (hint.label.empty()) continue;

    cJSON *kind = cJSON_GetObjectItem(it, "kind");
    if (cJSON_IsNumber(kind)) {
      int k = kind->valueint;
      if (k == 1) hint.kind = LspInlayHint::Kind::TYPE;
      else if (k == 2) hint.kind = LspInlayHint::Kind::PARAMETER;
    }

    cJSON *pad_left = cJSON_GetObjectItem(it, "paddingLeft");
    if (cJSON_IsTrue(pad_left)) hint.padding_left = true;

    cJSON *pad_right = cJSON_GetObjectItem(it, "paddingRight");
    if (cJSON_IsTrue(pad_right)) hint.padding_right = true;

    hints.push_back(std::move(hint));
  }

  return hints;
}

// `text` as a fenced code block, with a fence longer than any run of
// backticks in it.
static std::string _FenceCode(std::string_view text, std::string_view lang)
{
  size_t longest = 0, run = 0;
  for (char c : text) {
    run = c == '`' ? run + 1 : 0;
    longest = std::max(longest, run);
  }
  std::string fence(std::max<size_t>(3, longest + 1), '`');
  std::string out = fence + std::string(lang) + "\n" + std::string(text);
  if (!out.ends_with('\n')) out += '\n';
  return out + fence;
}

auto LspHoverMarkdown(cJSON *contents) -> std::string
{
  if (!contents) return "";
  if (cJSON_IsString(contents)) return cJSON_GetStringValue(contents); // MarkedString: markdown
  if (cJSON_IsArray(contents)) {
    std::string out;
    for (cJSON *item = contents->child; item; item = item->next) {
      std::string part = LspHoverMarkdown(item);
      if (part.empty()) continue;
      if (!out.empty()) out += "\n\n";
      out += part;
    }
    return out;
  }
  if (!cJSON_IsObject(contents)) return "";
  const char *value = cJSON_GetStringValue(cJSON_GetObjectItem(contents, "value"));
  if (!value) return "";
  // MarkedString {language, value}: code.
  if (const char *language = cJSON_GetStringValue(cJSON_GetObjectItem(contents, "language"))) {
    return _FenceCode(value, language);
  }
  // MarkupContent {kind, value}: plain text keeps its line breaks and isn't
  // read as markdown.
  const char *kind = cJSON_GetStringValue(cJSON_GetObjectItem(contents, "kind"));
  if (kind && std::string_view(kind) == "plaintext") return _FenceCode(value, "");
  return value;
}

auto LspProgressText(const LspProgress &progress) -> std::string
{
  std::string text = progress.title.empty() ? "working" : progress.title;
  if (progress.percentage >= 0) {
    text += " " + std::to_string(progress.percentage) + "%";
  } else if (!progress.message.empty()) {
    text += ": " + progress.message;
  }
  return text;
}

// $/progress: begin, report and end of work the server does on its own.
static void _HandleProgress(LspClient &client, cJSON *params)
{
  cJSON *token_item = cJSON_GetObjectItem(params, "token");
  cJSON *value = cJSON_GetObjectItem(params, "value");
  if (!token_item || !cJSON_IsObject(value)) return;
  // A token is a string or a number.
  std::string token = cJSON_IsString(token_item) ? cJSON_GetStringValue(token_item)
                                                 : std::to_string((long long)cJSON_GetNumberValue(token_item));
  std::string kind = _GetString(value, "kind");
  auto it = std::find_if(client.progress.begin(), client.progress.end(),
                         [&](const LspProgress &p) { return p.token == token; });

  if (kind == "end") {
    if (it != client.progress.end()) {
      client.progress.erase(it);
      client.progress_ended++;
    }
    return;
  }
  if (kind == "begin" && it == client.progress.end()) {
    client.progress.push_back({.token = token});
    it = client.progress.end() - 1;
  }
  if (it == client.progress.end()) return; // a report for work we never saw begin
  if (kind == "begin") it->title = _GetString(value, "title");
  if (cJSON_HasObjectItem(value, "message")) it->message = _GetString(value, "message");
  cJSON *percentage = cJSON_GetObjectItem(value, "percentage");
  if (percentage && cJSON_IsNumber(percentage)) it->percentage = percentage->valueint;
  _LSPAt().Info("LSP progress: %s", LspProgressText(*it).c_str());
}

// Requests the server sends us. Each gets an answer: servers wait on them
// (rust-analyzer, for one, won't report indexing until its
// window/workDoneProgress/create is answered).
static void _HandleServerRequest(LspClient &client, JsonRpcMsg &rpc_msg)
{
  const std::string &method = rpc_msg.method;
  if (method == "window/workDoneProgress/create" || method == "client/registerCapability" ||
      method == "client/unregisterCapability" || method == "window/showMessageRequest" ||
      method.ends_with("/refresh")) {
    // Nothing to set up: progress is tracked from its "begin".
    client.json_rpc.RespondJson(rpc_msg.id, nullptr);
  } else if (method == "workspace/configuration") {
    // No settings of our own: null for each item asked about, which
    // servers take as "use your defaults".
    cJSON *result = cJSON_CreateArray();
    cJSON *items = cJSON_GetObjectItem(rpc_msg.params, "items");
    for (cJSON *it = cJSON_IsArray(items) ? items->child : nullptr; it; it = it->next) {
      cJSON_AddItemToArray(result, cJSON_CreateNull());
    }
    client.json_rpc.RespondJson(rpc_msg.id, result);
  } else if (method == "workspace/applyEdit") {
    _DocLines lines{client, {}};
    _PositionsFromServer(rpc_msg.params, "", lines);
    LspWorkspaceEdit edit = _ParseWorkspaceEdit(cJSON_GetObjectItem(rpc_msg.params, "edit"));
    bool applied = edit.available && client.apply_edit && client.apply_edit(edit);
    cJSON *result = cJSON_CreateObject();
    cJSON_AddBoolToObject(result, "applied", applied);
    if (!applied) cJSON_AddStringToObject(result, "failureReason", edit.available ? "the editor didn't apply it" : "no text edits");
    client.json_rpc.RespondJson(rpc_msg.id, result);
  } else if (method == "workspace/workspaceFolders") {
    if (client.root.empty()) {
      client.json_rpc.RespondJson(rpc_msg.id, nullptr);
    } else {
      cJSON *result = cJSON_CreateArray();
      cJSON *folder = cJSON_CreateObject();
      cJSON_AddStringToObject(folder, "uri", NormalizePath(client.root).c_str());
      cJSON_AddStringToObject(folder, "name", std::filesystem::path(client.root).filename().string().c_str());
      cJSON_AddItemToArray(result, folder);
      client.json_rpc.RespondJson(rpc_msg.id, result);
    }
  } else {
    client.json_rpc.RespondError(rpc_msg.id, -32601, "Method not found: " + method);
  }
}

static inline
void HandleMethod(LspClient &client, JsonRpcMsg &rpc_msg)
{
  JsonReader::Errors errors;

  if (rpc_msg.kind == JsonRpcMsg::Kind::REQUEST) {
    _HandleServerRequest(client, rpc_msg);
    return;
  }

  if (rpc_msg.method == "initialize") {
    client.state = LspState::INIT_DONE;
    cJSON *capabilities = cJSON_GetObjectItem(rpc_msg.params, "capabilities");
    const char *encoding = cJSON_GetStringValue(cJSON_GetObjectItem(capabilities, "positionEncoding"));
    if (encoding && std::string_view(encoding) != "utf-16") {
      _LSPAt().Error("LSP: the server counts positions in %s, not the utf-16 asked for", encoding);
    }
    // textDocumentSync: a TextDocumentSyncKind (no saves), or options whose
    // `save` is a bool or SaveOptions {includeText}.
    cJSON *save = cJSON_GetObjectItem(cJSON_GetObjectItem(capabilities, "textDocumentSync"), "save");
    client.wants_save = cJSON_IsTrue(save) || cJSON_IsObject(save);
    client.wants_save_text = cJSON_IsTrue(cJSON_GetObjectItem(save, "includeText"));
    cJSON *highlight = cJSON_GetObjectItem(capabilities, "documentHighlightProvider");
    client.can_highlight = cJSON_IsTrue(highlight) || cJSON_IsObject(highlight);
    cJSON *sem = cJSON_GetObjectItem(capabilities, "semanticTokensProvider");
    client.can_semantic_tokens = cJSON_IsTrue(sem) || cJSON_IsObject(sem);
    if (sem && cJSON_IsObject(sem)) {
      cJSON *legend = cJSON_GetObjectItem(sem, "legend");
      if (legend && cJSON_IsObject(legend)) {
        client.semantic_tokens_legend.token_types.clear();
        cJSON *types = cJSON_GetObjectItem(legend, "tokenTypes");
        if (types && cJSON_IsArray(types)) {
          for (cJSON *it = types->child; it; it = it->next) {
            if (cJSON_IsString(it) && it->valuestring) {
              client.semantic_tokens_legend.token_types.emplace_back(it->valuestring);
            }
          }
        }
        client.semantic_tokens_legend.token_modifiers.clear();
        cJSON *mods = cJSON_GetObjectItem(legend, "tokenModifiers");
        if (mods && cJSON_IsArray(mods)) {
          for (cJSON *it = mods->child; it; it = it->next) {
            if (cJSON_IsString(it) && it->valuestring) {
              client.semantic_tokens_legend.token_modifiers.emplace_back(it->valuestring);
            }
          }
        }
      }
    }
    cJSON *inlay = cJSON_GetObjectItem(capabilities, "inlayHintProvider");
    client.can_inlay_hints = cJSON_IsTrue(inlay) || cJSON_IsObject(inlay);
    JsonWriter writer;
    client.json_rpc.SendNow(JsonRpcMsg::Kind::NOTIFICATION, "initialized", writer);
    client.json_rpc.Unlock();
  } else if (rpc_msg.method == "$/progress") {
    _HandleProgress(client, rpc_msg.params);
  } else if (rpc_msg.method == "textDocument/publishDiagnostics") {
    // Each as sent, before its positions are converted.
    std::vector<std::string> sent;
    cJSON *items = cJSON_GetObjectItem(rpc_msg.params, "diagnostics");
    for (cJSON *it = cJSON_IsArray(items) ? items->child : nullptr; it; it = it->next) {
      sent.push_back(JsonPrint(it).value_or(""));
    }
    _DocLines lines{client, {}};
    _PositionsFromServer(rpc_msg.params, "", lines);
    UZ index = 0;
    JsonReader reader(rpc_msg.params, errors);
    client.diagnostics.clear();
    reader.GetObject([&](JsonReader obj) {
      std::string uri;
      obj.Key("uri").GetString(uri);
      _LSPAt().Info("Received diagnostics for %s", uri.c_str());
      obj.Key("diagnostics").GetArray([&](JsonReader diagnostics_obj) {
        std::string json = index < sent.size() ? std::move(sent[index]) : "";
        index++;
        diagnostics_obj.GetObject([&](JsonReader diag) {
          std::string msg;
          UZ line_start = 0, line_end = 0, col_start = 0, col_end = 0;
          double severity = 1;
          diag.Key("message").GetString(msg);
          diag.Key("range").Key("start").Key("line").GetUZ(line_start);
          diag.Key("range").Key("start").Key("character").GetUZ(col_start);
          diag.Key("range").Key("end").Key("line").GetUZ(line_end);
          diag.Key("range").Key("end").Key("character").GetUZ(col_end);
          diag.Key("severity").GetNumber(severity);

          if (line_start > line_end) {
            _LSPAt().Error("LSP: Invalid diagnostic range (%zu > %zu)", line_start, line_end);
            return;
          }

          LspDiagnostic diagnostic = {};
          diagnostic.msg = std::move(msg);
          diagnostic.line_start = line_start;
          diagnostic.line_end = line_end;
          diagnostic.col_start = col_start;
          diagnostic.col_end = col_end;
          diagnostic.severity = (int)severity;
          diagnostic.uri = uri;
          diagnostic.json = std::move(json);
          if (diag.HasKey("source")) {
            diag.Key("source").GetString(diagnostic.source);
          }
          if (diag.HasKey("code")) {
            cJSON *code_item = cJSON_GetObjectItemCaseSensitive(diag.root, "code");
            if (code_item) {
              if (cJSON_IsString(code_item) && code_item->valuestring) {
                diagnostic.code = code_item->valuestring;
              } else if (cJSON_IsNumber(code_item)) {
                diagnostic.code = std::to_string((long long)code_item->valuedouble);
              }
            }
          }
          client.diagnostics.push_back(std::move(diagnostic));
        });       

        return false;
      });
      // diagnostics above only holds the latest publish; keep every file's
      // set, which is what editors (by their own file's URI), lsp.diagnostics
      // and ClaudeBridge read. An empty publish clears that file's entry.
      if (client.diagnostics.empty()) {
        client.diagnostics_by_uri.erase(uri);
      } else {
        client.diagnostics_by_uri[uri] = RefCnt<std::vector<LspDiagnostic>>::Make(client.diagnostics);
      }
    });

    if (reader.DumpErrors()) {
      return;
    }
  }
}

// ---- Responses, parsed. Each takes the response's result: nullptr (an
// error, or a stale answer) and anything malformed give the empty value.

static std::vector<LspCompletion> _ParseCompletions(cJSON *result)
{
  std::vector<LspCompletion> completions;
  cJSON *item = nullptr;
  if (cJSON_IsArray(result)) {
    item = result->child;
  } else if (cJSON_IsObject(result)) {
    cJSON *items_obj = cJSON_GetObjectItem(result, "items");
    item = items_obj ? items_obj->child : nullptr;
  } else if (result && !cJSON_IsNull(result)) {
    _LSPAt().Error("LSP: Invalid completion item");
  }

  while (item != nullptr) {
    if (completions.size() >= 20) {
      break;
    }
    cJSON *label = cJSON_GetObjectItem(item, "label");
    if (label != nullptr && cJSON_IsString(label)) {
      const char *label_cstr = cJSON_GetStringValue(label);
      if (label_cstr && strlen(label_cstr) < 100) {
        LspCompletion completion = {};
        /* find if it's a duplicate */
        bool is_duplicate = false;
        std::string label_str(label_cstr);
        for (UZ i = 0; i < completions.size(); i++) {
          if (completions[i].label == label_str) {
            is_duplicate = true;
            break;
          }
        }
        if (!is_duplicate) {
          completion.label = label_str;

          // Parse insertText if present
          cJSON *insert_text = cJSON_GetObjectItem(item, "insertText");
          if (insert_text && cJSON_IsString(insert_text)) {
            completion.insert_text = cJSON_GetStringValue(insert_text);
          }

          // Parse textEdit if present (preferred over insertText)
          cJSON *text_edit = cJSON_GetObjectItem(item, "textEdit");
          if (text_edit && cJSON_IsObject(text_edit)) {
            cJSON *new_text = cJSON_GetObjectItem(text_edit, "newText");
            cJSON *range = cJSON_GetObjectItem(text_edit, "range");
            if (new_text && cJSON_IsString(new_text) && range && cJSON_IsObject(range)) {
              completion.edit_new_text = cJSON_GetStringValue(new_text);
              completion.has_text_edit = true;
              cJSON *start = cJSON_GetObjectItem(range, "start");
              cJSON *end = cJSON_GetObjectItem(range, "end");
              if (start && end) {
                cJSON *sl = cJSON_GetObjectItem(start, "line");
                cJSON *sc = cJSON_GetObjectItem(start, "character");
                cJSON *el = cJSON_GetObjectItem(end, "line");
                cJSON *ec = cJSON_GetObjectItem(end, "character");
                if (sl) completion.edit_start_line = (I64)cJSON_GetNumberValue(sl);
                if (sc) completion.edit_start_col  = (I64)cJSON_GetNumberValue(sc);
                if (el) completion.edit_end_line   = (I64)cJSON_GetNumberValue(el);
                if (ec) completion.edit_end_col    = (I64)cJSON_GetNumberValue(ec);
              }
            }
          }

          completions.push_back(completion);
        }
      }
    } else {
      _LSPAt().Error("LSP: Invalid completion item");
    }

    item = item->next;
  }
  return completions;
}

// definition, declaration, implementation, typeDefinition: a Location, a
// LocationLink, or an array of either; the first is the one gone to.
static std::optional<LspDefinitionResult> _ParseLocationTarget(cJSON *result)
{
  cJSON *target = nullptr;
  if (cJSON_IsArray(result) && cJSON_GetArraySize(result) > 0) {
    target = cJSON_GetArrayItem(result, 0);
  } else if (cJSON_IsObject(result)) {
    target = result;
  }
  if (target == nullptr) return std::nullopt;

  cJSON *uri_item = cJSON_GetObjectItem(target, "uri");
  if (!uri_item) uri_item = cJSON_GetObjectItem(target, "targetUri");

  // A Location's range, or a LocationLink's name (targetSelectionRange)
  // rather than its whole item (targetRange, from the doc comment on).
  cJSON *range_item = cJSON_GetObjectItem(target, "range");
  if (!range_item) range_item = cJSON_GetObjectItem(target, "targetSelectionRange");
  if (!range_item) range_item = cJSON_GetObjectItem(target, "targetRange");

  if (!uri_item || !cJSON_IsString(uri_item) || !range_item || !cJSON_IsObject(range_item)) return std::nullopt;
  cJSON *start_item = cJSON_GetObjectItem(range_item, "start");
  if (!start_item || !cJSON_IsObject(start_item)) return std::nullopt;
  cJSON *line_item = cJSON_GetObjectItem(start_item, "line");
  cJSON *col_item = cJSON_GetObjectItem(start_item, "character");
  if (!line_item || !col_item) return std::nullopt;

  LspDefinitionResult def;
  def.path = UriToPath(cJSON_GetStringValue(uri_item));
  def.line = line_item->valueint;
  def.column = col_item->valueint;
  def.available = true;
  _LSPAt().Info("LSP location resolved: %s:%lld:%lld", def.path.c_str(), (long long)def.line, (long long)def.column);
  return def;
}

static std::vector<LspLocation> _ParseReferences(cJSON *result)
{
  std::vector<LspLocation> references;
  if (!cJSON_IsArray(result)) return references;
  for (cJSON *it = result->child; it; it = it->next) {
    if (!cJSON_IsObject(it)) continue;
    cJSON *uri_item = cJSON_GetObjectItem(it, "uri");
    cJSON *range_item = cJSON_GetObjectItem(it, "range");
    if (!uri_item || !cJSON_IsString(uri_item) || !range_item || !cJSON_IsObject(range_item)) continue;
    cJSON *start_item = cJSON_GetObjectItem(range_item, "start");
    cJSON *end_item = cJSON_GetObjectItem(range_item, "end");
    if (!start_item || !cJSON_IsObject(start_item)) continue;
    LspLocation loc;
    loc.path = UriToPath(cJSON_GetStringValue(uri_item));
    cJSON *l = cJSON_GetObjectItem(start_item, "line");
    cJSON *c = cJSON_GetObjectItem(start_item, "character");
    if (l) loc.line = l->valueint;
    if (c) loc.column = c->valueint;
    if (end_item && cJSON_IsObject(end_item)) {
      cJSON *el = cJSON_GetObjectItem(end_item, "line");
      cJSON *ec = cJSON_GetObjectItem(end_item, "character");
      if (el) loc.end_line = el->valueint;
      if (ec) loc.end_column = ec->valueint;
    }
    references.push_back(loc);
  }
  _LSPAt().Info("LSP references count: %zu", references.size());
  return references;
}

// A Command: { title, command, arguments? }.
static std::optional<LspCommand> _ParseCommand(cJSON *item)
{
  LspCommand command;
  command.title = _GetString(item, "title");
  command.command = _GetString(item, "command");
  if (command.command.empty()) return std::nullopt;
  if (cJSON *arguments = cJSON_GetObjectItem(item, "arguments"); cJSON_IsArray(arguments)) {
    command.arguments = JsonPrint(arguments).value_or("");
  }
  return command;
}

// CodeActions, or Commands standing for one (a bare Command's `command` is
// its name; a CodeAction's is a Command).
static std::vector<LspCodeAction> _ParseCodeActions(cJSON *result)
{
  std::vector<LspCodeAction> code_actions;
  if (!cJSON_IsArray(result)) return code_actions;
  for (cJSON *it = result->child; it; it = it->next) {
    if (!cJSON_IsObject(it)) continue;
    LspCodeAction action;
    cJSON *title = cJSON_GetObjectItem(it, "title");
    if (title && cJSON_IsString(title)) {
      action.title = cJSON_GetStringValue(title);
    }
    cJSON *command = cJSON_GetObjectItem(it, "command");
    if (cJSON_IsString(command)) {
      action.command = _ParseCommand(it);
    } else if (cJSON_IsObject(command)) {
      action.command = _ParseCommand(command);
    }
    cJSON *kind = cJSON_GetObjectItem(it, "kind");
    if (kind && cJSON_IsString(kind)) {
      action.kind = cJSON_GetStringValue(kind);
    }
    cJSON *is_pref = cJSON_GetObjectItem(it, "isPreferred");
    if (is_pref && cJSON_IsBool(is_pref)) {
      action.is_preferred = cJSON_IsTrue(is_pref);
    }
    cJSON *edit_obj = cJSON_GetObjectItem(it, "edit");
    if (edit_obj && cJSON_IsObject(edit_obj)) {
      LspWorkspaceEdit ws = _ParseWorkspaceEdit(edit_obj);
      if (ws.available) {
        action.edit = ws;
      }
    }
    // One that does nothing, or that the server says can't be done here.
    if (cJSON_IsObject(cJSON_GetObjectItem(it, "disabled"))) continue;
    if (!action.title.empty() && (action.edit || action.command)) {
      code_actions.push_back(action);
    }
  }
  _LSPAt().Info("LSP code actions count: %zu", code_actions.size());
  return code_actions;
}

static std::optional<LspWorkspaceEdit> _ParseRename(cJSON *result)
{
  if (!cJSON_IsObject(result)) return std::nullopt;
  LspWorkspaceEdit ws = _ParseWorkspaceEdit(result);
  if (!ws.available) return std::nullopt;
  return ws;
}

static std::vector<LspTextEdit> _ParseFormatting(cJSON *result)
{
  std::vector<LspTextEdit> edits;
  if (!cJSON_IsArray(result)) return edits;
  for (cJSON *it = result->child; it; it = it->next) {
    if (cJSON_IsObject(it)) {
      edits.push_back(_ParseTextEdit(it));
    }
  }
  _LSPAt().Info("LSP formatting edits count: %zu", edits.size());
  return edits;
}

static std::optional<LspHoverInfo> _ParseHover(cJSON *result)
{
  if (!cJSON_IsObject(result)) return std::nullopt;
  std::string hover_str = LspHoverMarkdown(cJSON_GetObjectItem(result, "contents"));
  if (hover_str.empty()) return std::nullopt;

  LspHoverInfo h;
  h.text = hover_str;
  h.available = true;
  cJSON *range_item = cJSON_GetObjectItem(result, "range");
  if (range_item && cJSON_IsObject(range_item)) {
    cJSON *start_item = cJSON_GetObjectItem(range_item, "start");
    if (start_item && cJSON_IsObject(start_item)) {
      cJSON *line_item = cJSON_GetObjectItem(start_item, "line");
      cJSON *col_item = cJSON_GetObjectItem(start_item, "character");
      if (line_item && col_item) {
        h.line = line_item->valueint;
        h.column = col_item->valueint;
      }
    }
  }
  _LSPAt().Info("LSP hover resolved: %s", hover_str.c_str());
  return h;
}

// DocumentHighlight[]: { range, kind? }.
static std::vector<LspHighlight> _ParseDocumentHighlights(cJSON *result)
{
  std::vector<LspHighlight> highlights;
  if (!cJSON_IsArray(result)) return highlights;
  for (cJSON *it = result->child; it; it = it->next) {
    LspTextEdit range = _ParseTextEdit(it); // just its range
    if (!cJSON_IsObject(cJSON_GetObjectItem(it, "range"))) continue;
    LspHighlight highlight;
    highlight.start_line = range.start_line;
    highlight.start_col = range.start_col;
    highlight.end_line = range.end_line;
    highlight.end_col = range.end_col;
    cJSON *kind = cJSON_GetObjectItem(it, "kind");
    if (cJSON_IsNumber(kind) && kind->valueint >= 1 && kind->valueint <= 3) {
      highlight.kind = (LspHighlight::Kind)kind->valueint;
    }
    highlights.push_back(highlight);
  }
  return highlights;
}

// MarkupContent or a plain string.
static std::string _ParseDocumentation(cJSON *doc)
{
  if (!doc) return "";
  if (cJSON_IsString(doc)) return cJSON_GetStringValue(doc);
  if (cJSON_IsObject(doc)) {
    cJSON *val = cJSON_GetObjectItem(doc, "value");
    if (val && cJSON_IsString(val)) return cJSON_GetStringValue(val);
  }
  return "";
}

static std::optional<LspSignatureHelp> _ParseSignatureHelp(cJSON *result)
{
  if (!cJSON_IsObject(result)) return std::nullopt;

  LspSignatureHelp sig_help;
  sig_help.available = true;
  cJSON *active_sig = cJSON_GetObjectItem(result, "activeSignature");
  if (active_sig && cJSON_IsNumber(active_sig)) {
    sig_help.active_signature = active_sig->valueint;
  }
  cJSON *active_param = cJSON_GetObjectItem(result, "activeParameter");
  if (active_param && cJSON_IsNumber(active_param)) {
    sig_help.active_parameter = active_param->valueint;
  }

  cJSON *signatures = cJSON_GetObjectItem(result, "signatures");
  if (signatures && cJSON_IsArray(signatures)) {
    for (cJSON *s = signatures->child; s; s = s->next) {
      if (!cJSON_IsObject(s)) continue;
      LspSignatureInformation sig_info;
      cJSON *label = cJSON_GetObjectItem(s, "label");
      if (label && cJSON_IsString(label)) {
        sig_info.label = cJSON_GetStringValue(label);
      }
      sig_info.documentation = _ParseDocumentation(cJSON_GetObjectItem(s, "documentation"));

      cJSON *sig_active_param = cJSON_GetObjectItem(s, "activeParameter");
      if (sig_active_param && cJSON_IsNumber(sig_active_param)) {
        sig_info.active_parameter = sig_active_param->valueint;
      }

      cJSON *parameters = cJSON_GetObjectItem(s, "parameters");
      if (parameters && cJSON_IsArray(parameters)) {
        for (cJSON *p = parameters->child; p; p = p->next) {
          if (!cJSON_IsObject(p)) continue;
          LspParameterInformation param_info;
          cJSON *p_label = cJSON_GetObjectItem(p, "label");
          if (p_label) {
            if (cJSON_IsString(p_label)) {
              param_info.label = cJSON_GetStringValue(p_label);
              param_info.is_range_offset = false;
            } else if (cJSON_IsArray(p_label) && cJSON_GetArraySize(p_label) >= 2) {
              // UTF-16 offsets into the signature's label, like positions.
              param_info.label_start = _Utf16ToByte(sig_info.label, cJSON_GetArrayItem(p_label, 0)->valueint);
              param_info.label_end = _Utf16ToByte(sig_info.label, cJSON_GetArrayItem(p_label, 1)->valueint);
              param_info.is_range_offset = true;
              if (param_info.label_end <= sig_info.label.size() && param_info.label_start < param_info.label_end) {
                param_info.label = sig_info.label.substr(param_info.label_start, param_info.label_end - param_info.label_start);
              }
            }
          }
          param_info.documentation = _ParseDocumentation(cJSON_GetObjectItem(p, "documentation"));
          sig_info.parameters.push_back(std::move(param_info));
        }
      }

      sig_help.signatures.push_back(std::move(sig_info));
    }
  }

  _LSPAt().Info("LSP signatureHelp count: %zu", sig_help.signatures.size());
  if (sig_help.signatures.empty()) return std::nullopt;
  return sig_help;
}

// A Position: the editor's line and column, for the server.
static void _WritePositionIn(const LspClient &client, JsonWriter &writer, const std::string &uri, I64 line, I64 column)
{
  writer.BeginObject();
    writer.Key("line").Number(line);
    writer.Key("character").Number(_ServerColumn(client, uri, line, column));
  writer.EndObject();
}

// textDocument {uri} plus a position: what most requests about a spot in
// a document send.
static void _WritePosition(const LspClient &client, JsonWriter &writer, std::string_view path, I64 line, I64 column)
{
  std::string uri = NormalizePath(path);
  writer.Key("textDocument").BeginObject();
    writer.Key("uri").String(uri);
  writer.EndObject();
  writer.Key("position");
  _WritePositionIn(client, writer, uri, line, column);
}

auto LspClient::Version(std::string_view path) const -> UZ
{
  auto it = this->versions.find(NormalizePath(path));
  return it == this->versions.end() ? 0 : it->second;
}

auto LspClient::Request(std::string method, std::string_view path, const void *owner,
                        JsonWriter &params, std::function<void(cJSON *result)> on_result,
                        bool check_version) -> UZ
{
  // At most one to supersede: every earlier one was cancelled the same way.
  if (owner) {
    this->CancelRequest(this->Pending(owner, method));
  }

  LspPendingRequest request;
  request.method = method;
  if (!path.empty()) {
    request.uri = NormalizePath(path);
    auto version = this->versions.find(request.uri);
    request.version = version == this->versions.end() ? 0 : version->second;
  }
  request.check_version = check_version;
  request.owner = owner;
  request.on_result = std::move(on_result);

  UZ id = this->json_rpc.Send(JsonRpcMsg::Kind::REQUEST, std::move(method), params);
  this->requests.emplace(id, std::move(request));
  return id;
}

auto LspClient::CancelRequest(UZ id) -> void
{
  if (this->requests.erase(id) == 0) {
    return;
  }
  // The server still answers (with an error, usually); JsonRpc keeps the id
  // so that answer is recognised, and Update drops it.
  JsonWriter writer;
  writer.BeginObject();
    writer.Key("id").Number((double)id);
  writer.EndObject();
  this->json_rpc.Send(JsonRpcMsg::Kind::NOTIFICATION, "$/cancelRequest", writer);
}

auto LspClient::CancelRequests(const void *owner) -> void
{
  std::vector<UZ> ids;
  for (const auto &[id, request] : this->requests) {
    if (request.owner == owner) ids.push_back(id);
  }
  for (UZ id : ids) {
    this->CancelRequest(id);
  }
}

auto LspClient::Pending(const void *owner, std::string_view method) const -> UZ
{
  for (const auto &[id, request] : this->requests) {
    if (request.owner == owner && request.method == method) return id;
  }
  return 0;
}

auto LspClient::SendReqComplete(const LspClientMsgReqComplete &msg, const void *owner,
                                LspOnResult<std::vector<LspCompletion>> on_result) -> UZ
{
  JsonWriter writer;
  writer.BeginObject();
    writer.Key("context").BeginObject();
      writer.Key("triggerKind").Number((double)LspTriggerKind::INVOKE);
    writer.EndObject();
    _WritePosition(*this, writer, msg.text_document_uri, msg.cursor_line, msg.cursor_column);
  writer.EndObject();

  return this->Request("textDocument/completion", msg.text_document_uri, owner, writer,
    [on_result = std::move(on_result)](cJSON *result) { on_result(_ParseCompletions(result)); });
}

// didOpen/didChange/didClose's textDocument: a didOpen starts the document's
// version at 1, and every didChange bumps it.
static void _WriteTextDocument(LspClient &client, JsonWriter &writer, const std::string &uri, bool is_open)
{
  UZ &version = client.versions[uri];
  version = is_open ? 1 : version + 1;
  writer.Key("textDocument").BeginObject();
    writer.Key("uri").String(uri);
    writer.Key("languageId").String(client.language_id);
    writer.Key("version").Number(version);
}

auto LspClient::SendOpenFile(const LspClientMsgFile &msg) -> void
{
  std::string uri = NormalizePath(msg.path);
  JsonWriter writer;
  writer.BeginObject();
    _WriteTextDocument(*this, writer, uri, true);
      writer.Key("text").String(msg.file);
    writer.EndObject();
  writer.EndObject();

  this->json_rpc.Send(JsonRpcMsg::Kind::NOTIFICATION, "textDocument/didOpen", writer);
  this->texts[uri] = _SplitLines(msg.file);
}

// Replaces from..to (the editor's lines and columns) in `lines` with `text`.
static void _ApplyEdit(std::vector<std::string> &lines, I64 from_line, I64 from_column,
                       I64 to_line, I64 to_column, std::string_view text)
{
  if (lines.empty()) lines.emplace_back();
  auto clamp_line = [&](I64 line) { return std::clamp<I64>(line, 0, (I64)lines.size() - 1); };
  // A column's byte offset in its line, at most the line's end.
  auto byte_at = [](std::string_view line, I64 column) {
    UZ byte = 0;
    for (; column > 0 && byte < line.size(); column--) byte += _CodepointBytes(line.substr(byte));
    return byte;
  };
  from_line = clamp_line(from_line);
  to_line = clamp_line(to_line);
  if (to_line < from_line) to_line = from_line;
  const std::string &first = lines[from_line], &last = lines[to_line];
  std::string joined = first.substr(0, byte_at(first, from_column)) + std::string(text) +
                       last.substr(std::max(byte_at(last, to_column), from_line == to_line ? byte_at(first, from_column) : 0));
  std::vector<std::string> replacement = _SplitLines(joined);
  lines.erase(lines.begin() + from_line, lines.begin() + to_line + 1);
  lines.insert(lines.begin() + from_line, std::make_move_iterator(replacement.begin()),
               std::make_move_iterator(replacement.end()));
}

auto LspClient::SendEditFile(const LspClientMsgEdit &msg) -> void
{
  std::string uri = NormalizePath(msg.path);
  JsonWriter writer;
  writer.BeginObject();
    _WriteTextDocument(*this, writer, uri, false);
    writer.EndObject();
    writer.Key("contentChanges").BeginArray();
    writer.BeginObject();
      writer.Key("range").BeginObject();
        writer.Key("start");
        _WritePositionIn(*this, writer, uri, msg.from_line, msg.from_column);
        writer.Key("end");
        _WritePositionIn(*this, writer, uri, msg.to_line, msg.to_column);
      writer.EndObject();
      writer.Key("text").String(msg.edit);
    writer.EndObject();
  writer.EndArray();

  this->json_rpc.Send(JsonRpcMsg::Kind::NOTIFICATION, "textDocument/didChange", writer);
  _ApplyEdit(this->texts[uri], msg.from_line, msg.from_column,
             msg.to_line, msg.to_column, msg.edit);
}

auto LspClient::SendChangeFile(const LspClientMsgFile &msg) -> void
{
  std::string uri = NormalizePath(msg.path);
  JsonWriter writer;
  writer.BeginObject();
    _WriteTextDocument(*this, writer, uri, false);
    writer.EndObject();
    writer.Key("contentChanges").BeginArray();
    writer.BeginObject();
      writer.Key("text").String(msg.file);
    writer.EndObject();
  writer.EndArray();

  this->json_rpc.Send(JsonRpcMsg::Kind::NOTIFICATION, "textDocument/didChange", writer);
  this->texts[uri] = _SplitLines(msg.file);
}

auto LspClient::SendCloseFile(const LspClientMsgFile &msg) -> void
{
  std::string uri = NormalizePath(msg.path);
  this->versions.erase(uri);
  this->texts.erase(uri);

  JsonWriter writer;
  writer.BeginObject();
    writer.Key("textDocument").BeginObject();
      writer.Key("uri").String(uri);
    writer.EndObject();
  writer.EndObject();

  this->json_rpc.Send(JsonRpcMsg::Kind::NOTIFICATION, "textDocument/didClose", writer);
}

auto LspClient::SendSaveFile(const LspClientMsgFile &msg) -> void
{
  // Before initialize is answered, it isn't known whether the server wants it.
  if (this->state != LspState::INIT_DONE || !this->wants_save) return;

  JsonWriter writer;
  writer.BeginObject();
    writer.Key("textDocument").BeginObject();
      writer.Key("uri").String(NormalizePath(msg.path));
    writer.EndObject();
    if (this->wants_save_text) {
      writer.Key("text").String(msg.file);
    }
  writer.EndObject();

  this->json_rpc.Send(JsonRpcMsg::Kind::NOTIFICATION, "textDocument/didSave", writer);
}

auto LspClient::SendReqDefinition(const LspClientMsgReqDefinition &msg, const void *owner,
                                  LspOnResult<std::optional<LspDefinitionResult>> on_result) -> UZ
{
  JsonWriter writer;
  writer.BeginObject();
    _WritePosition(*this, writer, msg.text_document_uri, msg.cursor_line, msg.cursor_column);
  writer.EndObject();

  return this->Request("textDocument/definition", msg.text_document_uri, owner, writer,
    [on_result = std::move(on_result)](cJSON *result) { on_result(_ParseLocationTarget(result)); });
}

auto LspClient::SendReqDeclaration(const LspClientMsgReqDefinition &msg, const void *owner,
                                   LspOnResult<std::optional<LspDefinitionResult>> on_result) -> UZ
{
  JsonWriter writer;
  writer.BeginObject();
    _WritePosition(*this, writer, msg.text_document_uri, msg.cursor_line, msg.cursor_column);
  writer.EndObject();

  return this->Request("textDocument/declaration", msg.text_document_uri, owner, writer,
    [on_result = std::move(on_result)](cJSON *result) { on_result(_ParseLocationTarget(result)); });
}

auto LspClient::SendReqImplementation(const LspClientMsgReqDefinition &msg, const void *owner,
                                      LspOnResult<std::optional<LspDefinitionResult>> on_result) -> UZ
{
  JsonWriter writer;
  writer.BeginObject();
    _WritePosition(*this, writer, msg.text_document_uri, msg.cursor_line, msg.cursor_column);
  writer.EndObject();

  return this->Request("textDocument/implementation", msg.text_document_uri, owner, writer,
    [on_result = std::move(on_result)](cJSON *result) { on_result(_ParseLocationTarget(result)); });
}

auto LspClient::SendReqTypeDefinition(const LspClientMsgReqDefinition &msg, const void *owner,
                                      LspOnResult<std::optional<LspDefinitionResult>> on_result) -> UZ
{
  JsonWriter writer;
  writer.BeginObject();
    _WritePosition(*this, writer, msg.text_document_uri, msg.cursor_line, msg.cursor_column);
  writer.EndObject();

  return this->Request("textDocument/typeDefinition", msg.text_document_uri, owner, writer,
    [on_result = std::move(on_result)](cJSON *result) { on_result(_ParseLocationTarget(result)); });
}

auto LspClient::SendReqHover(const LspClientMsgReqHover &msg, const void *owner,
                             LspOnResult<std::optional<LspHoverInfo>> on_result) -> UZ
{
  JsonWriter writer;
  writer.BeginObject();
    _WritePosition(*this, writer, msg.text_document_uri, msg.cursor_line, msg.cursor_column);
  writer.EndObject();

  return this->Request("textDocument/hover", msg.text_document_uri, owner, writer,
    [on_result = std::move(on_result)](cJSON *result) { on_result(_ParseHover(result)); });
}

auto LspClient::SendReqReferences(const LspClientMsgReqReferences &msg, const void *owner,
                                  LspOnResult<std::vector<LspLocation>> on_result) -> UZ
{
  JsonWriter writer;
  writer.BeginObject();
    _WritePosition(*this, writer, msg.text_document_uri, msg.cursor_line, msg.cursor_column);
    writer.Key("context").BeginObject();
      writer.Key("includeDeclaration").Bool(msg.include_declaration);
    writer.EndObject();
  writer.EndObject();

  return this->Request("textDocument/references", msg.text_document_uri, owner, writer,
    [on_result = std::move(on_result)](cJSON *result) { on_result(_ParseReferences(result)); });
}

auto LspClient::SendReqCodeAction(const LspClientMsgReqCodeAction &msg, const void *owner,
                                  LspOnResult<std::vector<LspCodeAction>> on_result) -> UZ
{
  std::string uri = NormalizePath(msg.text_document_uri);
  JsonWriter writer;
  writer.BeginObject();
    writer.Key("textDocument").BeginObject();
      writer.Key("uri").String(uri);
    writer.EndObject();
    writer.Key("range").BeginObject();
      writer.Key("start");
      _WritePositionIn(*this, writer, uri, msg.start_line, msg.start_column);
      writer.Key("end");
      _WritePositionIn(*this, writer, uri, msg.end_line, msg.end_column);
    writer.EndObject();
    writer.Key("context").BeginObject();
      // The diagnostics on those lines: servers offer the fixes for the
      // diagnostics named here (clangd offers none otherwise).
      writer.Key("diagnostics").BeginArray();
        auto file_diagnostics = this->diagnostics_by_uri.find(uri);
        if (file_diagnostics != this->diagnostics_by_uri.end() && file_diagnostics->second) {
          for (const LspDiagnostic &diagnostic : *file_diagnostics->second) {
            if (!diagnostic.json.empty() && (I64)diagnostic.line_start <= msg.end_line &&
                (I64)diagnostic.line_end >= msg.start_line) {
              writer.Raw(diagnostic.json);
            }
          }
        }
      writer.EndArray();
      writer.Key("triggerKind").Number(1); // Invoked
    writer.EndObject();
  writer.EndObject();

  return this->Request("textDocument/codeAction", msg.text_document_uri, owner, writer,
    [on_result = std::move(on_result)](cJSON *result) { on_result(_ParseCodeActions(result)); });
}

auto LspClient::SendReqRename(const LspClientMsgReqRename &msg, const void *owner,
                              LspOnResult<std::optional<LspWorkspaceEdit>> on_result) -> UZ
{
  JsonWriter writer;
  writer.BeginObject();
    _WritePosition(*this, writer, msg.text_document_uri, msg.cursor_line, msg.cursor_column);
    writer.Key("newName").String(msg.new_name);
  writer.EndObject();

  return this->Request("textDocument/rename", msg.text_document_uri, owner, writer,
    [on_result = std::move(on_result)](cJSON *result) { on_result(_ParseRename(result)); });
}

auto LspClient::SendReqFormatting(const LspClientMsgReqFormatting &msg, const void *owner,
                                  LspOnResult<std::vector<LspTextEdit>> on_result) -> UZ
{
  JsonWriter writer;
  writer.BeginObject();
    writer.Key("textDocument").BeginObject();
      writer.Key("uri").String(NormalizePath(msg.text_document_uri));
    writer.EndObject();
    writer.Key("options").BeginObject();
      writer.Key("tabSize").Number(msg.tab_size);
      writer.Key("insertSpaces").Bool(msg.insert_spaces);
    writer.EndObject();
  writer.EndObject();

  return this->Request("textDocument/formatting", msg.text_document_uri, owner, writer,
    [on_result = std::move(on_result)](cJSON *result) { on_result(_ParseFormatting(result)); });
}

auto LspClient::SendReqSignatureHelp(const LspClientMsgReqSignatureHelp &msg, const void *owner,
                                     LspOnResult<std::optional<LspSignatureHelp>> on_result) -> UZ
{
  JsonWriter writer;
  writer.BeginObject();
    _WritePosition(*this, writer, msg.text_document_uri, msg.cursor_line, msg.cursor_column);
    if (!msg.trigger_char.empty()) {
      writer.Key("context").BeginObject();
        writer.Key("triggerKind").Number(2); // TriggerCharacter
        writer.Key("triggerCharacter").String(msg.trigger_char);
        writer.Key("isRetrigger").Bool(msg.is_retrigger);
      writer.EndObject();
    }
  writer.EndObject();

  return this->Request("textDocument/signatureHelp", msg.text_document_uri, owner, writer,
    [on_result = std::move(on_result)](cJSON *result) { on_result(_ParseSignatureHelp(result)); });
}

auto LspClient::SendReqDocumentHighlight(const LspClientMsgReqDocumentHighlight &msg, const void *owner,
                                         LspOnResult<std::vector<LspHighlight>> on_result) -> UZ
{
  JsonWriter writer;
  writer.BeginObject();
    _WritePosition(*this, writer, msg.text_document_uri, msg.cursor_line, msg.cursor_column);
  writer.EndObject();

  return this->Request("textDocument/documentHighlight", msg.text_document_uri, owner, writer,
    [on_result = std::move(on_result)](cJSON *result) { on_result(_ParseDocumentHighlights(result)); });
}

auto LspClient::SendReqDocumentSymbol(const LspClientMsgReqDocumentSymbol &msg, const void *owner,
                                      LspOnResult<std::vector<LspSymbol>> on_result) -> UZ
{
  JsonWriter writer;
  writer.BeginObject();
    writer.Key("textDocument").BeginObject();
      writer.Key("uri").String(NormalizePath(msg.text_document_uri));
    writer.EndObject();
  writer.EndObject();

  // The symbols are listed by outline, not used at a position: an edit
  // since doesn't make them wrong enough to drop, so no version check.
  return this->Request("textDocument/documentSymbol", msg.text_document_uri, owner, writer,
    [on_result = std::move(on_result), path = std::string(msg.text_document_uri)](cJSON *result) {
      std::vector<LspSymbol> symbols = LspParseDocumentSymbols(result, path);
      _LSPAt().Info("LSP document symbols count: %zu", symbols.size());
      on_result(std::move(symbols));
    }, false);
}

auto LspClient::SendReqWorkspaceSymbol(const LspClientMsgReqWorkspaceSymbol &msg, const void *owner,
                                       LspOnResult<std::vector<LspSymbol>> on_result) -> UZ
{
  JsonWriter writer;
  writer.BeginObject();
    writer.Key("query").String(msg.query);
  writer.EndObject();

  return this->Request("workspace/symbol", "", owner, writer,
    [on_result = std::move(on_result)](cJSON *result) {
      std::vector<LspSymbol> symbols = LspParseWorkspaceSymbols(result);
      _LSPAt().Info("LSP workspace symbols count: %zu", symbols.size());
      on_result(std::move(symbols));
    });
}

auto LspClient::SendReqSemanticTokensFull(std::string_view path, const void *owner,
                                          LspOnResult<std::vector<LspSemanticToken>> on_result) -> UZ
{
  std::string uri = NormalizePath(path);
  JsonWriter writer;
  writer.BeginObject();
    writer.Key("textDocument").BeginObject();
      writer.Key("uri").String(uri);
    writer.EndObject();
  writer.EndObject();

  return this->Request("textDocument/semanticTokens/full", path, owner, writer,
    [this, on_result = std::move(on_result), uri](cJSON *result) {
      _DocLines lines{*this, {}};
      auto get_line = [&](I64 l) { return lines.Line(uri, l); };
      std::vector<LspSemanticToken> tokens = LspParseSemanticTokens(result, this->semantic_tokens_legend, get_line);
      on_result(std::move(tokens));
    });
}

auto LspClient::SendReqInlayHint(const LspClientMsgReqInlayHint &msg, const void *owner,
                                 LspOnResult<std::vector<LspInlayHint>> on_result) -> UZ
{
  std::string uri = NormalizePath(msg.text_document_uri);
  JsonWriter writer;
  writer.BeginObject();
    writer.Key("textDocument").BeginObject();
      writer.Key("uri").String(uri);
    writer.EndObject();
    writer.Key("range").BeginObject();
      writer.Key("start").BeginObject();
        writer.Key("line").Number(msg.start_line);
        writer.Key("character").Number(_ServerColumn(*this, uri, msg.start_line, msg.start_column));
      writer.EndObject();
      writer.Key("end").BeginObject();
        writer.Key("line").Number(msg.end_line);
        writer.Key("character").Number(_ServerColumn(*this, uri, msg.end_line, msg.end_column));
      writer.EndObject();
    writer.EndObject();
  writer.EndObject();

  return this->Request("textDocument/inlayHint", msg.text_document_uri, owner, writer,
    [on_result = std::move(on_result)](cJSON *result) {
      std::vector<LspInlayHint> hints = LspParseInlayHints(result);
      on_result(std::move(hints));
    });
}

auto LspClient::SendReqExecuteCommand(const LspCommand &command) -> UZ
{
  JsonWriter writer;
  writer.BeginObject();
    writer.Key("command").String(command.command);
    if (!command.arguments.empty()) {
      writer.Key("arguments").Raw(command.arguments);
    }
  writer.EndObject();

  return this->Request("workspace/executeCommand", "", nullptr, writer, [](cJSON *) {});
}

// The timeouts are there so a hung server can't leave a request (and the
// popup, lens or command waiting on it) pending forever, not to hurry a busy
// one: servers answer slowly while they index a project, so they're generous.
//   initialize                none: a server may index before it answers, and
//                             nothing else is sent until it does (Lock)
//   shutdown                  10 s: we're leaving anyway
//   workspace/executeCommand  2 min: a command can do real work (fix-all,
//                             organize imports across the project)
//   everything else           30 s
// A request that times out gets on_result(nullptr), like an error, and the
// server is told to drop it ($/cancelRequest).
auto LspRequestTimeoutMs(std::string_view method) -> U64
{
  if (method == "initialize") return 0;
  if (method == "shutdown") return 10'000;
  if (method == "workspace/executeCommand") return 120'000;
  return 30'000;
}

LspClient::LspClient(RefCnt<std::vector<std::string>> args, const std::string &root_dir)
  : json_rpc(std::move(args), JsonRpcFraming::CONTENT_LENGTH, root_dir), root(root_dir)
{
  _LSPAt().Info("LSP: Initializing LSP client");
  this->json_rpc.timeout_for = LspRequestTimeoutMs;

  /* initiate handshake */
  int pid = getpid();
  
  JsonWriter writer;

  writer.BeginObject();
    writer.Key("processId").Number(pid);
    // The project: rust-analyzer and gopls need one to load the crate or
    // module, and pyright and clangd look for their config files there.
    if (root.empty()) {
      writer.Key("rootUri").Null();
    } else {
      std::string root_uri = NormalizePath(root);
      writer.Key("rootUri").String(root_uri);
      writer.Key("rootPath").String(root);
      writer.Key("workspaceFolders").BeginArray();
        writer.BeginObject();
          writer.Key("uri").String(root_uri);
          writer.Key("name").String(std::filesystem::path(root).filename().string());
        writer.EndObject();
      writer.EndArray();
    }
    writer.Key("capabilities").BeginObject();
      // Lets the server report indexing and the like ($/progress).
      writer.Key("window").BeginObject();
        writer.Key("workDoneProgress").Bool(true);
      writer.EndObject();
      writer.Key("general").BeginObject();
        // Only the one every server takes: requests queued before the
        // server answers are written already, in a known encoding.
        writer.Key("positionEncodings").BeginArray();
          writer.String("utf-16");
        writer.EndArray();
      writer.EndObject();
      writer.Key("textDocument").BeginObject();
        writer.Key("synchronization").BeginObject();
          // rust-analyzer runs `cargo check` on a save.
          writer.Key("didSave").Bool(true);
        writer.EndObject();
        writer.Key("completion").BeginObject();
          // An object holding the list (a bare list made rust-analyzer refuse
          // to start: "Failed to deserialize InitializeParams").
          writer.Key("completionItemKind").BeginObject();
            writer.Key("valueSet").BeginArray();
              for (UZ i = 0; _COMPLETION_KINDS[i] != NULL; i++) {
                writer.Number(i + 1);
              }
            writer.EndArray();
          writer.EndObject();
          writer.Key("dynamicRegistration").Bool(false);
        writer.EndObject();
        writer.Key("hover").BeginObject();
          writer.Key("contentFormat").BeginArray();
            writer.String("markdown");
            writer.String("plaintext");
          writer.EndArray();
        writer.EndObject();
        writer.Key("signatureHelp").BeginObject();
          writer.Key("dynamicRegistration").Bool(false);
          writer.Key("signatureInformation").BeginObject();
            writer.Key("documentationFormat").BeginArray();
              writer.String("markdown");
              writer.String("plaintext");
            writer.EndArray();
            writer.Key("parameterInformation").BeginObject();
              writer.Key("labelOffsetSupport").Bool(true);
            writer.EndObject();
            writer.Key("activeParameterSupport").Bool(true);
          writer.EndObject();
        writer.EndObject();
        writer.Key("definition").BeginObject();
          writer.Key("dynamicRegistration").Bool(false);
          writer.Key("linkSupport").Bool(true);
        writer.EndObject();
        writer.Key("references").BeginObject();
          writer.Key("dynamicRegistration").Bool(false);
        writer.EndObject();
        writer.Key("documentHighlight").BeginObject();
          writer.Key("dynamicRegistration").Bool(false);
        writer.EndObject();
        writer.Key("codeAction").BeginObject();
          writer.Key("dynamicRegistration").Bool(false);
          // CodeActions with their edits, rather than Commands: clangd sends
          // its fixes as edits only then.
          writer.Key("codeActionLiteralSupport").BeginObject();
            writer.Key("codeActionKind").BeginObject();
              writer.Key("valueSet").BeginArray();
                for (const char *kind : {"", "quickfix", "refactor", "refactor.extract", "refactor.inline",
                                         "refactor.rewrite", "source", "source.organizeImports", "source.fixAll"}) {
                  writer.String(kind);
                }
              writer.EndArray();
            writer.EndObject();
          writer.EndObject();
          writer.Key("isPreferredSupport").Bool(true);
        writer.EndObject();
        writer.Key("rename").BeginObject();
          writer.Key("dynamicRegistration").Bool(false);
          writer.Key("prepareSupport").Bool(true);
        writer.EndObject();
        writer.Key("formatting").BeginObject();
          writer.Key("dynamicRegistration").Bool(false);
        writer.EndObject();
        writer.Key("documentSymbol").BeginObject();
          writer.Key("dynamicRegistration").Bool(false);
          writer.Key("hierarchicalDocumentSymbolSupport").Bool(true);
          writer.Key("symbolKind").BeginObject();
            writer.Key("valueSet").BeginArray();
              for (int i = 1; i <= _SYMBOL_KIND_COUNT; i++) {
                writer.Number(i);
              }
            writer.EndArray();
          writer.EndObject();
        writer.EndObject();
        writer.Key("semanticTokens").BeginObject();
          writer.Key("dynamicRegistration").Bool(false);
          writer.Key("requests").BeginObject();
            writer.Key("range").Bool(false);
            writer.Key("full").BeginObject();
              writer.Key("delta").Bool(false);
            writer.EndObject();
          writer.EndObject();
          writer.Key("tokenTypes").BeginArray();
            for (const char *type : {
              "type", "class", "enum", "interface", "struct", "typeParameter",
              "parameter", "variable", "property", "enumMember", "event",
              "function", "method", "macro", "keyword", "modifier", "comment",
              "string", "number", "regexp", "operator", "decorator", "namespace"
            }) {
              writer.String(type);
            }
          writer.EndArray();
          writer.Key("tokenModifiers").BeginArray();
            for (const char *mod : {
              "declaration", "definition", "readonly", "static", "deprecated",
              "abstract", "async", "modification", "documentation", "defaultLibrary"
            }) {
              writer.String(mod);
            }
          writer.EndArray();
          writer.Key("formats").BeginArray();
            writer.String("relative");
          writer.EndArray();
          writer.Key("overlappingTokenSupport").Bool(false);
          writer.Key("multilineTokenSupport").Bool(false);
        writer.EndObject();
        writer.Key("inlayHint").BeginObject();
          writer.Key("dynamicRegistration").Bool(false);
        writer.EndObject();
      writer.EndObject();
      writer.Key("workspace").BeginObject();
        writer.Key("workspaceFolders").Bool(true);
        writer.Key("applyEdit").Bool(true);
        // Text edits only: no creating, renaming or deleting files.
        writer.Key("workspaceEdit").BeginObject();
          writer.Key("documentChanges").Bool(true);
        writer.EndObject();
        writer.Key("executeCommand").BeginObject();
          writer.Key("dynamicRegistration").Bool(false);
        writer.EndObject();
        writer.Key("symbol").BeginObject();
          writer.Key("dynamicRegistration").Bool(false);
          writer.Key("symbolKind").BeginObject();
            writer.Key("valueSet").BeginArray();
              for (int i = 1; i <= _SYMBOL_KIND_COUNT; i++) {
                writer.Number(i);
              }
            writer.EndArray();
          writer.EndObject();
        writer.EndObject();
      writer.EndObject();
    writer.EndObject();
  writer.EndObject();
  
  this->json_rpc.Send(JsonRpcMsg::Kind::REQUEST, "initialize", writer);
  this->json_rpc.Lock();
  this->state = LspState::INIT_SENT;
}


// The server is gone: says why, once, with the last of its stderr (which
// usually says more), and gives up on everything it was sent.
static void _MarkExited(LspClient &client)
{
  JsonRpc &rpc = client.json_rpc;
  int code = rpc.ExitCode();
  std::string name = client.name.empty() ? "the language server" : client.name;
  if (!rpc.shared->is_command_valid) {
    client.status = name + " couldn't be started";
  } else if (code < 0) {
    client.status = name + " was killed (signal " + std::to_string(-code) + ")";
  } else {
    client.status = name + " exited (code " + std::to_string(code) + ")";
  }
  client.state = LspState::EXITED;
  _LSPAt().Error("LSP: %s", client.status.c_str());
  // Its work in progress (indexing...) ended with it.
  client.progress_ended += client.progress.size();
  client.progress.clear();

  std::vector<std::string> lines;
  rpc.shared->TakeStderr(lines);
  constexpr UZ STDERR_TAIL = 20;
  for (UZ i = lines.size() > STDERR_TAIL ? lines.size() - STDERR_TAIL : 0; i < lines.size(); i++) {
    _LSPAt().Error("LSP: %s stderr: %s", name.c_str(), lines[i].c_str());
  }

  // No answer is coming to anything sent. What was held back for the
  // initialize answer (Lock) never will be sent: drop it, and stop holding
  // back what comes after, so it doesn't pile up.
  rpc.ids.clear();
  rpc.pending.clear();
  rpc.is_locked = false;
}

// A dead server's requests: each gets its on_result(nullptr) once, as for an
// error, rather than waiting forever (or for its timeout).
static void _FailRequests(LspClient &client)
{
  if (client.requests.empty()) return;
  // Out of the table first: an on_result may send requests of its own,
  // which fail on the next Update.
  std::unordered_map<UZ, LspPendingRequest> failed = std::move(client.requests);
  client.requests.clear();
  client.json_rpc.ids.clear();
  for (auto &[id, request] : failed) {
    _LSPAt().Info("LSP: %s failed: %s", request.method.c_str(), client.status.c_str());
    request.on_result(nullptr);
  }
}

auto LspClient::Update() -> bool
{
  // Checked before reading: the I/O thread passes on all the server wrote
  // before it marks it exited, so the loop below sees its last answers.
  bool just_exited = this->state != LspState::EXITED && this->json_rpc.HasExited();
  // Whether anything that can change the UI happened this tick (a message was
  // processed — diagnostics, a completion/hover result, etc. — or the server
  // exited). Lets the loop repaint under render-on-demand.
  bool did_work = just_exited;

  JsonRpcMsg rpc_msg;
  while (this->json_rpc.Recv(rpc_msg)) {
    did_work = true;
    _LSPAt().Info("LSP: Received RPC message: %s", rpc_msg.method.c_str());

#if 0
      _LSPAt().Info("LSP: Received message: %s", JsonPrint(rpc_msg.json).value_or("").c_str());
#endif

    if (rpc_msg.kind != JsonRpcMsg::Kind::RESPONSE) {
      HandleMethod(*this, rpc_msg);
      continue;
    }

    if (rpc_msg.error != nullptr) {
      cJSON *msg = cJSON_GetObjectItem(rpc_msg.error, "message");
      _LSPAt().Error("LSP: Received error for %s: %s", rpc_msg.method.c_str(), cJSON_GetStringValue(msg));
    } else if (rpc_msg.method == "initialize") {
      HandleMethod(*this, rpc_msg);
      continue;
    }

    auto it = this->requests.find(rpc_msg.request_id);
    if (it == this->requests.end()) {
      // Cancelled (superseded, or its owner went away), or never ours.
      _LSPAt().Info("LSP: Dropping the answer to request %zu (%s)", rpc_msg.request_id, rpc_msg.method.c_str());
      continue;
    }
    // Out of the table before on_result runs: it may send requests of its own.
    LspPendingRequest request = std::move(it->second);
    this->requests.erase(it);
    if (rpc_msg.timed_out) {
      // So the server can stop working on it; an answer that still comes is dropped.
      JsonWriter writer;
      writer.BeginObject();
        writer.Key("id").Number((double)rpc_msg.request_id);
      writer.EndObject();
      this->json_rpc.Send(JsonRpcMsg::Kind::NOTIFICATION, "$/cancelRequest", writer);
    }

    cJSON *result = rpc_msg.error ? nullptr : rpc_msg.params;
    if (result && !request.uri.empty() && request.check_version) {
      auto version = this->versions.find(request.uri);
      UZ now = version == this->versions.end() ? 0 : version->second;
      if (now != request.version) {
        _LSPAt().Info("LSP: Dropping the answer to %s: asked at version %zu, the document is at %zu",
                      request.method.c_str(), request.version, now);
        result = nullptr;
      }
    }
    if (result) {
      _DocLines lines{*this, {}};
      _PositionsFromServer(result, request.uri, lines);
    }
    request.on_result(result);
  }

  if (just_exited) {
    _MarkExited(*this);
  }
  if (this->state == LspState::EXITED) {
    _FailRequests(*this);
  }
  return did_work;
}

LspClient::~LspClient()
{
}
