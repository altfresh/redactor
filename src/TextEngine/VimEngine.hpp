#pragma once
#include "Basics/Types.hpp"
#include "TextEngine/Buffer.hpp"
#include "SDL3/SDL_events.h"
#include <string>
#include <vector>

struct Editor;
class ResourcePack;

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
  char pending_op = 0;   // 'd', 'c', 'y', 'g', 'r', 'f', 'F', 't', 'T', '>', '<'
  char pending_char = 0; // target char for f/F/t/T/r
  std::string command_buffer = "";
  std::string search_query = "";
  bool search_forward = true;
  std::string yank_buffer = "";
  bool yank_linewise = false;
  BufferCurs visual_anchor = {0, 0};

  int GetCount() {
    int c = count > 0 ? count : 1;
    count = 0;
    return c;
  }

  void ResetPending() {
    pending_op = 0;
    pending_char = 0;
    count = 0;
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
}
