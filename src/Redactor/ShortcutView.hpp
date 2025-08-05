#pragma once
#include "Shortcut.hpp"
#include "UI/Builder.hpp"
#include <vector>

struct ShortcutView
{
  std::vector<Shortcut> shortcuts;
  std::vector<std::string> names;

  void Register(Shortcut shortcut, std::string_view name);
  void Display(UiBuilder &ui);
};
