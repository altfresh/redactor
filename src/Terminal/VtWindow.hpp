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

  I64 nums_i = 0;
  Kind kind = Kind::IDLE;
  bool is_private = false;  // For sequences like CSI ? 25 h or CSI ? 1049 h
  bool is_gt = false;      // For sequences like CSI > c (Secondary DA)
  U8   intermediate = 0;   // Intermediate byte (0x20-0x2F), e.g. SP before q in DECSCUSR

  union {
    struct {
      I64 n;
      I64 m;
      I64 o;
      I64 p;
      I64 q;
      I64 r;
    };
    I64 nums[16] = {};
  };
};

struct VtWindow
{
  struct Cell
  {
    Rune rune = ' ';
    TermColor bg = {};
    TermColor fg = {};
  };  

  bool show_cursor=true;
  bool alt_keypad_mode=false;
  bool bracketed_paste=false;
  bool alt_screen_active=false;
  bool mouse_reporting=false;  // CSI ? 1000/1002 h
  bool mouse_sgr=false;        // CSI ? 1006 h (SGR extended mouse)

  std::vector<Cell> screen;
  std::vector<Cell> alt_screen;
  std::vector<std::vector<Cell>> scrollback;
  Vector2i saved_cursor={0, 0};
  Vector2i alt_saved_cursor={0, 0};

  Vector2i screen_size;
  Vector2i cursor={0, 0};
  I64 scroll_top=0;
  I64 scroll_bottom=0;
  VtState state={};
  std::vector<U8> feed;
  std::vector<U8> response;
  std::string title;
  TermColor bg={};
  TermColor fg={};

  // UTF-8 multi-byte accumulation
  U8  utf8_buf[4]={};
  int utf8_len=0;
  int utf8_pos=0;

  VtWindow(I16 width, I16 height);
  void Resize(I16 width, I16 height);
  void Write(std::span<U8> bytes);
  std::vector<U8> Flush();
};