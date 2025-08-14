#pragma once

#include "Basics/Types.hpp"
#include "SDL3/SDL_keycode.h"
#include <vector>
#include <string>
#include <string_view>

struct ShortcutChord
{
  SDL_Keymod modifiers;
  SDL_Keycode key;
};

struct Shortcut
{
  ShortcutChord chord;
  IZ command_id;

  static auto Parse(std::string_view str) -> Shortcut;
  auto ToTokens() const -> std::vector<std::string>;
};