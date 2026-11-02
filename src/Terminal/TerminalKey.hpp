#pragma once
#include "SDL3/SDL_events.h"
#include <string>

namespace TerminalKey {
  // `alt_is_meta`: Alt+letter, digit or Backspace sends Esc before it; else
  // they send nothing here, and the character typed comes as text input.
  // app_cursor: a program turned on application cursor keys (DECCKM), and
  // unmodified arrows, Home and End are sent as ESC O A... instead of ESC [ A.
  auto Translate(const SDL_KeyboardEvent &key, bool alt_is_meta = true, bool app_cursor = false) -> std::string;

  // The kitty keyboard protocol's flags (VtWindow::KittyFlags).
  enum : int {
    KITTY_DISAMBIGUATE = 1,
    KITTY_EVENT_TYPES = 2,
    KITTY_ALTERNATE_KEYS = 4,
    KITTY_ALL_KEYS = 8,
    KITTY_TEXT = 16,
  };

  struct KittyKey {
    // What to send; empty: nothing, and a key that types text has its text
    // sent as it comes (text input).
    std::string seq;
    // The key types text (a letter, a digit, the keypad's): text input that
    // follows a sent `seq` isn't sent too.
    bool text_key = false;
    // KITTY_TEXT: the key's text goes into `seq`, as code points before its
    // final 'u' (";97u"), once text input brings it.
    bool wants_text = false;
  };

  // A key press, repeat or release (key.down, key.repeat) under the kitty
  // keyboard protocol, `flags` not 0. Keys it leaves as they were (Enter,
  // Tab and Backspace pressed alone; unmodified arrows without event types)
  // are sent as Translate would.
  auto Kitty(const SDL_KeyboardEvent &key, int flags, bool alt_is_meta = true, bool app_cursor = false) -> KittyKey;
}
 