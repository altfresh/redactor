#pragma once

#include "UI/Builder.hpp"
#include <string_view>

struct StatusBar
{
  UiBuilder &ui;

  StatusBar(UiBuilder &ui);
  ~StatusBar();
  auto Add(std::string_view view) -> void;
  auto AddButton(std::string_view id, std::string_view view) -> bool;
};