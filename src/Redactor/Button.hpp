#pragma once

#include "UI/Builder.hpp"
#include <concepts>
#include <string_view>

// The label is drawn in `font` (a font resource id, see RedactorWindow's sizes).
bool Button(UiBuilder &ui, std::string_view id, std::string_view label, bool highlighted = false, std::string_view font = "font.ui");

template <std::same_as<bool> B = bool>
inline bool Button(UiBuilder &ui, std::string_view id, B highlighted = false, std::string_view font = "font.ui")
{
  return Button(ui, id, id, (bool)highlighted, font);
}
