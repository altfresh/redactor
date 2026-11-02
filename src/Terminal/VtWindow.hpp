/* VT handler */
#pragma once
#include "Basics/Math.hpp"
#include "Basics/Types.hpp"
#include "Terminal/TermColor.hpp"
#include <deque>
#include <span>
#include <string>
#include <unordered_map>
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
    // (ESC \). A DCS's start is kept for the requests in it (XTGETTCAP,
    // DECRQSS); the rest, and the other strings, are skipped.
    STRING,
    STRING_ESCAPE,
  };

  I64 nums_i = 0;
  Kind kind = Kind::IDLE;
  bool is_private = false;  // For sequences like CSI ? 25 h or CSI ? 1049 h
  bool is_gt = false;      // For sequences like CSI > c (Secondary DA)
  bool is_eq = false;      // CSI = c (Tertiary DA), CSI = n u
  bool is_lt = false;      // CSI < n u (kitty keyboard: pop)
  U8   string_kind = 0;    // STRING: the byte after ESC ('P' a DCS)
  bool osc_bel = false;    // the OSC ended with BEL, so its reply does too
  bool osc_overflow = false; // the OSC was longer than osc_buf keeps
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
    U16 attrs = 0;     // ATTR_* bits, and the underline style (ATTR_UNDERLINE_*)
    TermColor ul = {}; // underline colour (SGR 58); TEXT: the text's
  };
  static constexpr U16 ATTR_REVERSE = 1 << 0;  // SGR 7: fg and bg drawn swapped
  // On a row's last cell: the text ran on past it into the next row (an
  // autowrap), so copying joins the two. Kept in the cell so it moves with
  // the row, into the scrollback too.
  static constexpr U16 ATTR_WRAPPED = 1 << 1;
  static constexpr U16 ATTR_BOLD = 1 << 2;      // SGR 1, off with 22
  static constexpr U16 ATTR_DIM = 1 << 3;       // SGR 2, off with 22
  static constexpr U16 ATTR_ITALIC = 1 << 4;    // SGR 3 / 23
  static constexpr U16 ATTR_STRIKE = 1 << 5;    // SGR 9 / 29
  static constexpr U16 ATTR_INVISIBLE = 1 << 6; // SGR 8 / 28
  static constexpr U16 ATTR_BLINK = 1 << 7;     // SGR 5 or 6 / 25
  static constexpr U16 ATTR_OVERLINE = 1 << 8;  // SGR 53 / 55
  // The underline style, in three bits: SGR 4 (single), 21 (double), 4:n
  // (0 none, 1 single, 2 double, 3 curly, 4 dotted, 5 dashed), off with 24.
  static constexpr int ATTR_UNDERLINE_SHIFT = 9;
  static constexpr U16 ATTR_UNDERLINE_MASK = 7 << ATTR_UNDERLINE_SHIFT;
  enum class Underline : U8 { None = 0, Single, Double, Curly, Dotted, Dashed };
  static auto UnderlineOf(U16 attrs) -> Underline { return (Underline)((attrs & ATTR_UNDERLINE_MASK) >> ATTR_UNDERLINE_SHIFT); }
  // Shell integration marks (OSC 133), on a row's first cell so they move
  // with the row: a prompt starts on it (A), a command's output does (C).
  // Printing or erasing over the cell keeps them.
  static constexpr U16 ATTR_PROMPT = 1 << 12;
  static constexpr U16 ATTR_OUTPUT = 1 << 13;
  static constexpr U16 ATTR_MARKS = ATTR_PROMPT | ATTR_OUTPUT;

  // The visible cells. Rows are reached through a row table, so scrolling
  // (a region, IL, DL) moves row numbers instead of every cell below.
  // screen[x + y * width] is still cell (x, y), and a row's cells sit next
  // to each other (&screen[y * width] points at the whole row).
  struct Screen
  {
    std::vector<Cell> cells;
    std::vector<I32> rows; // logical row -> physical row
    I64 width = 0;

    // width * height blank cells, in order.
    void Reset(I64 w, I64 h);
    auto Row(I64 y) -> Cell * { return cells.data() + (I64)rows[(UZ)y] * width; }
    auto operator[](UZ i) -> Cell & { return cells[(UZ)rows[i / (UZ)width] * (UZ)width + i % (UZ)width]; }
    auto operator[](UZ i) const -> const Cell & { return cells[(UZ)rows[i / (UZ)width] * (UZ)width + i % (UZ)width]; }
    auto size() const -> UZ { return cells.size(); }
    // All cells, in no particular row order (for clearing the screen).
    auto begin() { return cells.begin(); }
    auto end() { return cells.end(); }
    // Rows top..bottom move up by count; the rows that leave at the top come
    // back blank at the bottom. Down: the other way.
    void ScrollUp(I64 top, I64 bottom, I64 count);
    void ScrollDown(I64 top, I64 bottom, I64 count);
  };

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
  bool mouse_reporting=false;  // CSI ? 1000/1002/1003 h: mouse_tracking isn't 0
  // Which mouse reports a program asked for: 1000 presses and releases,
  // 1002 those and drags, 1003 those and any motion; 0 none.
  int mouse_tracking=0;
  bool mouse_sgr=false;        // CSI ? 1006 h (SGR extended mouse)
  bool app_cursor_keys=false;  // CSI ? 1 h (DECCKM): arrows send ESC O A, not ESC [ A
  bool focus_reporting=false;  // CSI ? 1004 h: focus in and out sent as CSI I / CSI O
  // CSI ? 1007 h: on the alternate screen, without mouse reports, the wheel
  // sends arrow keys (less, man). On by default, as in foot and VTE.
  bool alt_scroll=true;
  // The kitty keyboard protocol: the flags a program asked for (1
  // disambiguate, 2 event types, 4 alternate keys, 8 all keys as escape
  // codes, 16 their text), and the ones it pushed before. The main and the
  // alternate screen keep their own; entering the alternate screen starts
  // it at 0.
  struct KittyKeys { U8 flags = 0; std::vector<U8> stack; };
  KittyKeys kitty_keys[2];
  auto KittyFlags() const -> int { return kitty_keys[alt_screen_active ? 1 : 0].flags; }
  bool insert_mode=false;      // CSI 4 h (IRM): printing pushes the rest of the row right
  bool auto_wrap=true;         // CSI ? 7 h / l (DECAWM)
  bool origin_mode=false;       // CSI ? 6 h / l (DECOM)
  bool wrap_next=false;         // Pending wrap state for deferred wrapping
  Rune last_printed_rune=' ';   // For CSI b (REP)

  // Grapheme clusters: a cell whose text is more than one code point (a
  // letter and its combining marks, an emoji ZWJ sequence, a flag) has rune
  // CLUSTER_BASE + i, `clusters[i]` its code points. The same cluster is
  // kept once, so the table grows only with the different ones seen.
  static constexpr Rune CLUSTER_BASE = 0x110000;
  static constexpr size_t MAX_CLUSTERS = 1 << 20;
  std::vector<std::u32string> clusters;
  std::unordered_map<std::u32string, Rune> cluster_ids;
  // Where the last character was printed, and the cursor after it: a mark
  // that comes next joins it there, if nothing moved in between.
  Vector2i cluster_cell = {-1, -1};
  Vector2i cluster_cursor = {-1, -1};
  bool cluster_wrap = false;
  U64 cluster_scrolled = 0;
  // A cell's code points (its rune, or its cluster's), its first one, and
  // its text as UTF-8 appended to `out`.
  auto CellText(Rune rune) const -> std::u32string;
  auto BaseRune(Rune rune) const -> Rune;
  auto AppendUtf8(Rune rune, std::string &out) const -> void;

  Screen screen;
  Screen alt_screen;
  // Synchronized output (CSI ? 2026 h ... l): a program redrawing asks for
  // nothing of it to show until it's done. What was on screen when it began
  // is kept here, and drawn instead of the live screen until it ends.
  bool synchronized = false;
  U64 sync_count = 0; // blocks begun, so a drawer can time each one
  Screen sync_screen;
  Vector2i sync_cursor = {0, 0};
  bool sync_show_cursor = true;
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
  // CSI 22 t pushes the title, CSI 23 t pops it (at most 10 kept).
  std::vector<std::string> title_stack;
  // OSC 7: the shell's directory, from file://host/path (decoded), and the
  // host it named (empty if none).
  std::string cwd;
  std::string cwd_host;
  // For TerminalUI and the window to take: text a program put on the
  // clipboard (OSC 52; target 'c' the clipboard, 'p' the primary selection),
  // and notifications it sent (OSC 9, OSC 777;notify).
  struct ClipboardWrite { char target = 'c'; std::string text; };
  std::vector<ClipboardWrite> clipboard_writes;
  struct Notification { std::string title; std::string body; };
  std::vector<Notification> notifications;
  std::string osc_buf; // an OSC's text, or a DCS's (at most 4096 bytes)
  // Tab stops, one flag a column (every 8th at first and in new columns);
  // HTS sets one, TBC clears them.
  std::vector<U8> tab_stops;
  // What replies need from the drawing side, kept up to date by TerminalUI:
  // the colours (OSC 4/10/11/12 queries) and a cell's size in pixels
  // (CSI 14/16 t).
  TermColorscheme colors = {};
  Vector2i cell_pixels = {8, 16};
  TermColor bg={};
  TermColor fg={};
  U16 attrs=0;     // Cell::attrs for printed text (SGR)
  TermColor ul={}; // Cell::ul for printed text (SGR 58 / 59)
  // Character sets designated to G0 and G1 ("ESC ( 0": DEC line drawing,
  // "ESC ( B": ASCII), and the one in use (SO picks G1, SI G0).
  U8 charsets[2]={'B', 'B'};
  U8 charset_shift=0;

  // UTF-8 multi-byte accumulation
  U8  utf8_buf[4]={};
  int utf8_len=0;
  int utf8_pos=0;

  VtWindow(I16 width, I16 height);
  void Resize(I16 width, I16 height);
  void Write(std::span<U8> bytes);
  std::vector<U8> Flush();
};