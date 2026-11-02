#include "TerminalKey.hpp"
#include "SDL3/SDL_keycode.h"

namespace TerminalKey {

static int GetXtermModifier(SDL_Keymod mod)
{
  int result = 1;
  if (mod & SDL_KMOD_SHIFT) result += 1;
  if (mod & SDL_KMOD_ALT)   result += 2;
  if (mod & SDL_KMOD_CTRL)  result += 4;
  return result;
}

auto Translate(const SDL_KeyboardEvent &key, bool alt_is_meta, bool app_cursor) -> std::string
{
  SDL_Keycode code = key.key;
  SDL_Keymod mod = key.mod;
  bool ctrl = (mod & SDL_KMOD_CTRL) != 0;
  bool alt = (mod & SDL_KMOD_ALT) != 0;
  bool shift = (mod & SDL_KMOD_SHIFT) != 0;
  int xterm_mod = GetXtermModifier(mod);

  // 1. Control Combinations (Ctrl + a-z, control symbols)
  if (ctrl && !alt) {
    if (code >= SDLK_A && code <= SDLK_Z) {
      char c = (char)(1 + (code - SDLK_A));
      return std::string(1, c);
    }
    switch (code) {
    case SDLK_SPACE:
    case SDLK_2:
    case SDLK_AT:
      return std::string(1, '\x00');
    case SDLK_3:
    case SDLK_LEFTBRACKET:
      return "\x1b";
    case SDLK_4:
    case SDLK_BACKSLASH:
      return "\x1c";
    case SDLK_5:
    case SDLK_RIGHTBRACKET:
      return "\x1d";
    case SDLK_6:
      return "\x1e";
    case SDLK_7:
    case SDLK_SLASH:
    case SDLK_MINUS:
      return "\x1f";
    case SDLK_8:
    case SDLK_BACKSPACE:
      return "\x7f";
    }
  }

  // 2. Navigation & Editing Keys (with and without modifiers)
  if (xterm_mod > 1) {
    switch (code) {
    case SDLK_UP:       return "\x1b[1;" + std::to_string(xterm_mod) + "A";
    case SDLK_DOWN:     return "\x1b[1;" + std::to_string(xterm_mod) + "B";
    case SDLK_RIGHT:    return "\x1b[1;" + std::to_string(xterm_mod) + "C";
    case SDLK_LEFT:     return "\x1b[1;" + std::to_string(xterm_mod) + "D";
    case SDLK_HOME:     return "\x1b[1;" + std::to_string(xterm_mod) + "H";
    case SDLK_END:      return "\x1b[1;" + std::to_string(xterm_mod) + "F";
    case SDLK_INSERT:   return "\x1b[2;" + std::to_string(xterm_mod) + "~";
    case SDLK_DELETE:   return "\x1b[3;" + std::to_string(xterm_mod) + "~";
    case SDLK_PAGEUP:   return "\x1b[5;" + std::to_string(xterm_mod) + "~";
    case SDLK_PAGEDOWN: return "\x1b[6;" + std::to_string(xterm_mod) + "~";
    }
  } else {
    switch (code) {
    case SDLK_RETURN:    return "\r";
    case SDLK_TAB:       return "\t";
    case SDLK_BACKSPACE: return "\b";
    case SDLK_ESCAPE:    return "\x1b";
    case SDLK_UP:        return app_cursor ? "\x1bOA" : "\x1b[A";
    case SDLK_DOWN:      return app_cursor ? "\x1bOB" : "\x1b[B";
    case SDLK_RIGHT:     return app_cursor ? "\x1bOC" : "\x1b[C";
    case SDLK_LEFT:      return app_cursor ? "\x1bOD" : "\x1b[D";
    case SDLK_HOME:      return app_cursor ? "\x1bOH" : "\x1b[H";
    case SDLK_END:       return app_cursor ? "\x1bOF" : "\x1b[F";
    case SDLK_INSERT:    return "\x1b[2~";
    case SDLK_DELETE:    return "\x1b[3~";
    case SDLK_PAGEUP:    return "\x1b[5~";
    case SDLK_PAGEDOWN:  return "\x1b[6~";
    }
  }

  // 3. Function Keys (F1 - F12)
  switch (code) {
  case SDLK_F1:  return xterm_mod > 1 ? "\x1b[1;" + std::to_string(xterm_mod) + "P" : "\x1bOP";
  case SDLK_F2:  return xterm_mod > 1 ? "\x1b[1;" + std::to_string(xterm_mod) + "Q" : "\x1bOQ";
  case SDLK_F3:  return xterm_mod > 1 ? "\x1b[1;" + std::to_string(xterm_mod) + "R" : "\x1bOR";
  case SDLK_F4:  return xterm_mod > 1 ? "\x1b[1;" + std::to_string(xterm_mod) + "S" : "\x1bOS";
  case SDLK_F5:  return "\x1b[15" + (xterm_mod > 1 ? (";" + std::to_string(xterm_mod)) : "") + "~";
  case SDLK_F6:  return "\x1b[17" + (xterm_mod > 1 ? (";" + std::to_string(xterm_mod)) : "") + "~";
  case SDLK_F7:  return "\x1b[18" + (xterm_mod > 1 ? (";" + std::to_string(xterm_mod)) : "") + "~";
  case SDLK_F8:  return "\x1b[19" + (xterm_mod > 1 ? (";" + std::to_string(xterm_mod)) : "") + "~";
  case SDLK_F9:  return "\x1b[20" + (xterm_mod > 1 ? (";" + std::to_string(xterm_mod)) : "") + "~";
  case SDLK_F10: return "\x1b[21" + (xterm_mod > 1 ? (";" + std::to_string(xterm_mod)) : "") + "~";
  case SDLK_F11: return "\x1b[23" + (xterm_mod > 1 ? (";" + std::to_string(xterm_mod)) : "") + "~";
  case SDLK_F12: return "\x1b[24" + (xterm_mod > 1 ? (";" + std::to_string(xterm_mod)) : "") + "~";
  }

  // 4. Alt + key combinations (send Escape prefix)
  if (alt && !ctrl && alt_is_meta) {
    if (code >= SDLK_A && code <= SDLK_Z) {
      char c = shift ? (char)(code - 32) : (char)code;
      return std::string("\x1b") + c;
    }
    if (code >= SDLK_0 && code <= SDLK_9) {
      return std::string("\x1b") + (char)code;
    }
    if (code == SDLK_BACKSPACE) {
      return "\x1b\b";
    }
  }

  return "";
}

} // namespace TerminalKey
