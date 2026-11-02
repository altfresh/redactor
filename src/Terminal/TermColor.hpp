#pragma once

#include "Basics/Types.hpp"

struct TermColor
{
  // One byte, so a cell's three colours stay small.
  enum class Kind : U8
  {
    TEXT,
    BLACK,
    RED,
    GREEN,
    YELLOW,
    BLUE,
    MAGENTA,
    CYAN,
    WHITE,
    RGB,
  };

  bool is_background = false;
  bool is_bright = false;
  Kind kind = Kind::TEXT;
  Rgba rgb = 0;

  static auto FromColorCode(int cc) -> TermColor;
  static auto FromRgb(U8 r, U8 g, U8 b, bool is_bg = false) -> TermColor;
  static auto From256(int index, bool is_bg = false) -> TermColor;
};


struct TermColorscheme
{
  Rgba background;
  Rgba default_text;

  Rgba dark[8];
  Rgba light[8];
  // Selected text (terminal.selection_background and _foreground); without
  // them, the text's colours swapped.
  Rgba selection_bg;
  Rgba selection_fg;

  auto Get(const TermColor &tc) const -> Rgba
  {
    if (tc.kind == TermColor::Kind::RGB) {
      return tc.rgb;
    }
    if (tc.kind == TermColor::Kind::TEXT) {
      if (tc.is_background) {
        return background;
      } else {
        return default_text;
      }
    } else {
      if (tc.is_bright) {
        return light[int(tc.kind)-1];
      } else {
        return dark[int(tc.kind)-1];
      }
    }
  }
};