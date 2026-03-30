#pragma once

#include "UI/Builder.hpp"

struct ContextMenu
{
  UiBuilder& ui;
  
  ContextMenu(UiBuilder& ui);
  ~ContextMenu();

  auto AddButton(std::string_view label) -> bool;
};
