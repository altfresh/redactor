#pragma once

#include <string>
#include <vector>
#include "UI/Builder.hpp"

enum class PopupIcon
{
  NONE,
  INFO,
  WARNING,
  ERROR
};

struct Popup
{
  PopupIcon                icon;
  std::string              title;
  std::string              msg;
  std::vector<std::string> options;

  // `focused` is the caller-owned, persisted index of the keyboard-highlighted
  // option; wraps as Left/Right arrows move it. `confirm`/`cancel` let the
  // caller resolve Enter (activates `focused`) and Escape (activates the
  // last option, the conventional Cancel/No slot) without this function
  // needing to see raw SDL events.
  auto Display(UiBuilder &ui, ResourcePack &res, IZ &focused, bool confirm = false, bool cancel = false) -> I64;
};