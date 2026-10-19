#pragma once

// Markdown as a declarative UI widget (`ui.markdown`): parsed and laid out by
// UI/Markdown, drawn as a column of text rows. It wraps to the root width
// (UiBuilder::wrap_width) less the inset, so it is right for a panel's
// single-column root and nothing else (see issue #413). Links are drawn in
// the accent color but aren't clickable.

#include "UI/Builder.hpp"
#include <string_view>

void PutMarkdown(UiBuilder &ui, std::string_view text, Rgba color);
