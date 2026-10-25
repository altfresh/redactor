#pragma once

// Fonts to draw the characters a font doesn't have (✓, arrows, CJK, emoji...),
// found among the fonts installed on the system. SDL_ttf tries them in order
// for each missing glyph (TTF_AddFallbackFont).

#include <functional>
#include <string>
#include <string_view>
#include <vector>

// The folders fonts are installed in on this platform (they may not exist).
auto SystemFontDirs() -> std::vector<std::string>;

// From the font files available (full paths), one per kind of coverage --
// Latin and general symbols, more symbols, math, CJK, emoji -- in that order,
// each the first of a list of well-known files. `monospace` prefers the
// monospaced ones, for the code font and the terminal.
auto PickFallbackFonts(const std::vector<std::string> &available, bool monospace) -> std::vector<std::string>;

// PickFallbackFonts over the system's fonts, scanned once.
auto SystemFallbackFonts(bool monospace) -> const std::vector<std::string> &;

// The bold or italic face next to a regular one, if installed alongside it:
// "Inter-Regular.ttf" -> "Inter-Bold.ttf", "uifont.ttf" -> "uifont-Bold.ttf".
// Empty when there's none.
auto FindStyleFace(std::string_view regular_path, std::string_view style,
                   const std::function<bool(const std::string &)> &exists) -> std::string;
