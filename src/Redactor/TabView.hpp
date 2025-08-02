#pragma once

#include "Basics/Types.hpp"
#include "UI/Builder.hpp"
#include <optional>
#include <string>
#include <vector>

struct TabView
{
  struct Tab {
    std::string title;
    std::string resource;
  };

  IZ selection=0;
  std::vector<Tab> tabs;

  void Open(std::string_view title, std::string_view resource);
  auto Display(UiBuilder &ui) -> std::optional<std::string>;
  auto GetSelection() -> std::optional<std::string>;
};