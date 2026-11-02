// VtWindow on libvterm (-DREDACTOR_LIBVTERM=ON): a spike. libvterm parses the
// output and keeps the screen; this copies what TerminalUI reads (cells, the
// scrollback, the cursor, the modes) into VtWindow's fields, so the rest of
// the terminal doesn't know which one it has.
//
// What libvterm doesn't say, a small scanner of the same bytes works out:
// bracketed paste (?2004), SGR mouse reports (?1006), and whether a program
// set the cursor (DECSCUSR 1-6) or went back to the terminal's (0, RIS).
#include "VtWindow.hpp"
#include "Basics/Owned.hpp"
#include "Doctor/Doctor.hpp"
#include "Terminal/TermColor.hpp"

#include <vterm.h>

#include <algorithm>
#include <cstring>

struct VtLibvterm
{
  VtWindow *win = nullptr;
  Owned<VTerm *, vterm_free> vt;
  VTermScreen *screen = nullptr;  // vt's
  VTermState *state = nullptr;    // vt's
  std::string title;              // OSC 0/2, in fragments

  // The mode scanner: a CSI being read (after ESC [), or an ESC just seen.
  enum class Scan : U8 { GROUND, ESC, CSI };
  Scan scan = Scan::GROUND;
  std::string csi;
};

static auto _Color(const VTermColor &c, bool bg) -> TermColor
{
  if (bg ? VTERM_COLOR_IS_DEFAULT_BG(&c) : VTERM_COLOR_IS_DEFAULT_FG(&c)) return {};
  if (VTERM_COLOR_IS_INDEXED(&c)) return TermColor::From256(c.indexed.idx, bg);
  return TermColor::FromRgb(c.rgb.red, c.rgb.green, c.rgb.blue, bg);
}

static auto _Cell(const VTermScreenCell &c) -> VtWindow::Cell
{
  VtWindow::Cell cell;
  // An empty cell is a blank; the right half of a wide character is 0, as
  // in our own. Combining marks (chars[1...]) have nowhere to go yet.
  U32 ch = c.chars[0];
  cell.rune = ch == 0 ? (Rune)' ' : ch == (U32)-1 ? (Rune)0 : (Rune)ch;
  cell.fg = _Color(c.fg, false);
  cell.bg = _Color(c.bg, true);
  if (c.attrs.reverse) cell.attrs |= VtWindow::ATTR_REVERSE;
  if (c.attrs.bold) cell.attrs |= VtWindow::ATTR_BOLD;
  return cell;
}

// Back, for a row libvterm takes from the scrollback (the screen grew).
static void _ToVterm(VtLibvterm &self, const VtWindow::Cell &cell, VTermScreenCell &out)
{
  out = {};
  out.chars[0] = cell.rune == 0 ? (uint32_t)-1 : cell.rune == ' ' ? 0 : (uint32_t)cell.rune;
  out.width = 1;
  out.attrs.reverse = (cell.attrs & VtWindow::ATTR_REVERSE) != 0;
  out.attrs.bold = (cell.attrs & VtWindow::ATTR_BOLD) != 0;
  VTermColor def_fg, def_bg;
  vterm_state_get_default_colors(self.state, &def_fg, &def_bg);
  auto color = [&](const TermColor &tc, bool bg, VTermColor &col) {
    if (tc.kind == TermColor::Kind::TEXT) {
      col = bg ? def_bg : def_fg;
    } else if (tc.kind == TermColor::Kind::RGB) {
      vterm_color_rgb(&col, (U8)(tc.rgb >> 24), (U8)(tc.rgb >> 16), (U8)(tc.rgb >> 8));
    } else {
      vterm_color_indexed(&col, (U8)((int)tc.kind - 1 + (tc.is_bright ? 8 : 0)));
    }
  };
  color(cell.fg, false, out.fg);
  color(cell.bg, true, out.bg);
}

static void _CopyRect(VtLibvterm &self, VTermRect rect)
{
  VtWindow &win = *self.win;
  I64 w = win.screen_size.x;
  VTermScreenCell cell;
  for (int row = rect.start_row; row < rect.end_row; row++) {
    for (int col = rect.start_col; col < rect.end_col; col++) {
      I64 i = row * w + col;
      if (i < 0 || i >= (I64)win.screen.size()) continue;
      vterm_screen_get_cell(self.screen, {row, col}, &cell);
      win.screen[i] = _Cell(cell);
    }
  }
}

static int _Damage(VTermRect rect, void *user)
{
  _CopyRect(*(VtLibvterm *)user, rect);
  return 1;
}

// Scrolls: the cells move here too, rather than every one being copied again.
static int _MoveRect(VTermRect dest, VTermRect src, void *user)
{
  VtWindow &win = *((VtLibvterm *)user)->win;
  I64 w = win.screen_size.x;
  int rows = src.end_row - src.start_row, cols = src.end_col - src.start_col;
  bool up = dest.start_row < src.start_row || (dest.start_row == src.start_row && dest.start_col <= src.start_col);
  for (int r = 0; r < rows; r++) {
    int rr = up ? r : rows - 1 - r;
    VtWindow::Cell *from = &win.screen[(src.start_row + rr) * w + src.start_col];
    VtWindow::Cell *to = &win.screen[(dest.start_row + rr) * w + dest.start_col];
    std::memmove((void *)to, (const void *)from, cols * sizeof(VtWindow::Cell));
  }
  return 1;
}

static int _SetTermProp(VTermProp prop, VTermValue *val, void *user)
{
  VtLibvterm &self = *(VtLibvterm *)user;
  VtWindow &win = *self.win;
  switch (prop) {
  case VTERM_PROP_CURSORVISIBLE: win.show_cursor = val->boolean; break;
  case VTERM_PROP_CURSORBLINK:   win.cursor_blink = val->boolean; break;
  case VTERM_PROP_CURSORSHAPE:
    win.cursor_style = val->number == VTERM_PROP_CURSORSHAPE_UNDERLINE ? VtWindow::CursorStyle::Underline
                     : val->number == VTERM_PROP_CURSORSHAPE_BAR_LEFT  ? VtWindow::CursorStyle::Bar
                                                                       : VtWindow::CursorStyle::Block;
    break;
  case VTERM_PROP_ALTSCREEN:     win.alt_screen_active = val->boolean; break;
  case VTERM_PROP_MOUSE:         win.mouse_reporting = val->number != VTERM_PROP_MOUSE_NONE; break;
  case VTERM_PROP_TITLE:
    if (val->string.initial) self.title.clear();
    self.title.append(val->string.str, val->string.len);
    if (val->string.final) win.title = self.title;
    break;
  default: break;
  }
  return 1;
}

static int _PushLine(int cols, const VTermScreenCell *cells, void *user)
{
  VtLibvterm &self = *(VtLibvterm *)user;
  VtWindow &win = *self.win;
  std::vector<VtWindow::Cell> row((UZ)cols);
  for (int i = 0; i < cols; i++) row[i] = _Cell(cells[i]);
  // libvterm has already moved the line info up: row 0's says whether it
  // continues the row going out. (Right for a scroll by one row, as output
  // scrolls; a bigger scroll loses the marks of all but its last row.)
  const VTermLineInfo *next = vterm_state_get_lineinfo(self.state, 0);
  if (cols > 0 && next && next->continuation) row[cols - 1].attrs |= VtWindow::ATTR_WRAPPED;
  win.scrollback.push_back(std::move(row));
  win.rows_scrolled++;
  while (win.scrollback.size() > win.scrollback_limit) win.scrollback.pop_front();
  return 1;
}

static int _PopLine(int cols, VTermScreenCell *cells, void *user)
{
  VtLibvterm &self = *(VtLibvterm *)user;
  VtWindow &win = *self.win;
  if (win.scrollback.empty()) return 0;
  const std::vector<VtWindow::Cell> &row = win.scrollback.back();
  for (int i = 0; i < cols; i++) _ToVterm(self, i < (int)row.size() ? row[i] : VtWindow::Cell{}, cells[i]);
  win.scrollback.pop_back();
  return 1;
}

static int _SbClear(void *user)
{
  ((VtLibvterm *)user)->win->scrollback.clear();
  return 1;
}

static void _Output(const char *s, size_t len, void *user)
{
  VtWindow &win = *((VtLibvterm *)user)->win;
  win.response.insert(win.response.end(), (const U8 *)s, (const U8 *)s + len);
}

static const VTermScreenCallbacks SCREEN_CALLBACKS = {
  .damage = _Damage,
  .moverect = _MoveRect,
  .movecursor = nullptr,
  .settermprop = _SetTermProp,
  .bell = nullptr,
  .resize = nullptr,
  .sb_pushline = _PushLine,
  .sb_popline = _PopLine,
  .sb_clear = _SbClear,
};

// A finished CSI: the private modes and the cursor style libvterm keeps to
// itself.
static void _ScanCsi(VtWindow &win, const std::string &csi, char final)
{
  if (final == 'q' && !csi.empty() && csi.back() == ' ') {
    // DECSCUSR: 1-6 is the program's own cursor, 0 the terminal's
    int n = std::atoi(csi.c_str());
    win.cursor_style_set = n >= 1 && n <= 6;
    return;
  }
  if ((final != 'h' && final != 'l') || csi.empty() || csi[0] != '?') return;
  bool on = final == 'h';
  const char *p = csi.c_str() + 1;
  while (*p) {
    int mode = std::atoi(p);
    if (mode == 2004) win.bracketed_paste = on;
    if (mode == 1006) win.mouse_sgr = on;
    while (*p && *p != ';') p++;
    if (*p == ';') p++;
  }
}

static void _Scan(VtLibvterm &self, std::span<U8> bytes)
{
  VtWindow &win = *self.win;
  for (U8 b : bytes) {
    switch (self.scan) {
    case VtLibvterm::Scan::GROUND:
      if (b == 0x1b) self.scan = VtLibvterm::Scan::ESC;
      break;
    case VtLibvterm::Scan::ESC:
      if (b == '[') {
        self.scan = VtLibvterm::Scan::CSI;
        self.csi.clear();
      } else {
        if (b == 'c') {  // RIS
          win.cursor_style_set = false;
          win.bracketed_paste = false;
          win.mouse_sgr = false;
        }
        self.scan = b == 0x1b ? VtLibvterm::Scan::ESC : VtLibvterm::Scan::GROUND;
      }
      break;
    case VtLibvterm::Scan::CSI:
      if (b >= 0x40 && b <= 0x7e) {
        _ScanCsi(win, self.csi, (char)b);
        self.scan = VtLibvterm::Scan::GROUND;
      } else if (b == 0x1b) {
        self.scan = VtLibvterm::Scan::ESC;
      } else if (self.csi.size() < 64) {
        self.csi += (char)b;
      }
      break;
    }
  }
}

// What changes without a damage callback: the cursor, and the soft-wrap
// marks (libvterm keeps them per row).
static void _Sync(VtLibvterm &self)
{
  VtWindow &win = *self.win;
  VTermPos pos;
  vterm_state_get_cursorpos(self.state, &pos);
  win.cursor = {pos.col, pos.row};
  I64 w = win.screen_size.x, h = win.screen_size.y;
  for (I64 row = 0; row < h && w > 0; row++) {
    const VTermLineInfo *next = row + 1 < h ? vterm_state_get_lineinfo(self.state, (int)row + 1) : nullptr;
    VtWindow::Cell &last = win.screen[row * w + w - 1];
    if (next && next->continuation) last.attrs |= VtWindow::ATTR_WRAPPED;
    else last.attrs &= ~VtWindow::ATTR_WRAPPED;
  }
}

VtWindow::VtWindow(I16 width, I16 height)
{
  Doctor::LogInfo("Creating VtWindow (libvterm): %dx%d", (int)width, (int)height);
  this->screen_size = {width, height};
  this->screen.resize((UZ)width * height);
  this->scroll_bottom = height > 0 ? height - 1 : 0;

  this->lib = Box<VtLibvterm>::Make();
  VtLibvterm &self = *this->lib;
  self.win = this;
  self.vt = Owned<VTerm *, vterm_free>(vterm_new(height, width));
  vterm_set_utf8(self.vt, 1);
  vterm_output_set_callback(self.vt, _Output, &self);
  self.state = vterm_obtain_state(self.vt);
  self.screen = vterm_obtain_screen(self.vt);
  vterm_screen_set_callbacks(self.screen, &SCREEN_CALLBACKS, &self);
  vterm_screen_enable_altscreen(self.screen, 1);
  vterm_screen_enable_reflow(self.screen, true);
  vterm_screen_set_damage_merge(self.screen, VTERM_DAMAGE_SCROLL);
  vterm_screen_reset(self.screen, 1);
  // The reset reported libvterm's cursor; until a program sets one, it's the
  // terminal's own.
  this->cursor_style_set = false;
}

VtWindow::~VtWindow() = default;

// Moved as they are (a restart makes a new one). libvterm only calls back
// from Write and Resize, which first point it at where this VtWindow is now.
VtWindow::VtWindow(VtWindow &&other) noexcept = default;
VtWindow &VtWindow::operator=(VtWindow &&other) noexcept = default;

void VtWindow::Write(std::span<U8> bytes)
{
  VtLibvterm &self = *this->lib;
  self.win = this;
  vterm_input_write(self.vt, (const char *)bytes.data(), bytes.size());
  vterm_screen_flush_damage(self.screen);
  _Scan(self, bytes);
  _Sync(self);
}

void VtWindow::Resize(I16 width, I16 height)
{
  if (width <= 0 || height <= 0) return;
  VtLibvterm &self = *this->lib;
  self.win = this;
  this->screen_size = {width, height};
  this->screen.assign((UZ)width * height, Cell{});
  this->scroll_top = 0;
  this->scroll_bottom = height - 1;
  // Reflows the text (wrapped lines rejoin or rewrap), pushing rows to the
  // scrollback or taking them back from it.
  vterm_set_size(self.vt, height, width);
  vterm_screen_flush_damage(self.screen);
  _CopyRect(self, {0, height, 0, width});
  _Sync(self);
}

std::vector<U8> VtWindow::Flush()
{
  auto out = this->response;
  this->response.clear();
  return out;
}
