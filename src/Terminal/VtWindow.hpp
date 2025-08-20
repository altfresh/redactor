/* VT handler */
#pragma once
#include "Basics/Math.hpp"
#include "Basics/Types.hpp"
#include "Terminal/TermColor.hpp"
#include <span>
#include <string>
#include <vector>

struct VtState
{
  enum class Kind
  {
    IDLE,
    ESCAPE,
    CSI, 
    OSC,
    OSC_SET_TITLE_AND_ICON,
    OSC_SET_ICON,
    OSC_SET_TITLE,
  };

  I64 nums_i;
  Kind kind;

  union {
    struct {
      I64 n;
      I64 m;
      I64 o;
    };
    I64 nums[3];
  };
};

struct VtWindow
{
  struct Cell
  {
    Rune rune;
    TermColor bg;
    TermColor fg;
  };  

  bool show_cursor=true;
  bool alt_keypad_mode=false;
  std::vector<Cell> screen;
  Vector2i screen_size;
  Vector2i cursor={0, 0};
  VtState state={};
  std::vector<U8> feed;
  std::vector<U8> response;
  std::string title;
  TermColor bg={};
  TermColor fg={};

  VtWindow(I16 width, I16 height);
  void Resize(I16 width, I16 height);
  void Write(std::span<U8> bytes);
  std::vector<U8> Flush();
};