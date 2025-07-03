#pragma once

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