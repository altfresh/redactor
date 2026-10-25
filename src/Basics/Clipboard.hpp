#pragma once

#include "Basics/Owned.hpp"
#include <SDL3/SDL_clipboard.h>
#include <string>

// Safe, RAII clipboard helpers wrapping SDL3's clipboard API.
// Eliminates raw char* leaks and protects against null pointers.
namespace Clipboard {

inline auto GetText() -> std::string
{
  Owned<char *, [](char *p) { SDL_free(p); }> text(SDL_GetClipboardText());
  if (!text) return "";
  return std::string(text.get());
}

inline auto HasText() -> bool
{
  return SDL_HasClipboardText();
}

inline auto SetText(const std::string &text) -> bool
{
  return SDL_SetClipboardText(text.c_str());
}

} // namespace Clipboard
