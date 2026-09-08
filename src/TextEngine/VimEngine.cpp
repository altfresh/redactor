#include "TextEngine/VimEngine.hpp"
#include "TextEngine/Editor.hpp"
#include "TextEngine/Buffer.hpp"
#include "SDL3/SDL_clipboard.h"
#include "SDL3/SDL_keycode.h"
#include <cctype>
#include <algorithm>
#include <optional>

namespace VimEngine {

static bool IsWordChar(char c) {
  return std::isalnum((unsigned char)c) || c == '_';
}

static bool IsPunctChar(char c) {
  return !std::isspace((unsigned char)c) && !IsWordChar(c);
}

static std::string ToLowerStr(std::string_view s) {
  std::string res(s);
  for (char &c : res) c = (char)std::tolower((unsigned char)c);
  return res;
}

int FirstNonBlankCol(const Buffer &buf, int line) {
  if (line < 0 || line >= (int)buf.lines.size()) return 0;
  const char *data = buf.lines[line].data.c_str();
  int len = (int)buf.lines[line].data.size();
  for (int i = 0; i < len; i++) {
    if (!std::isspace((unsigned char)data[i])) return i;
  }
  return 0;
}

BufferCurs MotionNextWord(const Buffer &buf, BufferCurs cur, int count) {
  for (int c = 0; c < count; c++) {
    int line = cur.line;
    int col = cur.column;
    int line_len = (int)buf.LineLength(line);

    if (line >= (int)buf.lines.size()) break;

    const char *data = buf.lines[line].data.c_str();
    if (col < line_len) {
      char ch = data[col];
      if (IsWordChar(ch)) {
        while (col < line_len && IsWordChar(data[col])) col++;
      } else if (IsPunctChar(ch)) {
        while (col < line_len && IsPunctChar(data[col])) col++;
      }
      while (col < line_len && std::isspace((unsigned char)data[col])) col++;
    }

    if (col >= line_len) {
      if (line + 1 < (int)buf.lines.size()) {
        line++;
        col = FirstNonBlankCol(buf, line);
      } else {
        col = line_len;
      }
    }

    cur = { line, col };
  }
  return cur;
}

BufferCurs MotionPrevWord(const Buffer &buf, BufferCurs cur, int count) {
  for (int c = 0; c < count; c++) {
    int line = cur.line;
    int col = cur.column;

    if (col <= 0) {
      if (line > 0) {
        line--;
        col = (int)buf.LineLength(line);
      } else {
        break;
      }
    }

    const char *data = buf.lines[line].data.c_str();
    while (col > 0 && (col > (int)buf.LineLength(line) || std::isspace((unsigned char)data[col - 1]))) {
      col--;
    }

    if (col > 0) {
      char ch = data[col - 1];
      if (IsWordChar(ch)) {
        while (col > 0 && IsWordChar(data[col - 1])) col--;
      } else if (IsPunctChar(ch)) {
        while (col > 0 && IsPunctChar(data[col - 1])) col--;
      }
    }

    cur = { line, col };
  }
  return cur;
}

BufferCurs MotionEndWord(const Buffer &buf, BufferCurs cur, int count) {
  for (int c = 0; c < count; c++) {
    int line = cur.line;
    int col = cur.column;
    int line_len = (int)buf.LineLength(line);

    if (col + 1 < line_len) {
      col++;
    } else {
      if (line + 1 < (int)buf.lines.size()) {
        line++;
        col = 0;
        line_len = (int)buf.LineLength(line);
      } else {
        break;
      }
    }

    const char *data = buf.lines[line].data.c_str();
    while (col < line_len && std::isspace((unsigned char)data[col])) {
      col++;
    }

    if (col < line_len) {
      char ch = data[col];
      if (IsWordChar(ch)) {
        while (col + 1 < line_len && IsWordChar(data[col + 1])) col++;
      } else if (IsPunctChar(ch)) {
        while (col + 1 < line_len && IsPunctChar(data[col + 1])) col++;
      }
    }

    cur = { line, col };
  }
  return cur;
}

int FindCharOnLine(const Buffer &buf, BufferCurs cur, char target, bool forward, bool till) {
  if (cur.line < 0 || cur.line >= (int)buf.lines.size()) return -1;
  const char *data = buf.lines[cur.line].data.c_str();
  int len = (int)buf.lines[cur.line].data.size();

  if (forward) {
    for (int i = cur.column + 1; i < len; i++) {
      if (data[i] == target) {
        return till ? (i - 1) : i;
      }
    }
  } else {
    for (int i = cur.column - 1; i >= 0; i--) {
      if (data[i] == target) {
        return till ? (i + 1) : i;
      }
    }
  }
  return -1;
}

std::optional<BufferRange> FindTextObject(const Buffer &buf, BufferCurs cur, char modifier, char obj) {
  if (cur.line < 0 || cur.line >= (int)buf.lines.size()) return std::nullopt;
  int line = cur.line;
  int len = (int)buf.LineLength(line);
  if (len == 0 && obj != '(' && obj != ')' && obj != '{' && obj != '}' && obj != '[' && obj != ']') {
    return std::nullopt;
  }

  // 1. Word objects ('w', 'W')
  if (obj == 'w' || obj == 'W') {
    if (len == 0) return std::nullopt;
    int col = std::clamp(cur.column, 0, len - 1);
    const char *data = buf.lines[line].data.c_str();
    int start_col = col;
    int end_col = col + 1;

    if (obj == 'w') {
      if (IsWordChar(data[col])) {
        while (start_col > 0 && IsWordChar(data[start_col - 1])) start_col--;
        while (end_col < len && IsWordChar(data[end_col])) end_col++;
      } else if (IsPunctChar(data[col])) {
        while (start_col > 0 && IsPunctChar(data[start_col - 1])) start_col--;
        while (end_col < len && IsPunctChar(data[end_col])) end_col++;
      } else {
        while (start_col > 0 && std::isspace((unsigned char)data[start_col - 1])) start_col--;
        while (end_col < len && std::isspace((unsigned char)data[end_col])) end_col++;
      }
    } else { // 'W'
      if (!std::isspace((unsigned char)data[col])) {
        while (start_col > 0 && !std::isspace((unsigned char)data[start_col - 1])) start_col--;
        while (end_col < len && !std::isspace((unsigned char)data[end_col])) end_col++;
      } else {
        while (start_col > 0 && std::isspace((unsigned char)data[start_col - 1])) start_col--;
        while (end_col < len && std::isspace((unsigned char)data[end_col])) end_col++;
      }
    }

    if (modifier == 'a') {
      int trailing = end_col;
      while (trailing < len && std::isspace((unsigned char)data[trailing])) trailing++;
      if (trailing > end_col) {
        end_col = trailing;
      } else {
        while (start_col > 0 && std::isspace((unsigned char)data[start_col - 1])) start_col--;
      }
    }
    return BufferRange{ { line, start_col }, { line, end_col } };
  }

  // 2. Quote objects ('"', '\'', '`')
  if (obj == '"' || obj == '\'' || obj == '`') {
    if (len == 0) return std::nullopt;
    const char *data = buf.lines[line].data.c_str();
    std::vector<int> quotes;
    for (int i = 0; i < len; i++) {
      if (data[i] == obj && (i == 0 || data[i - 1] != '\\')) {
        quotes.push_back(i);
      }
    }
    if (quotes.size() < 2) return std::nullopt;

    int open_idx = -1;
    int close_idx = -1;
    for (size_t i = 0; i + 1 < quotes.size(); i += 2) {
      int q1 = quotes[i];
      int q2 = quotes[i + 1];
      if (cur.column >= q1 && cur.column <= q2) {
        open_idx = q1;
        close_idx = q2;
        break;
      }
      if (cur.column < q1 && open_idx == -1) {
        open_idx = q1;
        close_idx = q2;
        break;
      }
    }
    if (open_idx == -1 || close_idx == -1) return std::nullopt;

    if (modifier == 'i') {
      return BufferRange{ { line, open_idx + 1 }, { line, close_idx } };
    } else {
      int end_c = close_idx + 1;
      if (end_c < len && data[end_c] == ' ') end_c++;
      return BufferRange{ { line, open_idx }, { line, end_c } };
    }
  }

  // 3. Brackets / Blocks ('(', ')', 'b', '{', '}', 'B', '[', ']', '<', '>')
  char open_ch = 0, close_ch = 0;
  if (obj == '(' || obj == ')' || obj == 'b') { open_ch = '('; close_ch = ')'; }
  else if (obj == '{' || obj == '}' || obj == 'B') { open_ch = '{'; close_ch = '}'; }
  else if (obj == '[' || obj == ']') { open_ch = '['; close_ch = ']'; }
  else if (obj == '<' || obj == '>') { open_ch = '<'; close_ch = '>'; }
  if (!open_ch) return std::nullopt;

  int depth = 0;
  std::optional<BufferCurs> open_curs;
  int start_l = cur.line;
  int start_c = cur.column;

  for (int l = start_l; l >= 0; l--) {
    const char *data = buf.lines[l].data.c_str();
    int line_sz = (int)buf.lines[l].data.size();
    int c = (l == start_l) ? std::min(start_c, line_sz - 1) : line_sz - 1;
    for (; c >= 0; c--) {
      if (data[c] == close_ch && !(l == start_l && c == start_c)) depth++;
      else if (data[c] == open_ch) {
        if (depth == 0) {
          open_curs = BufferCurs{ l, c };
          break;
        }
        depth--;
      }
    }
    if (open_curs) break;
  }
  if (!open_curs) return std::nullopt;

  depth = 0;
  std::optional<BufferCurs> close_curs;
  for (int l = open_curs->line; l < (int)buf.lines.size(); l++) {
    const char *data = buf.lines[l].data.c_str();
    int line_sz = (int)buf.lines[l].data.size();
    int c = (l == open_curs->line) ? open_curs->column : 0;
    for (; c < line_sz; c++) {
      if (data[c] == open_ch) depth++;
      else if (data[c] == close_ch) {
        depth--;
        if (depth == 0) {
          close_curs = BufferCurs{ l, c };
          break;
        }
      }
    }
    if (close_curs) break;
  }
  if (!close_curs) return std::nullopt;

  if (modifier == 'i') {
    BufferCurs inner_start = *open_curs;
    inner_start.column++;
    return BufferRange{ inner_start, *close_curs };
  } else {
    BufferCurs outer_end = *close_curs;
    outer_end.column++;
    return BufferRange{ *open_curs, outer_end };
  }
}

std::optional<BufferCurs> FindMatchingBracket(const Buffer &buf, BufferCurs cur) {
  if (cur.line < 0 || cur.line >= (int)buf.lines.size()) return std::nullopt;
  const auto &line = buf.lines[cur.line];
  if (line.data.size() == 0) return std::nullopt;

  int check_col = -1;
  char ch = 0;
  int len = (int)line.data.size();

  if (cur.column < len) {
    char c = line.data[cur.column];
    if (c == '(' || c == ')' || c == '[' || c == ']' || c == '{' || c == '}') {
      check_col = cur.column;
      ch = c;
    }
  }
  if (check_col == -1) {
    for (int c = cur.column; c < len; c++) {
      char ch_c = line.data[c];
      if (ch_c == '(' || ch_c == ')' || ch_c == '[' || ch_c == ']' || ch_c == '{' || ch_c == '}') {
        check_col = c;
        ch = ch_c;
        break;
      }
    }
  }
  if (check_col == -1) return std::nullopt;

  bool forward = (ch == '(' || ch == '[' || ch == '{');
  char open_ch = ch;
  char close_ch = (ch == '(') ? ')' : (ch == ')') ? '(' :
                  (ch == '[') ? ']' : (ch == ']') ? '[' :
                  (ch == '{') ? '}' : '{';

  int depth = 0;
  if (forward) {
    for (int l = cur.line; l < (int)buf.lines.size(); l++) {
      const auto &cur_line = buf.lines[l];
      int start_c = (l == cur.line) ? check_col : 0;
      for (int c = start_c; c < (int)cur_line.data.size(); c++) {
        char k = cur_line.data[c];
        if (k == open_ch) depth++;
        else if (k == close_ch) {
          depth--;
          if (depth == 0) return BufferCurs{ l, c };
        }
      }
    }
  } else {
    for (int l = cur.line; l >= 0; l--) {
      const auto &cur_line = buf.lines[l];
      int start_c = (l == cur.line) ? check_col : (int)cur_line.data.size() - 1;
      for (int c = start_c; c >= 0; c--) {
        char k = cur_line.data[c];
        if (k == open_ch) depth++;
        else if (k == close_ch) {
          depth--;
          if (depth == 0) return BufferCurs{ l, c };
        }
      }
    }
  }
  return std::nullopt;
}

std::optional<BufferCurs> FindNextMatch(const Buffer &buf, BufferCurs cur, const std::string &query, bool forward) {
  if (query.empty() || buf.lines.size() == 0) return std::nullopt;
  std::string lquery = ToLowerStr(query);
  int total_lines = (int)buf.lines.size();

  if (forward) {
    for (int l = cur.line; l < total_lines; l++) {
      std::string line_str(buf.lines[l].data, buf.lines[l].data.size());
      std::string lline = ToLowerStr(line_str);
      size_t start_col = (l == cur.line) ? (cur.column + 1) : 0;
      if (start_col < lline.size()) {
        size_t pos = lline.find(lquery, start_col);
        if (pos != std::string::npos) return BufferCurs{ l, (int)pos };
      }
    }
    for (int l = 0; l <= cur.line; l++) {
      std::string line_str(buf.lines[l].data, buf.lines[l].data.size());
      std::string lline = ToLowerStr(line_str);
      size_t pos = lline.find(lquery, 0);
      if (pos != std::string::npos && (l < cur.line || pos <= (size_t)cur.column)) {
        return BufferCurs{ l, (int)pos };
      }
    }
  } else {
    for (int l = cur.line; l >= 0; l--) {
      std::string line_str(buf.lines[l].data, buf.lines[l].data.size());
      std::string lline = ToLowerStr(line_str);
      int max_col = (l == cur.line) ? (cur.column - 1) : (int)lline.size() - 1;
      if (max_col >= 0) {
        size_t pos = lline.rfind(lquery, max_col);
        if (pos != std::string::npos) return BufferCurs{ l, (int)pos };
      }
    }
    for (int l = total_lines - 1; l >= cur.line; l--) {
      std::string line_str(buf.lines[l].data, buf.lines[l].data.size());
      std::string lline = ToLowerStr(line_str);
      int max_col = (l == cur.line) ? (int)lline.size() - 1 : (int)lline.size() - 1;
      if (max_col >= 0) {
        size_t pos = lline.rfind(lquery, max_col);
        if (pos != std::string::npos && (l > cur.line || pos >= (size_t)cur.column)) {
          return BufferCurs{ l, (int)pos };
        }
      }
    }
  }
  return std::nullopt;
}

static void DeleteRange(Editor &editor, BufferRange range, bool linewise) {
  BufferRange norm = editor.buffer.NormalizeRange(range);
  std::string yanked = editor.buffer.GetRange(norm);
  editor.vim_state.yank_buffer = yanked;
  editor.vim_state.yank_linewise = linewise;
  SDL_SetClipboardText(yanked.c_str());

  editor.cursor_a = norm.from;
  editor.cursor_b = norm.to;
  editor.Remove();
  editor.cursor_b = editor.cursor_a;
}

static void IndentLine(Editor &editor, int line, bool indent) {
  if (line < 0 || line >= (int)editor.buffer.lines.size()) return;
  std::string indent_str = (editor.doc_info.indent_style == DocIndentStyle::SPACES)
    ? std::string(editor.doc_info.indent_size, ' ')
    : "\t";

  if (indent) {
    editor.cursor_a = { line, 0 };
    editor.cursor_b = editor.cursor_a;
    editor.Insert(indent_str);
  } else {
    const char *data = editor.buffer.lines[line].data.c_str();
    int len = (int)editor.buffer.lines[line].data.size();
    int spaces_to_remove = 0;
    if (len > 0 && data[0] == '\t') {
      spaces_to_remove = 1;
    } else {
      while (spaces_to_remove < (int)indent_str.size() && spaces_to_remove < len && data[spaces_to_remove] == ' ') {
        spaces_to_remove++;
      }
    }
    if (spaces_to_remove > 0) {
      editor.cursor_a = { line, 0 };
      editor.cursor_b = { line, spaces_to_remove };
      editor.Remove();
    }
  }
}

static void SearchJump(Editor &editor, bool forward) {
  auto &state = editor.vim_state;
  if (state.search_query.empty()) return;

  auto match = FindNextMatch(editor.buffer, editor.cursor_a, state.search_query, forward);
  if (match) {
    editor.cursor_a = *match;
    editor.cursor_b = editor.cursor_a;
    editor.CenterScrollToCursor();
  }
}

static void ExecuteCommand(Editor &editor, const std::string &cmd) {
  if (cmd.empty()) return;

  if (cmd == "w" || cmd == "write") {
    editor.Save();
  } else if (cmd == "q" || cmd == "quit") {
    editor.close_requested = true;
  } else if (cmd == "wq" || cmd == "x") {
    editor.Save();
    editor.close_requested = true;
  } else if (cmd == "sp" || cmd == "split") {
    editor.split_requested = 1;
  } else if (cmd == "vsp" || cmd == "vsplit") {
    editor.split_requested = 2;
  } else if (cmd.rfind("e ", 0) == 0 || cmd.rfind("edit ", 0) == 0) {
    size_t space_pos = cmd.find(' ');
    std::string path = cmd.substr(space_pos + 1);
    while (!path.empty() && path.front() == ' ') path.erase(0, 1);
    while (!path.empty() && path.back() == ' ') path.pop_back();
    if (!path.empty()) {
      editor.open_file_requested = path;
    }
  } else if (cmd == "noh" || cmd == "nohlsearch") {
    editor.vim_state.search_query.clear();
  } else if (!cmd.empty() && std::all_of(cmd.begin(), cmd.end(), ::isdigit)) {
    int line_num = std::stoi(cmd) - 1;
    line_num = std::clamp(line_num, 0, (int)editor.buffer.lines.size() - 1);
    editor.cursor_a = { line_num, FirstNonBlankCol(editor.buffer, line_num) };
    editor.cursor_b = editor.cursor_a;
    editor.CenterScrollToCursor();
  }
}

static void ExecuteDotRepeat(Editor &editor) {
  auto &state = editor.vim_state;
  int count = state.last_count > 0 ? state.last_count : 1;

  switch (state.last_op) {
  case VimState::LastOpKind::DELETE_CHAR: {
    int line = editor.cursor_a.line;
    int col = editor.cursor_a.column;
    int len = (int)editor.buffer.LineLength(line);
    if (col < len) {
      int end_col = std::min(col + count, len);
      DeleteRange(editor, { { line, col }, { line, end_col } }, false);
    }
    break;
  }
  case VimState::LastOpKind::DELETE_LINE: {
    int start_l = editor.cursor_a.line;
    int end_l = std::min(start_l + count - 1, (int)editor.buffer.lines.size() - 1);
    BufferRange range = { { start_l, 0 }, { end_l, (int)editor.buffer.LineLength(end_l) } };
    if (end_l + 1 < (int)editor.buffer.lines.size()) {
      range.to = { end_l + 1, 0 };
    }
    DeleteRange(editor, range, true);
    editor.cursor_a.column = FirstNonBlankCol(editor.buffer, editor.cursor_a.line);
    editor.cursor_b = editor.cursor_a;
    break;
  }
  case VimState::LastOpKind::DELETE_WORD: {
    BufferCurs next = MotionNextWord(editor.buffer, editor.cursor_a, count);
    DeleteRange(editor, { editor.cursor_a, next }, false);
    break;
  }
  case VimState::LastOpKind::DELETE_TO_END: {
    BufferCurs end_c = { editor.cursor_a.line, (int)editor.buffer.LineLength(editor.cursor_a.line) };
    DeleteRange(editor, { editor.cursor_a, end_c }, false);
    break;
  }
  case VimState::LastOpKind::DELETE_RANGE: {
    auto obj_range = FindTextObject(editor.buffer, editor.cursor_a, state.last_modifier, state.last_target_char);
    if (obj_range) {
      DeleteRange(editor, *obj_range, false);
    }
    break;
  }
  case VimState::LastOpKind::CHANGE_WORD: {
    BufferCurs end_w = MotionEndWord(editor.buffer, editor.cursor_a, count);
    end_w.column = std::min(end_w.column + 1, (int)editor.buffer.LineLength(end_w.line));
    DeleteRange(editor, { editor.cursor_a, end_w }, false);
    if (!state.last_insert_text.empty()) {
      editor.Insert(state.last_insert_text);
    }
    break;
  }
  case VimState::LastOpKind::CHANGE_LINE: {
    int line = editor.cursor_a.line;
    BufferRange range = { { line, 0 }, { line, (int)editor.buffer.LineLength(line) } };
    DeleteRange(editor, range, false);
    if (!state.last_insert_text.empty()) {
      editor.Insert(state.last_insert_text);
    }
    break;
  }
  case VimState::LastOpKind::CHANGE_TO_END: {
    BufferCurs end_c = { editor.cursor_a.line, (int)editor.buffer.LineLength(editor.cursor_a.line) };
    DeleteRange(editor, { editor.cursor_a, end_c }, false);
    if (!state.last_insert_text.empty()) {
      editor.Insert(state.last_insert_text);
    }
    break;
  }
  case VimState::LastOpKind::CHANGE_RANGE: {
    auto obj_range = FindTextObject(editor.buffer, editor.cursor_a, state.last_modifier, state.last_target_char);
    if (obj_range) {
      DeleteRange(editor, *obj_range, false);
      if (!state.last_insert_text.empty()) {
        editor.Insert(state.last_insert_text);
      }
    }
    break;
  }
  case VimState::LastOpKind::SUBSTITUTE: {
    int line = editor.cursor_a.line;
    int col = editor.cursor_a.column;
    int len = (int)editor.buffer.LineLength(line);
    if (col < len) {
      int end_col = std::min(col + count, len);
      DeleteRange(editor, { { line, col }, { line, end_col } }, false);
      if (!state.last_insert_text.empty()) {
        editor.Insert(state.last_insert_text);
      }
    }
    break;
  }
  case VimState::LastOpKind::TOGGLE_CASE: {
    int line = editor.cursor_a.line;
    int col = editor.cursor_a.column;
    int len = (int)editor.buffer.LineLength(line);
    for (int i = 0; i < count && col < len; i++) {
      char ch = editor.buffer.lines[line].data[col];
      char toggled = std::isupper((unsigned char)ch) ? (char)std::tolower((unsigned char)ch)
                   : std::islower((unsigned char)ch) ? (char)std::toupper((unsigned char)ch)
                   : ch;
      editor.cursor_b = { line, col + 1 };
      editor.Insert(std::string(1, toggled));
      col++;
    }
    editor.cursor_a = { line, std::min(col, len - 1) };
    editor.cursor_b = editor.cursor_a;
    break;
  }
  case VimState::LastOpKind::JOIN: {
    int line = editor.cursor_a.line;
    if (line + 1 < (int)editor.buffer.lines.size()) {
      int len = (int)editor.buffer.LineLength(line);
      int next_first = FirstNonBlankCol(editor.buffer, line + 1);
      BufferRange join_range = { { line, len }, { line + 1, next_first } };
      editor.cursor_a = join_range.from;
      editor.cursor_b = join_range.to;
      editor.Insert(" ");
    }
    break;
  }
  case VimState::LastOpKind::INDENT: {
    for (int i = 0; i < count; i++) {
      IndentLine(editor, editor.cursor_a.line + i, true);
    }
    break;
  }
  case VimState::LastOpKind::DEDENT: {
    for (int i = 0; i < count; i++) {
      IndentLine(editor, editor.cursor_a.line + i, false);
    }
    break;
  }
  case VimState::LastOpKind::PUT_AFTER: {
    if (!state.yank_buffer.empty()) {
      if (state.yank_linewise) {
        int line = editor.cursor_a.line;
        editor.cursor_a = { line, (int)editor.buffer.LineLength(line) };
        editor.cursor_b = editor.cursor_a;
        editor.Insert("\n" + state.yank_buffer);
        editor.cursor_a = { line + 1, FirstNonBlankCol(editor.buffer, line + 1) };
        editor.cursor_b = editor.cursor_a;
      } else {
        if (editor.cursor_a.column < (int)editor.buffer.LineLength(editor.cursor_a.line)) {
          editor.cursor_a.column++;
        }
        editor.cursor_b = editor.cursor_a;
        editor.Insert(state.yank_buffer);
      }
    }
    break;
  }
  case VimState::LastOpKind::PUT_BEFORE: {
    if (!state.yank_buffer.empty()) {
      if (state.yank_linewise) {
        int line = editor.cursor_a.line;
        editor.cursor_a = { line, 0 };
        editor.cursor_b = editor.cursor_a;
        editor.Insert(state.yank_buffer + "\n");
        editor.cursor_a = { line, FirstNonBlankCol(editor.buffer, line) };
        editor.cursor_b = editor.cursor_a;
      } else {
        editor.cursor_b = editor.cursor_a;
        editor.Insert(state.yank_buffer);
      }
    }
    break;
  }
  case VimState::LastOpKind::REPLACE_CHAR: {
    int line = editor.cursor_a.line;
    int col = editor.cursor_a.column;
    if (line < (int)editor.buffer.lines.size() && col < (int)editor.buffer.LineLength(line)) {
      editor.cursor_b = { line, col + 1 };
      editor.Insert(std::string(1, state.last_replace_char));
      editor.cursor_a = { line, col };
      editor.cursor_b = editor.cursor_a;
    }
    break;
  }
  default:
    break;
  }
}

bool Event(Editor &editor, SDL_Event &event, ResourcePack &res) {
  auto &state = editor.vim_state;

  if (state.recording_macro) {
    bool is_stop = false;
    if (event.type == SDL_EVENT_TEXT_INPUT && state.mode == VimMode::NORMAL && state.pending_op == 0) {
      if (event.text.text && event.text.text[0] == 'q') {
        is_stop = true;
      }
    }
    if (!is_stop && (event.type == SDL_EVENT_TEXT_INPUT || event.type == SDL_EVENT_KEY_DOWN)) {
      VimState::MacroEvent mev;
      mev.type = event.type;
      if (event.type == SDL_EVENT_TEXT_INPUT) {
        mev.is_text = true;
        if (event.text.text) mev.text = event.text.text;
      } else {
        mev.is_text = false;
        mev.key = event.key.key;
        mev.mod = (SDL_Keymod)event.key.mod;
      }
      state.current_macro.push_back(mev);
    }
  }


  // Global Escape handling
  if (event.type == SDL_EVENT_KEY_DOWN && (event.key.key == SDLK_ESCAPE || (event.key.key == SDLK_LEFTBRACKET && (event.key.mod & SDL_KMOD_CTRL)))) {
    if (state.mode == VimMode::INSERT) {
      state.mode = VimMode::NORMAL;
      if (editor.cursor_a.column > 0) {
        editor.cursor_a.column--;
      }
      editor.cursor_b = editor.cursor_a;
    } else if (state.mode == VimMode::VISUAL || state.mode == VimMode::VISUAL_LINE) {
      state.mode = VimMode::NORMAL;
      editor.cursor_b = editor.cursor_a;
    } else if (state.mode == VimMode::COMMAND) {
      state.mode = VimMode::NORMAL;
      state.command_buffer.clear();
    }
    state.ResetPending();
    return true;
  }

  // 1. COMMAND MODE
  if (state.mode == VimMode::COMMAND) {
    if (event.type == SDL_EVENT_TEXT_INPUT) {
      state.command_buffer += event.text.text;
      return true;
    }
    if (event.type == SDL_EVENT_KEY_DOWN) {
      if (event.key.key == SDLK_BACKSPACE) {
        if (state.command_buffer.empty()) {
          state.mode = VimMode::NORMAL;
        } else {
          state.command_buffer.pop_back();
        }
        return true;
      }
      if (event.key.key == SDLK_RETURN || event.key.key == SDLK_KP_ENTER) {
        if (state.command_prefix == ':') {
          ExecuteCommand(editor, state.command_buffer);
        } else if (state.command_prefix == '/' || state.command_prefix == '?') {
          if (!state.command_buffer.empty()) {
            state.search_query = state.command_buffer;
          }
          SearchJump(editor, state.search_forward);
        }
        state.command_buffer.clear();
        state.mode = VimMode::NORMAL;
        return true;
      }
    }
    return true;
  }

  // 2. INSERT MODE
  if (state.mode == VimMode::INSERT) {
    if (event.type == SDL_EVENT_TEXT_INPUT) {
      state.last_insert_text += event.text.text;
    }
    return false;
  }

  // 3. VISUAL / VISUAL_LINE MODES
  if (state.mode == VimMode::VISUAL || state.mode == VimMode::VISUAL_LINE) {
    if (event.type == SDL_EVENT_TEXT_INPUT) {
      char c = event.text.text[0];

      // Text objects inside visual mode (e.g. viw, va", vi(, etc.)
      if (state.pending_modifier != 0) {
        char mod = state.pending_modifier;
        state.pending_modifier = 0;
        auto obj_range = FindTextObject(editor.buffer, editor.cursor_a, mod, c);
        if (obj_range) {
          state.visual_anchor = obj_range->from;
          editor.cursor_a = obj_range->to;
          editor.cursor_b = obj_range->from;
          return true;
        }
      }

      if (c == 'i' || c == 'a') {
        state.pending_modifier = c;
        return true;
      }

      if (c == '%') {
        auto match = FindMatchingBracket(editor.buffer, editor.cursor_a);
        if (match) {
          editor.cursor_a = *match;
          editor.CenterScrollToCursor();
          return true;
        }
      }
    }

    if (event.type == SDL_EVENT_KEY_DOWN) {
      int count = state.GetCount();

      if (event.key.key == SDLK_H || event.key.key == SDLK_LEFT) {
        editor.cursor_a = editor.buffer.MoveCursor(editor.cursor_a, -count, 0);
      } else if (event.key.key == SDLK_L || event.key.key == SDLK_RIGHT) {
        editor.cursor_a = editor.buffer.MoveCursor(editor.cursor_a, count, 0);
      } else if (event.key.key == SDLK_J || event.key.key == SDLK_DOWN) {
        editor.cursor_a = editor.buffer.MoveCursor(editor.cursor_a, 0, count);
      } else if (event.key.key == SDLK_K || event.key.key == SDLK_UP) {
        editor.cursor_a = editor.buffer.MoveCursor(editor.cursor_a, 0, -count);
      } else if (event.key.key == SDLK_0) {
        editor.cursor_a.column = 0;
      } else if (event.key.key == SDLK_DOLLAR || (event.key.key == SDLK_4 && (event.key.mod & SDL_KMOD_SHIFT))) {
        editor.cursor_a.column = (int)editor.buffer.LineLength(editor.cursor_a.line);
      } else if (event.key.key == SDLK_W) {
        editor.cursor_a = MotionNextWord(editor.buffer, editor.cursor_a, count);
      } else if (event.key.key == SDLK_B) {
        editor.cursor_a = MotionPrevWord(editor.buffer, editor.cursor_a, count);
      } else if (event.key.key == SDLK_E) {
        editor.cursor_a = MotionEndWord(editor.buffer, editor.cursor_a, count);
      } else if (event.key.key == SDLK_D || event.key.key == SDLK_X) {
        BufferRange sel = { state.visual_anchor, editor.cursor_a };
        if (state.mode == VimMode::VISUAL_LINE) {
          int min_l = std::min(sel.from.line, sel.to.line);
          int max_l = std::max(sel.from.line, sel.to.line);
          sel = { { min_l, 0 }, { max_l, (int)editor.buffer.LineLength(max_l) } };
          if (max_l + 1 < (int)editor.buffer.lines.size()) {
            sel.to = { max_l + 1, 0 };
          }
          DeleteRange(editor, sel, true);
        } else {
          DeleteRange(editor, sel, false);
        }
        state.mode = VimMode::NORMAL;
        return true;
      } else if (event.key.key == SDLK_C) {
        BufferRange sel = { state.visual_anchor, editor.cursor_a };
        if (state.mode == VimMode::VISUAL_LINE) {
          int min_l = std::min(sel.from.line, sel.to.line);
          int max_l = std::max(sel.from.line, sel.to.line);
          sel = { { min_l, 0 }, { max_l, (int)editor.buffer.LineLength(max_l) } };
          DeleteRange(editor, sel, true);
        } else {
          DeleteRange(editor, sel, false);
        }
        state.last_insert_text.clear();
        state.mode = VimMode::INSERT;
        return true;
      } else if (event.key.key == SDLK_Y) {
        BufferRange sel = { state.visual_anchor, editor.cursor_a };
        BufferRange norm = editor.buffer.NormalizeRange(sel);
        std::string yanked = editor.buffer.GetRange(norm);
        state.yank_buffer = yanked;
        state.yank_linewise = (state.mode == VimMode::VISUAL_LINE);
        SDL_SetClipboardText(yanked.c_str());
        state.mode = VimMode::NORMAL;
        editor.cursor_b = editor.cursor_a;
        return true;
      } else if (event.key.key == SDLK_GREATER || (event.key.key == SDLK_PERIOD && (event.key.mod & SDL_KMOD_SHIFT))) {
        int min_l = std::min(state.visual_anchor.line, editor.cursor_a.line);
        int max_l = std::max(state.visual_anchor.line, editor.cursor_a.line);
        for (int l = min_l; l <= max_l; l++) {
          IndentLine(editor, l, true);
        }
        state.mode = VimMode::NORMAL;
        editor.cursor_b = editor.cursor_a;
        return true;
      } else if (event.key.key == SDLK_LESS || (event.key.key == SDLK_COMMA && (event.key.mod & SDL_KMOD_SHIFT))) {
        int min_l = std::min(state.visual_anchor.line, editor.cursor_a.line);
        int max_l = std::max(state.visual_anchor.line, editor.cursor_a.line);
        for (int l = min_l; l <= max_l; l++) {
          IndentLine(editor, l, false);
        }
        state.mode = VimMode::NORMAL;
        editor.cursor_b = editor.cursor_a;
        return true;
      }

      if (state.mode == VimMode::VISUAL_LINE) {
        int min_l = std::min(state.visual_anchor.line, editor.cursor_a.line);
        int max_l = std::max(state.visual_anchor.line, editor.cursor_a.line);
        editor.cursor_b = { min_l, 0 };
        editor.cursor_a = { max_l, (int)editor.buffer.LineLength(max_l) };
      } else {
        editor.cursor_b = state.visual_anchor;
      }
      return true;
    }
    return true;
  }

  // 4. NORMAL MODE
  if (state.mode == VimMode::NORMAL) {
    if (event.type == SDL_EVENT_TEXT_INPUT) {
      char c = event.text.text[0];

            if (state.pending_op == 'q') {
        state.pending_op = 0;
        state.recording_macro = true;
        state.macro_register = c;
        state.current_macro.clear();
        return true;
      }
      if (c == 'q' && state.pending_op == 0) {
        if (state.recording_macro) {
           state.recording_macro = false;
           state.macros[state.macro_register] = state.current_macro;
           return true;
        } else {
           state.pending_op = 'q';
           return true;
        }
      }
      
      if (state.pending_op == '@') {
        state.pending_op = 0;
        if (state.macros.count(c)) {
           auto macro = state.macros[c];
           bool was_recording = state.recording_macro;
           state.recording_macro = false;
           int count = state.GetCount();
           for (int i = 0; i < count; i++) {
             for (auto &ev : macro) {
                SDL_Event copy = {};
                copy.type = ev.type;
                if (ev.is_text) {
                   copy.text.text = ev.text.c_str();
                } else {
                   copy.key.key = ev.key;
                   copy.key.mod = ev.mod;
                }
                VimEngine::Event(editor, copy, res);
             }
           }
           state.recording_macro = was_recording;
        }
        return true;
      }
      if (c == '@' && state.pending_op == 0) {
        state.pending_op = '@';
        return true;
      }

      // Replace single char handler (r<char>)
      if (state.pending_op == 'r') {
        state.pending_op = 0;
        state.last_op = VimState::LastOpKind::REPLACE_CHAR;
        state.last_replace_char = c;
        int line = editor.cursor_a.line;
        int col = editor.cursor_a.column;
        if (line < (int)editor.buffer.lines.size() && col < (int)editor.buffer.LineLength(line)) {
          editor.cursor_b = { line, col + 1 };
          editor.Insert(std::string(1, c));
          editor.cursor_a = { line, col };
          editor.cursor_b = editor.cursor_a;
        }
        return true;
      }

      // Find char on line (f/F/t/T)
      if (state.pending_op == 'f' || state.pending_op == 'F' || state.pending_op == 't' || state.pending_op == 'T') {
        bool fwd = (state.pending_op == 'f' || state.pending_op == 't');
        bool till = (state.pending_op == 't' || state.pending_op == 'T');
        state.pending_op = 0;
        int target_col = FindCharOnLine(editor.buffer, editor.cursor_a, c, fwd, till);
        if (target_col >= 0) {
          editor.cursor_a.column = target_col;
          editor.cursor_b = editor.cursor_a;
        }
        return true;
      }

      // Modifier state for text objects (diw, ciw, yiw, daw, etc.)
      if (state.pending_modifier != 0) {
        char op = state.pending_op;
        char mod = state.pending_modifier;
        state.pending_op = 0;
        state.pending_modifier = 0;

        auto obj_range = FindTextObject(editor.buffer, editor.cursor_a, mod, c);
        if (obj_range) {
          if (op == 'd') {
            DeleteRange(editor, *obj_range, false);
            state.last_op = VimState::LastOpKind::DELETE_RANGE;
            state.last_modifier = mod;
            state.last_target_char = c;
            return true;
          } else if (op == 'c') {
            DeleteRange(editor, *obj_range, false);
            state.last_op = VimState::LastOpKind::CHANGE_RANGE;
            state.last_modifier = mod;
            state.last_target_char = c;
            state.last_insert_text.clear();
            state.mode = VimMode::INSERT;
            return true;
          } else if (op == 'y') {
            BufferRange norm = editor.buffer.NormalizeRange(*obj_range);
            std::string yanked = editor.buffer.GetRange(norm);
            state.yank_buffer = yanked;
            state.yank_linewise = false;
            SDL_SetClipboardText(yanked.c_str());
            return true;
          }
        }
        return true;
      }

      // Count accumulator (1-9, or 0 if count > 0)
      if (std::isdigit((unsigned char)c) && (c != '0' || state.count > 0)) {
        state.count = state.count * 10 + (c - '0');
        return true;
      }

      // Second char for operator + text object or double-operators
      if (state.pending_op != 0) {
        if (c == 'i' || c == 'a') {
          state.pending_modifier = c;
          return true;
        }

        char op = state.pending_op;
        state.pending_op = 0;
        int count = state.GetCount();

        if (op == 'd') {
          if (c == 'd') {
            int start_l = editor.cursor_a.line;
            int end_l = std::min(start_l + count - 1, (int)editor.buffer.lines.size() - 1);
            BufferRange range = { { start_l, 0 }, { end_l, (int)editor.buffer.LineLength(end_l) } };
            if (end_l + 1 < (int)editor.buffer.lines.size()) {
              range.to = { end_l + 1, 0 };
            }
            DeleteRange(editor, range, true);
            editor.cursor_a.column = FirstNonBlankCol(editor.buffer, editor.cursor_a.line);
            editor.cursor_b = editor.cursor_a;
            state.last_op = VimState::LastOpKind::DELETE_LINE;
            state.last_count = count;
            return true;
          } else if (c == 'w') {
            BufferCurs next = MotionNextWord(editor.buffer, editor.cursor_a, count);
            DeleteRange(editor, { editor.cursor_a, next }, false);
            state.last_op = VimState::LastOpKind::DELETE_WORD;
            state.last_count = count;
            return true;
          } else if (c == '$') {
            BufferCurs end_c = { editor.cursor_a.line, (int)editor.buffer.LineLength(editor.cursor_a.line) };
            DeleteRange(editor, { editor.cursor_a, end_c }, false);
            state.last_op = VimState::LastOpKind::DELETE_TO_END;
            return true;
          } else if (c == '0') {
            BufferCurs start_c = { editor.cursor_a.line, 0 };
            DeleteRange(editor, { start_c, editor.cursor_a }, false);
            return true;
          } else if (c == 'G') {
            BufferRange range = { { editor.cursor_a.line, 0 }, editor.buffer.GetEndCursor() };
            DeleteRange(editor, range, true);
            return true;
          }
        } else if (op == 'c') {
          if (c == 'c') {
            int line = editor.cursor_a.line;
            BufferRange range = { { line, 0 }, { line, (int)editor.buffer.LineLength(line) } };
            DeleteRange(editor, range, false);
            state.last_op = VimState::LastOpKind::CHANGE_LINE;
            state.last_insert_text.clear();
            state.mode = VimMode::INSERT;
            return true;
          } else if (c == 'w') {
            BufferCurs end_w = MotionEndWord(editor.buffer, editor.cursor_a, count);
            end_w.column = std::min(end_w.column + 1, (int)editor.buffer.LineLength(end_w.line));
            DeleteRange(editor, { editor.cursor_a, end_w }, false);
            state.last_op = VimState::LastOpKind::CHANGE_WORD;
            state.last_count = count;
            state.last_insert_text.clear();
            state.mode = VimMode::INSERT;
            return true;
          } else if (c == '$') {
            BufferCurs end_c = { editor.cursor_a.line, (int)editor.buffer.LineLength(editor.cursor_a.line) };
            DeleteRange(editor, { editor.cursor_a, end_c }, false);
            state.last_op = VimState::LastOpKind::CHANGE_TO_END;
            state.last_insert_text.clear();
            state.mode = VimMode::INSERT;
            return true;
          }
        } else if (op == 'y') {
          if (c == 'y') {
            int start_l = editor.cursor_a.line;
            int end_l = std::min(start_l + count - 1, (int)editor.buffer.lines.size() - 1);
            BufferRange range = { { start_l, 0 }, { end_l, (int)editor.buffer.LineLength(end_l) } };
            std::string yanked = editor.buffer.GetRange(range) + "\n";
            state.yank_buffer = yanked;
            state.yank_linewise = true;
            SDL_SetClipboardText(yanked.c_str());
            return true;
          } else if (c == 'w') {
            BufferCurs next = MotionNextWord(editor.buffer, editor.cursor_a, count);
            std::string yanked = editor.buffer.GetRange({ editor.cursor_a, next });
            state.yank_buffer = yanked;
            state.yank_linewise = false;
            SDL_SetClipboardText(yanked.c_str());
            return true;
          } else if (c == '$') {
            BufferCurs end_c = { editor.cursor_a.line, (int)editor.buffer.LineLength(editor.cursor_a.line) };
            std::string yanked = editor.buffer.GetRange({ editor.cursor_a, end_c });
            state.yank_buffer = yanked;
            state.yank_linewise = false;
            SDL_SetClipboardText(yanked.c_str());
            return true;
          }
        } else if (op == 'g') {
          if (c == 'g') {
            int target_l = (count > 1) ? (count - 1) : 0;
            target_l = std::clamp(target_l, 0, (int)editor.buffer.lines.size() - 1);
            editor.cursor_a = { target_l, FirstNonBlankCol(editor.buffer, target_l) };
            editor.cursor_b = editor.cursor_a;
            editor.CenterScrollToCursor();
            return true;
          }
        } else if (op == '>') {
          if (c == '>') {
            for (int i = 0; i < count; i++) {
              IndentLine(editor, editor.cursor_a.line + i, true);
            }
            state.last_op = VimState::LastOpKind::INDENT;
            state.last_count = count;
            return true;
          }
        } else if (op == '<') {
          if (c == '<') {
            for (int i = 0; i < count; i++) {
              IndentLine(editor, editor.cursor_a.line + i, false);
            }
            state.last_op = VimState::LastOpKind::DEDENT;
            state.last_count = count;
            return true;
          }
        }
      }

      int count = state.GetCount();

      // Single-character commands
      switch (c) {
      case 'i':
        state.mode = VimMode::INSERT;
        return true;
      case 'I':
        editor.cursor_a.column = FirstNonBlankCol(editor.buffer, editor.cursor_a.line);
        editor.cursor_b = editor.cursor_a;
        state.mode = VimMode::INSERT;
        return true;
      case 'a':
        if (editor.cursor_a.column < (int)editor.buffer.LineLength(editor.cursor_a.line)) {
          editor.cursor_a.column++;
        }
        editor.cursor_b = editor.cursor_a;
        state.mode = VimMode::INSERT;
        return true;
      case 'A':
        editor.cursor_a.column = (int)editor.buffer.LineLength(editor.cursor_a.line);
        editor.cursor_b = editor.cursor_a;
        state.mode = VimMode::INSERT;
        return true;
      case 'o':
        {
          int line = editor.cursor_a.line;
          editor.cursor_a = { line, (int)editor.buffer.LineLength(line) };
          editor.cursor_b = editor.cursor_a;
          editor.Insert("\n");
          state.mode = VimMode::INSERT;
        }
        return true;
      case 'O':
        {
          int line = editor.cursor_a.line;
          editor.cursor_a = { line, 0 };
          editor.cursor_b = editor.cursor_a;
          editor.Insert("\n");
          editor.cursor_a = { line, 0 };
          editor.cursor_b = editor.cursor_a;
          state.mode = VimMode::INSERT;
        }
        return true;
      case 'v':
        state.mode = VimMode::VISUAL;
        state.visual_anchor = editor.cursor_a;
        editor.cursor_b = editor.cursor_a;
        return true;
      case 'V':
        state.mode = VimMode::VISUAL_LINE;
        state.visual_anchor = editor.cursor_a;
        editor.cursor_b = { editor.cursor_a.line, 0 };
        editor.cursor_a = { editor.cursor_a.line, (int)editor.buffer.LineLength(editor.cursor_a.line) };
        return true;
      case ':':
        state.mode = VimMode::COMMAND;
        state.command_prefix = ':';
        state.command_buffer.clear();
        return true;
      case '/':
        state.mode = VimMode::COMMAND;
        state.command_prefix = '/';
        state.search_forward = true;
        state.command_buffer.clear();
        return true;
      case '?':
        state.mode = VimMode::COMMAND;
        state.command_prefix = '?';
        state.search_forward = false;
        state.command_buffer.clear();
        return true;
      case 'n':
        SearchJump(editor, state.search_forward);
        return true;
      case 'N':
        SearchJump(editor, !state.search_forward);
        return true;
      case '*': {
        auto word_range = FindTextObject(editor.buffer, editor.cursor_a, 'i', 'w');
        if (word_range) {
          state.search_query = editor.buffer.GetRange(*word_range);
          state.search_forward = true;
          SearchJump(editor, true);
        }
        return true;
      }
      case '#': {
        auto word_range = FindTextObject(editor.buffer, editor.cursor_a, 'i', 'w');
        if (word_range) {
          state.search_query = editor.buffer.GetRange(*word_range);
          state.search_forward = false;
          SearchJump(editor, false);
        }
        return true;
      }
      case '%': {
        auto match = FindMatchingBracket(editor.buffer, editor.cursor_a);
        if (match) {
          editor.cursor_a = *match;
          editor.cursor_b = editor.cursor_a;
          editor.CenterScrollToCursor();
        }
        return true;
      }
      case 's': {
        int line = editor.cursor_a.line;
        int col = editor.cursor_a.column;
        int len = (int)editor.buffer.LineLength(line);
        if (col < len) {
          int end_col = std::min(col + count, len);
          DeleteRange(editor, { { line, col }, { line, end_col } }, false);
          state.last_op = VimState::LastOpKind::SUBSTITUTE;
          state.last_count = count;
          state.last_insert_text.clear();
          state.mode = VimMode::INSERT;
        }
        return true;
      }
      case '~': {
        state.last_op = VimState::LastOpKind::TOGGLE_CASE;
        state.last_count = count;
        int line = editor.cursor_a.line;
        int col = editor.cursor_a.column;
        int len = (int)editor.buffer.LineLength(line);
        for (int i = 0; i < count && col < len; i++) {
          char ch = editor.buffer.lines[line].data[col];
          char toggled = std::isupper((unsigned char)ch) ? (char)std::tolower((unsigned char)ch)
                       : std::islower((unsigned char)ch) ? (char)std::toupper((unsigned char)ch)
                       : ch;
          editor.cursor_b = { line, col + 1 };
          editor.Insert(std::string(1, toggled));
          col++;
        }
        editor.cursor_a = { line, std::min(col, len - 1) };
        editor.cursor_b = editor.cursor_a;
        return true;
      }
      case 'Y': {
        int start_l = editor.cursor_a.line;
        BufferRange range = { { start_l, 0 }, { start_l, (int)editor.buffer.LineLength(start_l) } };
        std::string yanked = editor.buffer.GetRange(range) + "\n";
        state.yank_buffer = yanked;
        state.yank_linewise = true;
        SDL_SetClipboardText(yanked.c_str());
        return true;
      }
      case '.':
        ExecuteDotRepeat(editor);
        return true;
      case 'h':
        editor.cursor_a = editor.buffer.MoveCursor(editor.cursor_a, -count, 0);
        editor.cursor_b = editor.cursor_a;
        return true;
      case 'l':
        editor.cursor_a = editor.buffer.MoveCursor(editor.cursor_a, count, 0);
        editor.cursor_b = editor.cursor_a;
        return true;
      case 'j':
        editor.cursor_a = editor.buffer.MoveCursor(editor.cursor_a, 0, count);
        editor.cursor_b = editor.cursor_a;
        return true;
      case 'k':
        editor.cursor_a = editor.buffer.MoveCursor(editor.cursor_a, 0, -count);
        editor.cursor_b = editor.cursor_a;
        return true;
      case '0':
        editor.cursor_a.column = 0;
        editor.cursor_b = editor.cursor_a;
        return true;
      case '^':
        editor.cursor_a.column = FirstNonBlankCol(editor.buffer, editor.cursor_a.line);
        editor.cursor_b = editor.cursor_a;
        return true;
      case '$':
        editor.cursor_a.column = std::max(0, (int)editor.buffer.LineLength(editor.cursor_a.line) - 1);
        editor.cursor_b = editor.cursor_a;
        return true;
      case 'w':
        editor.cursor_a = MotionNextWord(editor.buffer, editor.cursor_a, count);
        editor.cursor_b = editor.cursor_a;
        return true;
      case 'b':
        editor.cursor_a = MotionPrevWord(editor.buffer, editor.cursor_a, count);
        editor.cursor_b = editor.cursor_a;
        return true;
      case 'e':
        editor.cursor_a = MotionEndWord(editor.buffer, editor.cursor_a, count);
        editor.cursor_b = editor.cursor_a;
        return true;
      case 'G':
        {
          int target_l = (count > 1) ? (count - 1) : (int)editor.buffer.lines.size() - 1;
          target_l = std::clamp(target_l, 0, (int)editor.buffer.lines.size() - 1);
          editor.cursor_a = { target_l, FirstNonBlankCol(editor.buffer, target_l) };
          editor.cursor_b = editor.cursor_a;
          editor.CenterScrollToCursor();
        }
        return true;
      case 'x':
        {
          int line = editor.cursor_a.line;
          int col = editor.cursor_a.column;
          int len = (int)editor.buffer.LineLength(line);
          if (col < len) {
            int end_col = std::min(col + count, len);
            DeleteRange(editor, { { line, col }, { line, end_col } }, false);
            state.last_op = VimState::LastOpKind::DELETE_CHAR;
            state.last_count = count;
          }
        }
        return true;
      case 'D':
        {
          int line = editor.cursor_a.line;
          BufferCurs end_c = { line, (int)editor.buffer.LineLength(line) };
          DeleteRange(editor, { editor.cursor_a, end_c }, false);
          state.last_op = VimState::LastOpKind::DELETE_TO_END;
        }
        return true;
      case 'C':
        {
          int line = editor.cursor_a.line;
          BufferCurs end_c = { line, (int)editor.buffer.LineLength(line) };
          DeleteRange(editor, { editor.cursor_a, end_c }, false);
          state.last_op = VimState::LastOpKind::CHANGE_TO_END;
          state.last_insert_text.clear();
          state.mode = VimMode::INSERT;
        }
        return true;
      case 'S':
        {
          int line = editor.cursor_a.line;
          BufferRange range = { { line, 0 }, { line, (int)editor.buffer.LineLength(line) } };
          DeleteRange(editor, range, false);
          state.last_op = VimState::LastOpKind::CHANGE_LINE;
          state.last_insert_text.clear();
          state.mode = VimMode::INSERT;
        }
        return true;
      case 'p':
        if (!state.yank_buffer.empty()) {
          state.last_op = VimState::LastOpKind::PUT_AFTER;
          if (state.yank_linewise) {
            int line = editor.cursor_a.line;
            editor.cursor_a = { line, (int)editor.buffer.LineLength(line) };
            editor.cursor_b = editor.cursor_a;
            editor.Insert("\n" + state.yank_buffer);
            editor.cursor_a = { line + 1, FirstNonBlankCol(editor.buffer, line + 1) };
            editor.cursor_b = editor.cursor_a;
          } else {
            if (editor.cursor_a.column < (int)editor.buffer.LineLength(editor.cursor_a.line)) {
              editor.cursor_a.column++;
            }
            editor.cursor_b = editor.cursor_a;
            editor.Insert(state.yank_buffer);
          }
        }
        return true;
      case 'P':
        if (!state.yank_buffer.empty()) {
          state.last_op = VimState::LastOpKind::PUT_BEFORE;
          if (state.yank_linewise) {
            int line = editor.cursor_a.line;
            editor.cursor_a = { line, 0 };
            editor.cursor_b = editor.cursor_a;
            editor.Insert(state.yank_buffer + "\n");
            editor.cursor_a = { line, FirstNonBlankCol(editor.buffer, line) };
            editor.cursor_b = editor.cursor_a;
          } else {
            editor.cursor_b = editor.cursor_a;
            editor.Insert(state.yank_buffer);
          }
        }
        return true;
      case 'u':
        editor.Undo();
        return true;
      case 'J':
        {
          int line = editor.cursor_a.line;
          if (line + 1 < (int)editor.buffer.lines.size()) {
            int len = (int)editor.buffer.LineLength(line);
            int next_first = FirstNonBlankCol(editor.buffer, line + 1);
            BufferRange join_range = { { line, len }, { line + 1, next_first } };
            editor.cursor_a = join_range.from;
            editor.cursor_b = join_range.to;
            editor.Insert(" ");
            state.last_op = VimState::LastOpKind::JOIN;
          }
        }
        return true;
      case 'd':
      case 'c':
      case 'y':
      case 'g':
      case 'r':
      case 'f':
      case 'F':
      case 't':
      case 'T':
      case '>':
      case '<':
        state.pending_op = c;
        return true;
      default:
        break;
      }
    }

    if (event.type == SDL_EVENT_KEY_DOWN) {
      if ((event.key.mod & SDL_KMOD_CTRL) && event.key.key == SDLK_R) {
        editor.Redo();
        return true;
      }
      if ((event.key.mod & SDL_KMOD_CTRL) && event.key.key == SDLK_D) {
        editor.cursor_a = editor.buffer.MoveCursor(editor.cursor_a, 0, 15);
        editor.cursor_b = editor.cursor_a;
        editor.CenterScrollToCursor();
        return true;
      }
      if ((event.key.mod & SDL_KMOD_CTRL) && event.key.key == SDLK_U) {
        editor.cursor_a = editor.buffer.MoveCursor(editor.cursor_a, 0, -15);
        editor.cursor_b = editor.cursor_a;
        editor.CenterScrollToCursor();
        return true;
      }
    }
  }

  return false;
}

} // namespace VimEngine
