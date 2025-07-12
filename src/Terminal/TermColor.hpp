#pragma once

#include "Basics/Defines.hpp"

struct TermColor
{
  enum class Kind 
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
  };

  bool is_background;
  bool is_bright;
  Kind kind;

  static auto FromColorCode(int cc) -> TermColor;
};


struct TermColorscheme
{
  Rgba background;
  Rgba default_text;

  Rgba dark[8];
  Rgba light[8];

  auto Get(const TermColor &tc) -> Rgba
  {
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