#pragma once
#include "SDL3/SDL_events.h"
#include <string>

namespace TerminalKey {
  // `alt_is_meta`: Alt+letter, digit or Backspace sends Esc before it; else
  // they send nothing here, and the character typed comes as text input.
  // app_cursor: a program turned on application cursor keys (DECCKM), and
  // unmodified arrows, Home and End are sent as ESC O A... instead of ESC [ A.
  auto Translate(const SDL_KeyboardEvent &key, bool alt_is_meta = true, bool app_cursor = false) -> std::string;
}
 