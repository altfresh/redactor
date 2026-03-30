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

  auto Display(UiBuilder &ui, ResourcePack &res) -> I64;
};
