#pragma once

#include "UI/Builder.hpp"

#include "Ext/HighlightScopes.hpp"

struct TabView
{
  enum class Action {
    NONE,
    SELECT,
    CLOSE,
    DRAG_BEGIN
  };

  UiBuilder &ui;
  const HighlightScopes *hl = nullptr;
  IZ i=0;
  U64 last_hash = 0;

  TabView(UiBuilder &ui, const HighlightScopes *hl = nullptr);
  Action Put(std::string_view title, bool selected);
  Action Put(std::string_view title, bool selected, std::string_view icon_id, Rgba icon_color);
  ~TabView();
};
