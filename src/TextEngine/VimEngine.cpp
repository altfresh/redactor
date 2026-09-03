#include "TextEngine/VimEngine.hpp"
#include "TextEngine/Editor.hpp"
#include "TextEngine/Buffer.hpp"
#include "SDL3/SDL_clipboard.h"
#include "SDL3/SDL_keycode.h"
#include <cctype>
#include <algorithm>

namespace VimEngine {

static bool IsWordChar(char c) {
  return std::isalnum((unsigned char)c) || c == '_';
}

static bool IsPunctChar(char c) {
  return !std::isspace((unsigned char)c) && !IsWordChar(c);
}

int FirstNonBlankCol(const Buffer &buf, int line) {
  if (line < 0 || line >= (int)buf.line_count) return 0;
  const char *data = buf.lines[line].data;
  int len = (int)buf.lines[line].size;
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

    if (line >= (int)buf.line_count) break;

    const char *data = buf.lines[line].data;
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
      // Advance to next line
      if (line + 1 < (int)buf.line_count) {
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

    const char *data = buf.lines[line].data;
    // Skip trailing spaces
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

    if (col + 1 < line_len) col++;
    else if (line + 1 < (int)buf.line_count) {
      line++;
      col = 0;
      line_len = (int)buf.LineLength(line);
    } else {
      break;
    }

    const char *data = buf.lines[line].data;
    // Skip leading spaces
    while (col < line_len && std::isspace((unsigned char)data[col])) col++;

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
  if (cur.line < 0 || cur.line >= (int)buf.line_count) return -1;
  const char *data = buf.lines[cur.line].data;
  int len = (int)buf.lines[cur.line].size;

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
  if (line < 0 || line >= (int)editor.buffer.line_count) return;
  std::string indent_str = (editor.doc_info.indent_style == DocIndentStyle::SPACES)
    ? std::string(editor.doc_info.indent_size, ' ')
    : "\t";

  if (indent) {
    editor.cursor_a = { line, 0 };
    editor.cursor_b = editor.cursor_a;
    editor.Insert(indent_str);
  } else {
    const char *data = editor.buffer.lines[line].data;
    int len = (int)editor.buffer.lines[line].size;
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

static void ExecuteCommand(Editor &editor, const std::string &cmd) {
  if (cmd == "w" || cmd == "write") {
    editor.Save();
  } else if (cmd == "noh" || cmd == "nohlsearch") {
    // Clear search
    editor.vim_state.search_query.clear();
  } else if (!cmd.empty() && std::all_of(cmd.begin(), cmd.end(), ::isdigit)) {
    // Jump to line number
    int line_num = std::stoi(cmd) - 1;
    line_num = std::clamp(line_num, 0, (int)editor.buffer.line_count - 1);
    editor.cursor_a = { line_num, FirstNonBlankCol(editor.buffer, line_num) };
    editor.cursor_b = editor.cursor_a;
    editor.CenterScrollToCursor();
  }
}

bool Event(Editor &editor, SDL_Event &event, ResourcePack &res) {
  auto &state = editor.vim_state;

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
        ExecuteCommand(editor, state.command_buffer);
        state.command_buffer.clear();
        state.mode = VimMode::NORMAL;
        return true;
      }
    }
    return true;
  }

  // 2. INSERT MODE
  if (state.mode == VimMode::INSERT) {
    // Normal typing and editing in insert mode
    return false; // let normal Editor event handling process input
  }

  // 3. VISUAL / VISUAL_LINE MODES
  if (state.mode == VimMode::VISUAL || state.mode == VimMode::VISUAL_LINE) {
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
          if (max_l + 1 < (int)editor.buffer.line_count) {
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

      // Update visual range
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

      // Replace single char handler (r<char>)
      if (state.pending_op == 'r') {
        state.pending_op = 0;
        int line = editor.cursor_a.line;
        int col = editor.cursor_a.column;
        if (line < (int)editor.buffer.line_count && col < (int)editor.buffer.LineLength(line)) {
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

      // Count accumulator (1-9, or 0 if count > 0)
      if (std::isdigit((unsigned char)c) && (c != '0' || state.count > 0)) {
        state.count = state.count * 10 + (c - '0');
        return true;
      }

      // Double-operator commands (dd, cc, yy, >>, <<, gg)
      if (state.pending_op != 0) {
        char op = state.pending_op;
        state.pending_op = 0;
        int count = state.GetCount();

        if (op == 'd') {
          if (c == 'd') {
            int start_l = editor.cursor_a.line;
            int end_l = std::min(start_l + count - 1, (int)editor.buffer.line_count - 1);
            BufferRange range = { { start_l, 0 }, { end_l, (int)editor.buffer.LineLength(end_l) } };
            if (end_l + 1 < (int)editor.buffer.line_count) {
              range.to = { end_l + 1, 0 };
            }
            DeleteRange(editor, range, true);
            editor.cursor_a.column = FirstNonBlankCol(editor.buffer, editor.cursor_a.line);
            editor.cursor_b = editor.cursor_a;
            return true;
          } else if (c == 'w') {
            BufferCurs next = MotionNextWord(editor.buffer, editor.cursor_a, count);
            DeleteRange(editor, { editor.cursor_a, next }, false);
            return true;
          } else if (c == '$') {
            BufferCurs end_c = { editor.cursor_a.line, (int)editor.buffer.LineLength(editor.cursor_a.line) };
            DeleteRange(editor, { editor.cursor_a, end_c }, false);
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
            state.mode = VimMode::INSERT;
            return true;
          } else if (c == 'w') {
            BufferCurs end_w = MotionEndWord(editor.buffer, editor.cursor_a, count);
            end_w.column = std::min(end_w.column + 1, (int)editor.buffer.LineLength(end_w.line));
            DeleteRange(editor, { editor.cursor_a, end_w }, false);
            state.mode = VimMode::INSERT;
            return true;
          } else if (c == '$') {
            BufferCurs end_c = { editor.cursor_a.line, (int)editor.buffer.LineLength(editor.cursor_a.line) };
            DeleteRange(editor, { editor.cursor_a, end_c }, false);
            state.mode = VimMode::INSERT;
            return true;
          }
        } else if (op == 'y') {
          if (c == 'y') {
            int start_l = editor.cursor_a.line;
            int end_l = std::min(start_l + count - 1, (int)editor.buffer.line_count - 1);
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
            target_l = std::clamp(target_l, 0, (int)editor.buffer.line_count - 1);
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
            return true;
          }
        } else if (op == '<') {
          if (c == '<') {
            for (int i = 0; i < count; i++) {
              IndentLine(editor, editor.cursor_a.line + i, false);
            }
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
        state.command_buffer.clear();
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
          int target_l = (count > 1) ? (count - 1) : (int)editor.buffer.line_count - 1;
          target_l = std::clamp(target_l, 0, (int)editor.buffer.line_count - 1);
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
          }
        }
        return true;
      case 'D':
        {
          int line = editor.cursor_a.line;
          BufferCurs end_c = { line, (int)editor.buffer.LineLength(line) };
          DeleteRange(editor, { editor.cursor_a, end_c }, false);
        }
        return true;
      case 'C':
        {
          int line = editor.cursor_a.line;
          BufferCurs end_c = { line, (int)editor.buffer.LineLength(line) };
          DeleteRange(editor, { editor.cursor_a, end_c }, false);
          state.mode = VimMode::INSERT;
        }
        return true;
      case 'S':
        {
          int line = editor.cursor_a.line;
          BufferRange range = { { line, 0 }, { line, (int)editor.buffer.LineLength(line) } };
          DeleteRange(editor, range, false);
          state.mode = VimMode::INSERT;
        }
        return true;
      case 'p':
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
        return true;
      case 'P':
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
        return true;
      case 'u':
        editor.Undo();
        return true;
      case 'J':
        {
          int line = editor.cursor_a.line;
          if (line + 1 < (int)editor.buffer.line_count) {
            int len = (int)editor.buffer.LineLength(line);
            int next_first = FirstNonBlankCol(editor.buffer, line + 1);
            BufferRange join_range = { { line, len }, { line + 1, next_first } };
            editor.cursor_a = join_range.from;
            editor.cursor_b = join_range.to;
            editor.Insert(" ");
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
