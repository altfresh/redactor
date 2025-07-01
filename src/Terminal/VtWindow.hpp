/* VT handler */
#pragma once
#include "Basics/Math.hpp"
#include "Basics/Types.hpp"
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
    CSI_Q, /* CSI ? sequence */
    OSC,
    OSC_SET_TITLE_0, /* all this mess to skip the ';', but whatevs */
    OSC_SET_TITLE_1,
  };

  bool second_num;
  Kind kind;
  I64 n;
  I64 m;
};

struct VtWindow
{
  struct Cell
  {
    Rune rune;
    U16 bgcolor;
    U16 fgcolor;
  };  

  bool show_cursor=false;
  std::vector<Cell> screen;
  Vector2i screen_size;
  Vector2i cursor={0, 0};
  VtState state={};
  std::vector<U8> feed;
  std::string title;

  VtWindow(I16 width, I16 height);
  void Write(std::span<U8> bytes);
};