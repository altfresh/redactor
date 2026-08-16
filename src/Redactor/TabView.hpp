#pragma once

#include "UI/Builder.hpp"

struct TabView
{
  enum class Action {
    NONE,
    SELECT,
    CLOSE
  };

  UiBuilder &ui;
  IZ i=0;

  TabView(UiBuilder &ui);
  Action Put(std::string_view title, bool selected);
  Action Put(std::string_view title, bool selected, std::string_view icon_id, Rgba icon_color);
  ~TabView();
};
