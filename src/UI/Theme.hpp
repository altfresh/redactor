#pragma once

#include "Basics/Types.hpp"

// The UI's own colors (panels, borders, text, accents) are written for the
// dark theme. Th() gives such a color's counterpart in the current theme:
// itself in the dark one; in the light one, grays and gray tints inverted
// along a tuned ramp, and the pastel accents (made to read on dark) darker.
// Saturated fills (a green button) stay, and so does what's drawn on them.
// The hacker theme is a green phosphor screen: everything becomes a shade of
// green as light as it was, but for the reds and oranges that warn.
//
// The editor's and terminal's colors come from the color scheme instead
// (Config::SetTheme), which has a palette per theme.
enum class UiTheme
{
  DARK,
  LIGHT,
  HACKER,
};

// A color already right for the current theme, for UiBuilder to use as it
// is rather than through Th(): one from the color scheme, or white to
// draw an image in its own colors.
struct ExactColor
{
  Rgba rgba;
};

void SetUiTheme(UiTheme theme);
auto GetUiTheme() -> UiTheme;
auto Th(Rgba dark) -> Rgba;

// Reduce-motion (e-ink / accessibility): when set, the UI snaps instead of
// easing — no smooth-scroll animation, no idle motion. A global, like the theme.
void SetReduceMotion(bool on);
bool ReduceMotion();
