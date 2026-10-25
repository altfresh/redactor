#pragma once
#include "Basics/Types.hpp"
#include "TextEngine/Buffer.hpp"
#include "SDL3/SDL_events.h"
#include <string>
#include <vector>
#include <optional>
#include <unordered_map>

struct Editor;
struct ResourcePack;

enum class VimMode {
  NORMAL,
  INSERT,
  VISUAL,
  VISUAL_LINE,
  COMMAND
};

struct VimState {
  VimMode mode = VimMode::NORMAL;
  int count = 0;
  int op_count = 0;           // count typed before pending_op ("2dw")
  char pending_op = 0;        // 'd', 'c', 'y', 'g', 'r', 'f', 'F', 't', 'T', '>', '<'
  char pending_modifier = 0;  // 'i', 'a'
  char pending_char = 0;      // target char for f/F/t/T/r
  char command_prefix = ':';  // ':', '/', '?'
  std::string command_buffer = "";
  std::string search_query = "";
  bool search_forward = true;
  struct MacroEvent {
    bool is_text;
    uint32_t type;
    SDL_Keycode key;
    SDL_Keymod mod;
    std::string text;
  };
  bool recording_macro = false;
  char macro_register = 0;
  std::vector<MacroEvent> current_macro;
  std::unordered_map<char, std::vector<MacroEvent>> macros;
  std::string yank_buffer = "";
  bool yank_linewise = false;
  BufferCurs visual_anchor = {0, 0};

  // Dot repeat (repeat last mutating action)
  enum class LastOpKind {
    NONE,
    DELETE_CHAR,
    DELETE_LINE,
    DELETE_WORD,
    DELETE_TO_END,
    DELETE_RANGE,
    CHANGE_WORD,
    CHANGE_LINE,
    CHANGE_TO_END,
    CHANGE_RANGE,
    SUBSTITUTE,
    TOGGLE_CASE,
    JOIN,
    INDENT,
    DEDENT,
    PUT_AFTER,
    PUT_BEFORE,
    REPLACE_CHAR
  };

  LastOpKind last_op = LastOpKind::NONE;
  int last_count = 1;
  char last_replace_char = 0;
  char last_target_char = 0;
  char last_modifier = 0;
  std::string last_insert_text = "";

  int GetCount() {
    int c = count > 0 ? count : 1;
    count = 0;
    return c;
  }

  void ResetPending() {
    pending_op = 0;
    pending_modifier = 0;
    pending_char = 0;
    count = 0;
    op_count = 0;
  }

  const char* GetModeString() const {
    switch (mode) {
    case VimMode::NORMAL: return "NORMAL";
    case VimMode::INSERT: return "INSERT";
    case VimMode::VISUAL: return "VISUAL";
    case VimMode::VISUAL_LINE: return "V-LINE";
    case VimMode::COMMAND: return "COMMAND";
    }
    return "NORMAL";
  }
};

namespace VimEngine {
  bool Event(Editor &editor, SDL_Event &event, ResourcePack &res);

  // Motion helpers (exposed for unit testing)
  BufferCurs MotionNextWord(const Buffer &buf, BufferCurs cur, int count = 1);
  BufferCurs MotionPrevWord(const Buffer &buf, BufferCurs cur, int count = 1);
  BufferCurs MotionEndWord(const Buffer &buf, BufferCurs cur, int count = 1);
  int FirstNonBlankCol(const Buffer &buf, int line);
  int FindCharOnLine(const Buffer &buf, BufferCurs cur, char target, bool forward, bool till);

  // Text object & search helpers
  std::optional<BufferRange> FindTextObject(const Buffer &buf, BufferCurs cur, char modifier, char obj);
  std::optional<BufferCurs> FindMatchingBracket(const Buffer &buf, BufferCurs cur);
  std::optional<BufferCurs> FindNextMatch(const Buffer &buf, BufferCurs cur, const std::string &query, bool forward);
}
