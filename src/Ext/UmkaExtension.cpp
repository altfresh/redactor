#include "UmkaExtension.hpp"
#include <algorithm>
#include <cctype>
#include <string_view>
#include <unordered_set>

static const std::unordered_set<std::string_view> UMKA_KEYWORDS = {
  "fn", "var", "const", "type", "struct", "interface", "enum",
  "import", "export", "return", "if", "else", "for", "in",
  "switch", "case", "default", "break", "continue"
};

static const std::unordered_set<std::string_view> UMKA_CONSTANTS = {
  "null", "true", "false"
};

static const std::unordered_set<std::string_view> UMKA_TYPES = {
  "void", "int", "int8", "int16", "int32", "uint", "uint8", "uint16", "uint32",
  "real", "real32", "bool", "char", "str", "fiber"
};

static const std::unordered_set<std::string_view> UMKA_BUILTINS = {
  "make", "new", "len", "cap", "sizeof", "typeptr", "valid", "validkey", "keys",
  "print", "println", "printf", "sprintf", "round", "trunc", "fabs", "sqrt",
  "sin", "cos", "atan", "atan2", "exp", "log", "real", "imag", "str", "repr",
  "exit", "fiberspawn", "fiberfree", "fibercall", "fiberalive"
};

auto UmkaExtension::CreateState(DocumentInfo &/*doc*/) -> std::unique_ptr<ExtensionState>
{
  auto state = std::make_unique<UmkaState>();
  state->dirty = true;
  return state;
}

void UmkaExtension::OnBufferOpen(ExtensionState &state, DocumentInfo &/*doc*/)
{
  static_cast<UmkaState &>(state).dirty = true;
}

void UmkaExtension::OnBufferEdit(ExtensionState &state, DocumentInfo &/*doc*/, const TextEdit &/*edit*/)
{
  static_cast<UmkaState &>(state).dirty = true;
}

auto UmkaExtension::GetHighlights(ExtensionState &state, DocumentInfo &doc) -> const std::vector<TextLine> &
{
  auto &s = static_cast<UmkaState &>(state);
  if (!s.dirty && s.lines.size() == doc.buffer.lines.size()) {
    return s.lines;
  }

  s.dirty = false;
  s.lines.clear();
  s.lines.resize(doc.buffer.lines.size());

  Rgba default_color = doc.hl.GetOr(doc.hl.Map("ui.text"), {0xCCCCCCFF}).color;
  Rgba kw_color      = doc.hl.GetOr(doc.hl.Map("editor.scope.keyword"), {0xCC7832FF}).color;
  Rgba const_color   = doc.hl.GetOr(doc.hl.Map("editor.scope.constant"), {0x6897BBFF}).color;
  Rgba type_color    = doc.hl.GetOr(doc.hl.Map("editor.scope.type"), {0xDA4939FF}).color;
  Rgba fn_color      = doc.hl.GetOr(doc.hl.Map("editor.scope.function"), {0xFFC66DFF}).color;
  Rgba str_color     = doc.hl.GetOr(doc.hl.Map("editor.scope.string"), {0x6A8759FF}).color;
  Rgba num_color     = doc.hl.GetOr(doc.hl.Map("editor.scope.number"), {0x6897BBFF}).color;
  Rgba comment_color = doc.hl.GetOr(doc.hl.Map("editor.scope.comment"), {0x808080FF}).color;
  Rgba op_color      = doc.hl.GetOr(doc.hl.Map("editor.scope.operator"), {0xCC7832FF}).color;

  bool in_block_comment = false;
  bool in_raw_string = false;

  for (size_t line_idx = 0; line_idx < doc.buffer.lines.size(); line_idx++) {
    std::string_view line_str = (!doc.buffer.lines.empty() && !doc.buffer.lines[line_idx].data.empty())
      ? std::string_view(doc.buffer.lines[line_idx].data)
      : std::string_view();
    size_t col = 0;
    size_t len = line_str.size();

    auto add_seg = [&](size_t start_col, size_t end_col, Rgba color) {
      if (start_col < end_col) {
        s.lines[line_idx].segments.push_back(TextSeg{
          .range = {{(int)line_idx, (int)start_col}, {(int)line_idx, (int)end_col}},
          .color = color,
        });
      }
    };

    while (col < len) {
      // 1. Multiline block comment continuation
      if (in_block_comment) {
        size_t end_pos = line_str.find("*/", col);
        if (end_pos != std::string::npos) {
          add_seg(col, end_pos + 2, comment_color);
          col = end_pos + 2;
          in_block_comment = false;
        } else {
          add_seg(col, len, comment_color);
          col = len;
        }
        continue;
      }

      // 2. Multiline raw string continuation (backtick `...`)
      if (in_raw_string) {
        size_t end_pos = line_str.find('`', col);
        if (end_pos != std::string::npos) {
          add_seg(col, end_pos + 1, str_color);
          col = end_pos + 1;
          in_raw_string = false;
        } else {
          add_seg(col, len, str_color);
          col = len;
        }
        continue;
      }

      // Skip whitespace
      if (std::isspace(static_cast<unsigned char>(line_str[col]))) {
        col++;
        continue;
      }

      // 3. Comments
      if (col + 1 < len && line_str[col] == '/' && line_str[col + 1] == '/') {
        add_seg(col, len, comment_color);
        col = len;
        break;
      }
      if (col + 1 < len && line_str[col] == '/' && line_str[col + 1] == '*') {
        size_t end_pos = line_str.find("*/", col + 2);
        if (end_pos != std::string::npos) {
          add_seg(col, end_pos + 2, comment_color);
          col = end_pos + 2;
        } else {
          add_seg(col, len, comment_color);
          col = len;
          in_block_comment = true;
        }
        continue;
      }

      // 4. Strings & Character literals
      if (line_str[col] == '"' || line_str[col] == '\'') {
        char quote = line_str[col];
        size_t start = col;
        col++;
        while (col < len) {
          if (line_str[col] == '\\') {
            col += 2; // skip escape
          } else if (line_str[col] == quote) {
            col++;
            break;
          } else {
            col++;
          }
        }
        add_seg(start, std::min(col, len), str_color);
        continue;
      }

      // 5. Raw strings (backtick)
      if (line_str[col] == '`') {
        size_t start = col;
        col++;
        size_t end_pos = line_str.find('`', col);
        if (end_pos != std::string::npos) {
          add_seg(start, end_pos + 1, str_color);
          col = end_pos + 1;
        } else {
          add_seg(start, len, str_color);
          col = len;
          in_raw_string = true;
        }
        continue;
      }

      // 6. Numbers
      if (std::isdigit(static_cast<unsigned char>(line_str[col])) ||
          (line_str[col] == '.' && col + 1 < len && std::isdigit(static_cast<unsigned char>(line_str[col + 1])))) {
        size_t start = col;
        if (col + 1 < len && line_str[col] == '0' && (line_str[col + 1] == 'x' || line_str[col + 1] == 'X')) {
          col += 2;
          while (col < len && std::isxdigit(static_cast<unsigned char>(line_str[col]))) col++;
        } else if (col + 1 < len && line_str[col] == '0' && (line_str[col + 1] == 'b' || line_str[col + 1] == 'B')) {
          col += 2;
          while (col < len && (line_str[col] == '0' || line_str[col] == '1')) col++;
        } else {
          while (col < len && (std::isdigit(static_cast<unsigned char>(line_str[col])) || line_str[col] == '.' ||
                               line_str[col] == 'e' || line_str[col] == 'E' ||
                               ((line_str[col] == '+' || line_str[col] == '-') && col > 0 &&
                                (line_str[col - 1] == 'e' || line_str[col - 1] == 'E')))) {
            col++;
          }
        }
        add_seg(start, col, num_color);
        continue;
      }

      // 7. Identifiers, Keywords, Types, Builtins
      if (std::isalpha(static_cast<unsigned char>(line_str[col])) || line_str[col] == '_') {
        size_t start = col;
        while (col < len && (std::isalnum(static_cast<unsigned char>(line_str[col])) || line_str[col] == '_')) {
          col++;
        }
        std::string_view word(line_str.data() + start, col - start);

        // Check next non-whitespace char for function call '('
        size_t lookahead = col;
        while (lookahead < len && std::isspace(static_cast<unsigned char>(line_str[lookahead]))) {
          lookahead++;
        }
        bool is_call = (lookahead < len && line_str[lookahead] == '(');

        if (UMKA_KEYWORDS.contains(word)) {
          add_seg(start, col, kw_color);
        } else if (UMKA_CONSTANTS.contains(word)) {
          add_seg(start, col, const_color);
        } else if (UMKA_TYPES.contains(word)) {
          add_seg(start, col, type_color);
        } else if (UMKA_BUILTINS.contains(word)) {
          add_seg(start, col, fn_color);
        } else if (std::isupper(static_cast<unsigned char>(word[0]))) {
          add_seg(start, col, type_color);
        } else if (is_call) {
          add_seg(start, col, fn_color);
        } else {
          add_seg(start, col, default_color);
        }
        continue;
      }

      // 8. Operators and Punctuation
      size_t start = col;
      if (col + 1 < len && (
          (line_str[col] == ':' && line_str[col + 1] == '=') ||
          (line_str[col] == '+' && line_str[col + 1] == '=') ||
          (line_str[col] == '-' && line_str[col + 1] == '=') ||
          (line_str[col] == '*' && line_str[col + 1] == '=') ||
          (line_str[col] == '/' && line_str[col + 1] == '=') ||
          (line_str[col] == '%' && line_str[col + 1] == '=') ||
          (line_str[col] == '=' && line_str[col + 1] == '=') ||
          (line_str[col] == '!' && line_str[col + 1] == '=') ||
          (line_str[col] == '<' && line_str[col + 1] == '=') ||
          (line_str[col] == '>' && line_str[col + 1] == '=') ||
          (line_str[col] == '&' && line_str[col + 1] == '&') ||
          (line_str[col] == '|' && line_str[col + 1] == '|') ||
          (line_str[col] == '.' && line_str[col + 1] == '.'))) {
        col += 2;
        add_seg(start, col, op_color);
      } else if (std::string_view("+-*/%=<>!&|^~").find(line_str[col]) != std::string_view::npos) {
        col++;
        add_seg(start, col, op_color);
      } else {
        col++;
        add_seg(start, col, default_color);
      }
    }
  }

  return s.lines;
}

auto UmkaExtension::GetCompletions(ExtensionState &/*state*/, DocumentInfo &/*doc*/) -> std::vector<std::string>
{
  std::vector<std::string> completions;

  // Add keywords
  for (auto kw : UMKA_KEYWORDS) completions.push_back(std::string(kw));
  // Add constants
  for (auto c : UMKA_CONSTANTS) completions.push_back(std::string(c));
  // Add built-in types
  for (auto t : UMKA_TYPES) completions.push_back(std::string(t));
  // Add built-in functions
  for (auto b : UMKA_BUILTINS) completions.push_back(std::string(b));

  std::sort(completions.begin(), completions.end());
  return completions;
}
