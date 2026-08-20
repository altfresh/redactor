#pragma once

#include "UI/Builder.hpp"
#include <functional>

struct ActionMenu
{
  UiBuilder &ui;
  bool open=true;

  ActionMenu(UiBuilder &ui, F32 width = 450.0f, F32 height = 400.0f);
  auto PutAction(std::string_view label, std::function<void()> callback, bool is_selected=false, bool execute=false) -> bool;
  ~ActionMenu();
};