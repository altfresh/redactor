#include "Shortcut.hpp"
#include "Basics/StringViewIter.hpp"
#include "SDL3/SDL_keyboard.h"
#include "SDL3/SDL_keycode.h"
#include <string>

auto GetComponent(StringViewIter &iter, char delim) -> std::string_view
{
  UZ start = iter.Pos();

  while (!iter.IsEnd()) {
    if (iter.Get() == delim) {
      break;
    }
    iter.Next();
  }

  UZ end = iter.Pos();

  if (!iter.IsEnd()) {
    iter.Next();
  }

  return iter.str.substr(start, end - start);
}

auto Shortcut::Parse(std::string_view str) -> Shortcut
{
  Shortcut shortcut = {};

  if (str.empty()) {
    return shortcut;
  }

  StringViewIter iter(str);
  while (!iter.IsEnd()) {
    auto component = GetComponent(iter, '+');
    if (component.empty()) {
      break;
    }

    if (component == "ctrl") {
      shortcut.chord.modifiers |= SDL_KMOD_CTRL;
    } else if (component == "shift") {
      shortcut.chord.modifiers |= SDL_KMOD_SHIFT;
    } else if (component == "alt") {
      shortcut.chord.modifiers |= SDL_KMOD_ALT;
    } else if (component == "cmd") {
      shortcut.chord.modifiers |= SDL_KMOD_GUI;
    } else {
      std::string key_str = component.data();
      shortcut.chord.key = SDL_GetKeyFromName(key_str.c_str());
      printf("Key: %d\n", shortcut.chord.key);
    }
  }

  return shortcut;
}

auto Shortcut::ToTokens() const -> std::vector<std::string>
{
  std::vector<std::string> tokens;
  if (chord.modifiers & SDL_KMOD_CTRL) {
    tokens.push_back("ctrl");
  }
  if (chord.modifiers & SDL_KMOD_SHIFT) {
    tokens.push_back("shift");
  }
  if (chord.modifiers & SDL_KMOD_ALT) {
    tokens.push_back("alt");
  }
  if (chord.modifiers & SDL_KMOD_GUI) {
    tokens.push_back("cmd");
  }
  if (chord.key != SDLK_UNKNOWN) {
    tokens.push_back(SDL_GetKeyName(chord.key));
  }
  return tokens;
}