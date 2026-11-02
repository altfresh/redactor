/* VT handler */
#pragma once
#include "Basics/Box.hpp"
#include "Basics/Math.hpp"
#include "Basics/Types.hpp"
#include "Terminal/TermColor.hpp"
#include <deque>
#include <span>
#include <string>
#include <vector>

struct VtState
{
  enum class Kind
  {
    IDLE,
    ESCAPE,
    ESCAPE_INTERMEDIATE, // ESC then 0x20-0x2F (e.g. "ESC (" before a charset), waiting for the final byte
    CSI, 
    OSC,
    OSC_ESCAPE,
    // DCS (ESC P), SOS (ESC X), PM (ESC ^), APC (ESC _): a string up to ST
    // (ESC \). Nothing reads them yet (sixel, kitty graphics, XTGETTCAP),
    // so they're skipped rather than printed.
    STRING,
    STRING_ESCAPE,
  };

  I64 nums_i = 0;
  Kind kind = Kind::IDLE;
  bool is_private = false;  // For sequences like CSI ? 25 h or CSI ? 1049 h
  bool is_gt = false;      // For sequences like CSI > c (Secondary DA)
  U8   intermediate = 0;   // Intermediate byte (0x20-0x2F), e.g. SP before q in DECSCUSR
  // Bit i: param i followed a ':' (a sub-parameter of the one before, as in
  // SGR 38:2::r:g:b), not a ';'.
  U16  colon_mask = 0;

  // Named views of the first params. Anonymous structs are a GNU/MSVC
  // extension -Wpedantic flags; every compiler we build with supports them.
#ifdef __GNUC__
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wpedantic"
#endif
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
#ifdef __GNUC__
#pragma GCC diagnostic pop
#endif
};

struct VtWindow
{
  struct Cell
  {
    Rune rune = ' ';
    TermColor bg = {};
    TermColor fg = {};
    U8 attrs = 0;  // ATTR_* bits
  };
  static constexpr U8 ATTR_REVERSE = 1 << 0;  // SGR 7: fg and bg drawn swapped
  // On a row's last cell: the text ran on past it into the next row (an
  // autowrap), so copying joins the two. Kept in the cell so it moves with
  // the row, into the scrollback too.
  static constexpr U8 ATTR_WRAPPED = 1 << 1;
  static constexpr U8 ATTR_BOLD = 1 << 2;     // SGR 1, off with 22

  enum class CursorStyle : U8 {
    Block = 0,     // DECSCUSR 0/1/2
    Underline = 1, // DECSCUSR 3/4
    Bar = 2,       // DECSCUSR 5/6
  };

  bool show_cursor=true;
  // The cursor a program asked for (DECSCUSR 1-6); without one (at the
  // start, after DECSCUSR 0 or a reset), the terminal's own setting.
  bool cursor_style_set=false;
  CursorStyle cursor_style=CursorStyle::Block;
  bool cursor_blink=false;
  bool alt_keypad_mode=false;
  bool bracketed_paste=false;
  bool alt_screen_active=false;
  bool mouse_reporting=false;  // CSI ? 1000/1002 h
  bool mouse_sgr=false;        // CSI ? 1006 h (SGR extended mouse)
  bool auto_wrap=true;         // CSI ? 7 h / l (DECAWM)
  bool origin_mode=false;       // CSI ? 6 h / l (DECOM)
  bool wrap_next=false;         // Pending wrap state for deferred wrapping
  Rune last_printed_rune=' ';   // For CSI b (REP)

  std::vector<Cell> screen;
  std::vector<Cell> alt_screen;
  std::deque<std::vector<Cell>> scrollback;
  // Rows the scrollback keeps (terminal_scrollback); the oldest go first.
  UZ scrollback_limit = 5000;
  // Rows ever pushed into the scrollback. Its rows are counted from the
  // bottom, so whatever points at a row (a selection) moves up by the change.
  U64 rows_scrolled = 0;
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
  std::string osc_buf;
  TermColor bg={};
  TermColor fg={};
  U8 attrs=0;  // Cell::attrs for printed text (SGR)
  // Character sets designated to G0 and G1 ("ESC ( 0": DEC line drawing,
  // "ESC ( B": ASCII), and the one in use (SO picks G1, SI G0).
  U8 charsets[2]={'B', 'B'};
  U8 charset_shift=0;

  // UTF-8 multi-byte accumulation
  U8  utf8_buf[4]={};
  int utf8_len=0;
  int utf8_pos=0;

  // With -DREDACTOR_LIBVTERM=ON, libvterm keeps the terminal's state and
  // VtWindow_Libvterm.cpp copies it into the fields above after each Write.
  Box<struct VtLibvterm> lib;

  VtWindow(I16 width, I16 height);
  ~VtWindow();
  // Movable (a restart makes a new one), not copyable.
  VtWindow(VtWindow &&other) noexcept;
  VtWindow &operator=(VtWindow &&other) noexcept;
  VtWindow(const VtWindow &) = delete;
  VtWindow &operator=(const VtWindow &) = delete;
  void Resize(I16 width, I16 height);
  void Write(std::span<U8> bytes);
  std::vector<U8> Flush();
};