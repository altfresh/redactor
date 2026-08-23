#pragma once
#include "SDL3/SDL_events.h"
#include <string>

namespace TerminalKey {
  auto Translate(const SDL_KeyboardEvent &key) -> std::string;
}
 