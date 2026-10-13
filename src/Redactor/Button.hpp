#pragma once

#include "UI/Builder.hpp"

// The label is drawn in `font` (a font resource id, see RedactorWindow's sizes).
bool Button(UiBuilder &ui, std::string_view id, bool highlighted = false, std::string_view font = "font.ui");
bool Button(UiBuilder &ui, std::string_view id, std::string_view label, bool highlighted = false, std::string_view font = "font.ui");
