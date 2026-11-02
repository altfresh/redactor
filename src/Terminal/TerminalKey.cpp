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
      return "\x7f";
    case SDLK_BACKSPACE:
      // Backspace is DEL, so Ctrl+Backspace is the other erase, ^H (as in
      // xterm): bash and zsh rub out a word with it.
      return "\b";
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
    // DEL, as xterm, foot, kitty and iTerm2 send it: the tty's erase
    // character (stty erase ^?), what vim and ssh servers expect.
    case SDLK_BACKSPACE: return "\x7f";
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
      return "\x1b\x7f";
    }
  }

  return "";
}

// A key's number in the kitty protocol, and the final byte of its
// sequence ('u', '~', or a legacy letter such as 'A' for Up, sent as
// CSI 1 ; mods A).
struct _KittyCode { int number; char final; };

static auto _KittyFunctional(SDL_Keycode code) -> _KittyCode
{
  switch (code) {
  case SDLK_ESCAPE:       return {27, 'u'};
  case SDLK_RETURN:       return {13, 'u'};
  case SDLK_TAB:          return {9, 'u'};
  case SDLK_BACKSPACE:    return {127, 'u'};
  case SDLK_INSERT:       return {2, '~'};
  case SDLK_DELETE:       return {3, '~'};
  case SDLK_LEFT:         return {1, 'D'};
  case SDLK_RIGHT:        return {1, 'C'};
  case SDLK_UP:           return {1, 'A'};
  case SDLK_DOWN:         return {1, 'B'};
  case SDLK_PAGEUP:       return {5, '~'};
  case SDLK_PAGEDOWN:     return {6, '~'};
  case SDLK_HOME:         return {1, 'H'};
  case SDLK_END:          return {1, 'F'};
  case SDLK_CAPSLOCK:     return {57358, 'u'};
  case SDLK_SCROLLLOCK:   return {57359, 'u'};
  case SDLK_NUMLOCKCLEAR: return {57360, 'u'};
  case SDLK_PRINTSCREEN:  return {57361, 'u'};
  case SDLK_PAUSE:        return {57362, 'u'};
  case SDLK_APPLICATION:  return {57363, 'u'};
  case SDLK_F1:           return {1, 'P'};
  case SDLK_F2:           return {1, 'Q'};
  case SDLK_F3:           return {13, '~'};
  case SDLK_F4:           return {1, 'S'};
  case SDLK_F5:           return {15, '~'};
  case SDLK_F6:           return {17, '~'};
  case SDLK_F7:           return {18, '~'};
  case SDLK_F8:           return {19, '~'};
  case SDLK_F9:           return {20, '~'};
  case SDLK_F10:          return {21, '~'};
  case SDLK_F11:          return {23, '~'};
  case SDLK_F12:          return {24, '~'};
  case SDLK_LSHIFT:       return {57441, 'u'};
  case SDLK_LCTRL:        return {57442, 'u'};
  case SDLK_LALT:         return {57443, 'u'};
  case SDLK_LGUI:         return {57444, 'u'};
  case SDLK_RSHIFT:       return {57447, 'u'};
  case SDLK_RCTRL:        return {57448, 'u'};
  case SDLK_RALT:         return {57449, 'u'};
  case SDLK_RGUI:         return {57450, 'u'};
  }
  if (code >= SDLK_F13 && code <= SDLK_F24) return {57376 + (int)(code - SDLK_F13), 'u'};
  return {0, 0};
}

// The keypad's keys type text like the others, but have numbers of their own.
static auto _KittyKeypad(SDL_Keycode code) -> int
{
  if (code >= SDLK_KP_1 && code <= SDLK_KP_9) return 57400 + (int)(code - SDLK_KP_1);
  switch (code) {
  case SDLK_KP_0:        return 57399;
  case SDLK_KP_PERIOD:   return 57409;
  case SDLK_KP_DIVIDE:   return 57410;
  case SDLK_KP_MULTIPLY: return 57411;
  case SDLK_KP_MINUS:    return 57412;
  case SDLK_KP_PLUS:     return 57413;
  case SDLK_KP_ENTER:    return 57414;
  case SDLK_KP_EQUALS:   return 57415;
  }
  return 0;
}

static bool _IsModifierKey(SDL_Keycode code)
{
  switch (code) {
  case SDLK_LSHIFT: case SDLK_RSHIFT: case SDLK_LCTRL: case SDLK_RCTRL:
  case SDLK_LALT: case SDLK_RALT: case SDLK_LGUI: case SDLK_RGUI:
  case SDLK_CAPSLOCK: case SDLK_NUMLOCKCLEAR: case SDLK_SCROLLLOCK:
    return true;
  }
  return false;
}

auto Kitty(const SDL_KeyboardEvent &key, int flags, bool alt_is_meta, bool app_cursor) -> KittyKey
{
  SDL_Keycode code = key.key;
  SDL_Keymod mod = key.mod;
  bool all = flags & KITTY_ALL_KEYS;
  bool events = flags & KITTY_EVENT_TYPES;
  bool release = !key.down;
  int event = release ? 3 : key.repeat ? 2 : 1;
  if (release && !events) return {};
  // Neither disambiguating nor every key: the legacy keys, only presses.
  if (!(flags & (KITTY_DISAMBIGUATE | KITTY_ALL_KEYS))) {
    return {release ? "" : Translate(key, alt_is_meta, app_cursor)};
  }

  // Modifier bits: shift 1, alt 2, ctrl 4, super 8; caps and num lock (64,
  // 128) with every key as escape codes only. An Option that isn't Alt
  // (macOS) types characters: not a modifier.
  bool alt = (mod & SDL_KMOD_ALT) && alt_is_meta;
  int bits = ((mod & SDL_KMOD_SHIFT) ? 1 : 0) | (alt ? 2 : 0) | ((mod & SDL_KMOD_CTRL) ? 4 : 0) |
             ((mod & SDL_KMOD_GUI) ? 8 : 0);
  int locks = all ? (((mod & SDL_KMOD_CAPS) ? 64 : 0) | ((mod & SDL_KMOD_NUM) ? 128 : 0)) : 0;
  int mods = 1 + bits + locks;

  _KittyCode fn = _KittyFunctional(code);
  int keypad = _KittyKeypad(code);
  if (code == SDLK_KP_ENTER && !all) fn = {13, 'u'}, keypad = 0;
  bool text_key = !fn.number && (keypad || (code >= 32 && code < 0x40000000 && code != SDLK_DELETE));
  if (!fn.number && !text_key) return {};
  if (_IsModifierKey(code) && !all) return {};

  KittyKey out;
  out.text_key = text_key;
  if (!all) {
    if (text_key) {
      // Typed as text, shifted or not; with Ctrl, Alt or Super it's a key.
      if (!(bits & ~1) && !release) return out;
    } else if (fn.number == 13 || fn.number == 9 || fn.number == 127) {
      // Enter, Tab and Backspace alone stay as they were (so `reset` can be
      // typed after a program that left the protocol on), releases unsent.
      if (bits == 0) return {release ? "" : Translate(key, alt_is_meta, app_cursor)};
    } else if (fn.final != 'u' && bits == 0 && event == 1) {
      return {Translate(key, alt_is_meta, app_cursor)};
    }
  }

  int number = fn.number ? fn.number : keypad ? keypad : (int)code;
  std::string seq = "\x1b[";
  bool fields = mods > 1 || event > 1;
  bool with_text = all && (flags & KITTY_TEXT) && text_key && !release && !(bits & ~1);
  if (fn.final != 'u' && fn.number == 1 && !fields) {
    // CSI A, not CSI 1 A
  } else {
    seq += std::to_string(number);
    // The shifted key too (Shift+a: 97:65)
    if ((flags & KITTY_ALTERNATE_KEYS) && text_key && !keypad && (mod & SDL_KMOD_SHIFT)) {
      SDL_Keycode shifted = SDL_GetKeyFromScancode(key.scancode, SDL_KMOD_SHIFT, false);
      if (shifted != code && shifted >= 32 && shifted < 0x40000000) seq += ":" + std::to_string((int)shifted);
    }
  }
  if (fields || with_text) {
    seq += ";" + std::to_string(mods);
    if (event > 1) seq += ":" + std::to_string(event);
  }
  seq += fn.final ? fn.final : 'u';
  out.seq = seq;
  out.wants_text = with_text;
  return out;
}

} // namespace TerminalKey
