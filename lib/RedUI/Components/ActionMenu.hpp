#pragma once

#include "UI/Builder.hpp"
#include <functional>

struct ActionMenu
{
  UiBuilder &ui;
  bool open=true;

  ActionMenu(UiBuilder &ui);
  auto PutAction(std::string_view label, std::function<void()> callback) -> void;
  ~ActionMenu();
};
