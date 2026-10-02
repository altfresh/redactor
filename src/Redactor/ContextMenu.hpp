#pragma once

#include "UI/Builder.hpp"

struct ContextMenu
{
  UiBuilder& ui;
  
  ContextMenu(UiBuilder& ui);
  ~ContextMenu();

  // A disabled button is shown greyed out and never reports a click.
  auto AddButton(std::string_view label, bool enabled = true) -> bool;
};