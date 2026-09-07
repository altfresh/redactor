#include "VtWindow.hpp"
#include "Basics/Mem.hpp"
#include "Doctor/Doctor.hpp"
#include "Terminal/TermColor.hpp"
#include <cassert>

// Scroll the scroll region up by one line (used for LF at bottom margin)
static void _VtScrollRegionUp(VtWindow &self) {
  int w = self.screen_size.x;
  if (!self.alt_screen_active && self.scroll_top == 0 && self.scroll_bottom == self.screen_size.y - 1) {
    std::vector<VtWindow::Cell> row(self.screen.begin() + self.scroll_top * w, self.screen.begin() + (self.scroll_top + 1) * w);
    self.scrollback.push_back(std::move(row));
    if (self.scrollback.size() > 5000) {
      self.scrollback.pop_front();
    }
  }
  self.screen.erase(self.screen.begin() + self.scroll_top * w,
                    self.screen.begin() + (self.scroll_top + 1) * w);
  // Insert blank row at the bottom of the region (now at index scroll_bottom*w after the erase)
  self.screen.insert(self.screen.begin() + self.scroll_bottom * w,
                     w, VtWindow::Cell{});
}

// Scroll the scroll region down by one line (used for reverse-index at top margin)
static
void _VtScrollRegionDown(VtWindow &self)
{
  I64 w = self.screen_size.x;
  // Erase bottom row of region; rows above it stay, rows below shift up
  self.screen.erase(self.screen.begin() + self.scroll_bottom * w,
                    self.screen.begin() + (self.scroll_bottom + 1) * w);
  // Insert blank row at the top of the region
  self.screen.insert(self.screen.begin() + self.scroll_top * w,
                     w, VtWindow::Cell{});
}

static
Rune _DecodeUtf8(const U8 *buf, int len)
{
  if (len == 1) return buf[0];
  if (len == 2) return ((buf[0] & 0x1F) << 6)  | (buf[1] & 0x3F);
  if (len == 3) return ((buf[0] & 0x0F) << 12) | ((buf[1] & 0x3F) << 6)  | (buf[2] & 0x3F);
  return         ((buf[0] & 0x07) << 18) | ((buf[1] & 0x3F) << 12) | ((buf[2] & 0x3F) << 6) | (buf[3] & 0x3F);
}

static
void _VtSetCell(VtWindow &self, Vector2i cursor, Rune rune)
{
  if (cursor.y < 0 || cursor.y >= self.screen_size.y) return;
  if (cursor.x < 0 || cursor.x >= self.screen_size.x) return;

  self.screen[cursor.x+cursor.y*self.screen_size.x] = {rune, self.bg, self.fg};
}

static
std::string _EscapeChar(U8 c)
{
  char buf[32];

  if (c <= 32 || c == 127) {
    snprintf(buf, 32, "\\x%02x", c);
  } else {
    snprintf(buf, 32, "%c", c);
  }

  return buf;
}

static
std::string _GetSequence(VtWindow &self)
{
  std::string seq;
  for (auto c : self.feed) {
    seq += _EscapeChar(c);
  }

  return seq;
}

static
void _VtReset(VtWindow &self)
{
  self.state = {};
  self.feed.clear();
  self.osc_buf.clear();
}

static
void _VtHandleOsc(VtWindow &self)
{
  if (self.osc_buf.empty()) return;

  size_t semicolon = self.osc_buf.find(';');
  std::string_view num_str = (semicolon != std::string::npos)
                               ? std::string_view(self.osc_buf).substr(0, semicolon)
                               : std::string_view(self.osc_buf);
  std::string_view arg_str = (semicolon != std::string::npos)
                               ? std::string_view(self.osc_buf).substr(semicolon + 1)
                               : "";

  if (num_str == "0" || num_str == "2") {
    self.title = std::string(arg_str);
  }
}

static
void _VtFlush(VtWindow &self)
{
  if (!self.feed.empty() && (self.feed[0] == '\x1b' || self.feed[0] == 0x9B || self.feed[0] == 0x9D)) {
    Doctor::LogWarning("Unhandled sequence discarded: %s", _GetSequence(self).c_str());
    _VtReset(self);
    return;
  }

  for (auto byte : self.feed) {
    if (byte == '\n') {
      if (self.cursor.y == self.scroll_bottom) {
        _VtScrollRegionUp(self);
      } else {
        self.cursor.y = Math::Min<I64>(self.cursor.y + 1, self.screen_size.y - 1);
      }
    } else if (byte == '\r') {
      self.cursor.x = 0;
    } else if (byte == '\t') {
      self.cursor.x = Mem::AlignUp(self.cursor.x, 8);
    } else if (byte >= ' ') {
      _VtSetCell(self, self.cursor, byte);
      self.cursor.x += 1;
    } else if (byte == '\b') {
      if (self.cursor.x > 0) {
        self.cursor.x -= 1;
      } else {
        self.cursor.x = self.screen_size.x-1;
      }
      _VtSetCell(self, self.cursor, ' ');
    } else if (byte == '\x07') { /* bell */
      fputc(7, stderr);
    } else {
      Doctor::LogWarning("Unknown char code: %d\n", byte);
    }
  }
  
  _VtReset(self);
}

static
void _VtClearScreen(VtWindow &self)
{
  for (auto &c : self.screen) {
    c = {};
  }
  self.scroll_top = 0;
  self.scroll_bottom = self.screen_size.y - 1;
  self.cursor = {0, 0};
}

static
void _VtSetColorArg(VtWindow &self, int i, int &skip)
{
  skip = 0;
  int arg = (int)self.state.nums[i];

  switch (arg) {
  case 0: 
    self.bg = {}; 
    self.fg = {}; 
    break;
  case 38: /* Extended FG */
    if (i + 1 <= self.state.nums_i) {
      if (self.state.nums[i+1] == 5 && i + 2 <= self.state.nums_i) { // 256 color: 38;5;<n>
        self.fg = TermColor::From256((int)self.state.nums[i+2], false);
        skip = 2;
      } else if (self.state.nums[i+1] == 2 && i + 4 <= self.state.nums_i) { // RGB: 38;2;<r>;<g>;<b>
        self.fg = TermColor::FromRgb((U8)self.state.nums[i+2], (U8)self.state.nums[i+3], (U8)self.state.nums[i+4], false);
        skip = 4;
      }
    }
    break;
  case 39: 
    self.fg = {}; 
    break;
  case 48: /* Extended BG */
    if (i + 1 <= self.state.nums_i) {
      if (self.state.nums[i+1] == 5 && i + 2 <= self.state.nums_i) { // 256 color: 48;5;<n>
        self.bg = TermColor::From256((int)self.state.nums[i+2], true);
        skip = 2;
      } else if (self.state.nums[i+1] == 2 && i + 4 <= self.state.nums_i) { // RGB: 48;2;<r>;<g>;<b>
        self.bg = TermColor::FromRgb((U8)self.state.nums[i+2], (U8)self.state.nums[i+3], (U8)self.state.nums[i+4], true);
        skip = 4;
      }
    }
    break;
  case 49: 
    self.bg = {}; 
    break;
  case 7: { /* Reverse video */
    auto temp = self.fg;
    self.fg = self.bg;
    self.bg = temp;
    break;
  }
  default: {
    TermColor color = TermColor::FromColorCode(arg);
    if (color.is_background)
      self.bg = color;
    else
      self.fg = color;
    break;
  }
  }
}

static
void _VtRespondF(VtWindow &self, const char *response, ...)
{
  char buf[1024];
  va_list args;
  va_start(args, response);
  vsnprintf(buf, sizeof(buf), response, args);
  va_end(args);
  self.response.insert(self.response.end(), buf, buf+strlen(buf));
}

static
void _VtFeed(VtWindow &self, U8 byte)
{
  // UTF-8 multi-byte sequence accumulation (only in IDLE state)
  if (self.state.kind == VtState::Kind::IDLE) {
    if (self.utf8_pos > 0) {
      if ((byte & 0xC0) == 0x80) { // continuation byte
        self.utf8_buf[self.utf8_pos++] = byte;
        if (self.utf8_pos == self.utf8_len) {
          Rune r = _DecodeUtf8(self.utf8_buf, self.utf8_len);
          _VtSetCell(self, self.cursor, r);
          self.cursor.x += 1;
          self.utf8_pos = 0;
          self.utf8_len = 0;
        }
        return;
      }
      // Invalid continuation — reset and fall through
      self.utf8_pos = 0;
      self.utf8_len = 0;
    }
    if (byte >= 0xC2 && byte <= 0xF4) { // multi-byte start
      self.utf8_buf[0] = byte;
      self.utf8_pos = 1;
      self.utf8_len = (byte < 0xE0) ? 2 : (byte < 0xF0) ? 3 : 4;
      return;
    }
  }

  self.feed.push_back(byte);

  switch (self.state.kind) {
  case VtState::Kind::IDLE:
    if (byte == '\x1b') {
      self.state.kind = VtState::Kind::ESCAPE;
    } else if (byte == 0x9B) {
      self.state.kind = VtState::Kind::CSI;
    } else if (byte == 0x9D) {
      self.state.kind = VtState::Kind::OSC;
      self.osc_buf.clear();
    } else {
      _VtFlush(self);
    }
    break;
  case VtState::Kind::ESCAPE:
    if (byte == '[') {
      self.state.kind = VtState::Kind::CSI;
    } else if (byte == ']') { 
      self.state.kind = VtState::Kind::OSC;
      self.osc_buf.clear();
    } else if (byte == '>') {
      self.alt_keypad_mode = false;
      _VtReset(self);
    } else if (byte == '=') {
      self.alt_keypad_mode = true;
      _VtReset(self);
    } else if (byte == '7') { // DECSC: Save cursor
      self.saved_cursor = self.cursor;
      _VtReset(self);
    } else if (byte == '8') { // DECRC: Restore cursor
      self.cursor = self.saved_cursor;
      if (self.cursor.x >= self.screen_size.x) self.cursor.x = self.screen_size.x - 1;
      if (self.cursor.y >= self.screen_size.y) self.cursor.y = self.screen_size.y - 1;
      _VtReset(self);
    } else if (byte == 'M') { // Reverse Index (scroll up or move cursor up)
      if (self.cursor.y == self.scroll_top) {
        _VtScrollRegionDown(self);
      } else if (self.cursor.y > 0) {
        self.cursor.y--;
      }
      _VtReset(self);
    } else if (byte == '\\') {
      /* ESC \ - String Terminator */
      _VtReset(self);
    } else {
      _VtReset(self);
    }
    break;
  case VtState::Kind::OSC:
    if (byte == '\x07') {
      _VtHandleOsc(self);
      _VtReset(self);
    } else if (byte == '\x1b') {
      self.state.kind = VtState::Kind::OSC_ESCAPE;
    } else {
      if (self.osc_buf.size() < 4096) {
        self.osc_buf += (char)byte;
      }
    }
    break;
  case VtState::Kind::OSC_ESCAPE:
    if (byte == '\\') {
      _VtHandleOsc(self);
      _VtReset(self);
    } else {
      _VtHandleOsc(self);
      _VtReset(self);
      _VtFeed(self, byte);
    }
    break;
  case VtState::Kind::CSI:
    if (byte>='0' && byte<='9') {
      if (self.state.nums_i < 16) {
        self.state.nums[self.state.nums_i] *= 10;
        self.state.nums[self.state.nums_i] += byte-'0';
        if (self.state.nums[self.state.nums_i] > 100000) {
          self.state.nums[self.state.nums_i] = 100000;
        }
      }
    } else if (byte == ';' && self.state.nums_i < 15) {
      self.state.nums_i++;
    } else if (byte == '?') {
      self.state.is_private = true;
    } else if (byte == '>') {
      self.state.is_gt = true;
    } else if (byte >= 0x20 && byte <= 0x2F) {
      self.state.intermediate = byte; // e.g. SP before q in DECSCUSR
    } else if (byte >= 'A' && byte <= 'D') {
      const Vector2i DIRS[4] = {
        {0, -1},
        {0,  1},
        {1,  0},
        {-1, 0},
      };

      auto dir = DIRS[byte-'A'];
      if (self.state.n == 0) self.state.n = 1;
      dir.x *= self.state.n;
      dir.y *= self.state.n;
      self.cursor.x += dir.x;
      self.cursor.y += dir.y;
      Doctor::LogInfo("VtWindow: MoveBy %d %d", dir.x, dir.y);
      if (self.cursor.x < 0) self.cursor.x = 0;
      if (self.cursor.y < 0) self.cursor.y = 0;
      if (self.cursor.x > self.screen_size.x-1) self.cursor.x = self.screen_size.x-1;
      if (self.cursor.y > self.screen_size.y-1) self.cursor.y = self.screen_size.y-1;
      _VtReset(self);
    } else if (byte == 'E') { /* Cursor Next Line */
      if (self.state.n == 0) self.state.n = 1;
      self.cursor.x = 0;
      self.cursor.y += self.state.n;
      if (self.cursor.y > self.screen_size.y-1) self.cursor.y = self.screen_size.y-1;
      _VtReset(self);
    } else if (byte == 'F') { /* Cursor Previous Line */
      if (self.state.n == 0) self.state.n = 1;
      self.cursor.x = 0;
      self.cursor.y -= self.state.n;
      if (self.cursor.y < 0) self.cursor.y = 0;
      _VtReset(self);
    } else if (byte == 'G' || byte == '`') { /* Cursor Character Absolute (CHA) */
      if (self.state.n == 0) self.state.n = 1;
      self.cursor.x = (self.state.n - 1);
      if (self.cursor.x < 0) self.cursor.x = 0;
      if (self.cursor.x > self.screen_size.x - 1) self.cursor.x = self.screen_size.x - 1;
      _VtReset(self);
    } else if (byte == 'd') { /* Line Position Absolute (VPA) */
      if (self.state.n == 0) self.state.n = 1;
      self.cursor.y = (self.state.n - 1);
      if (self.cursor.y < 0) self.cursor.y = 0;
      if (self.cursor.y > self.screen_size.y - 1) self.cursor.y = self.screen_size.y - 1;
      _VtReset(self);
    } else if (byte == 'J') { /* erase display */ 
      switch (self.state.n) {
      case 0: /* erase to end */
        for (I64 i=self.cursor.y; i<self.screen_size.y; i++) {
          I64 start_x = (i == self.cursor.y) ? self.cursor.x : 0;
          for (I64 j=start_x; j<self.screen_size.x; j++) {
            _VtSetCell(self, {j, i}, ' ');
          }
        }
        break;
      case 1: /* erase above / from start */
        for (I64 i=0; i<=self.cursor.y; i++) {
          I64 end_x = (i == self.cursor.y) ? self.cursor.x : self.screen_size.x - 1;
          for (I64 j=0; j<=end_x; j++) {
            _VtSetCell(self, {j, i}, ' ');
          }
        }
        break;
      case 2:
      case 3:
        _VtClearScreen(self);
        self.cursor = {};
        break;
      default:
        Doctor::LogWarning("VtWindow: Unhandled CSI %d J", (int)self.state.n);
        break;
      }
      _VtReset(self);
    } else if (byte == 'X') { /* erase rightward n */
      Doctor::LogInfo("VT: X %d", self.state.n);
      if (self.state.n == 0) self.state.n = 1;
      for (I64 i=0; i<self.state.n; i++) {
        if (self.cursor.x+i >= self.screen_size.x) {
          break;
        }
        _VtSetCell(self, {self.cursor.x+i, self.cursor.y}, ' ');
      }
      _VtReset(self);
    } else if (byte == 'K') { /* erase in line */
      switch (self.state.n) {
      case 0: /* erase to end */
        for (I64 i=self.cursor.x; i<self.screen_size.x; i++) {
          _VtSetCell(self, {i, self.cursor.y}, ' ');
        } 
        break;
      case 1: /* erase to beginning */
        for (I64 i=self.cursor.x; i>=0; i--){
          _VtSetCell(self, {i, self.cursor.y}, ' ');
        } 
        break;
      case 2: /* erase entire line */
        for (I64 i=0; i<self.screen_size.x; i++){
          _VtSetCell(self, {i, self.cursor.y}, ' ');
        } 
        break;
      }

      _VtReset(self);
    } else if (byte == 'P') { /* Delete Characters (DCH) */
      if (self.state.n == 0) self.state.n = 1;
      I64 count = self.state.n;
      I64 y = self.cursor.y;
      for (I64 x = self.cursor.x; x < self.screen_size.x; x++) {
        if (x + count < self.screen_size.x) {
          self.screen[x + y * self.screen_size.x] = self.screen[(x + count) + y * self.screen_size.x];
        } else {
          self.screen[x + y * self.screen_size.x] = { ' ', self.bg, self.fg };
        }
      }
      _VtReset(self);
    } else if (byte == '@') { /* Insert Characters (ICH) */
      if (self.state.n == 0) self.state.n = 1;
      I64 count = self.state.n;
      I64 y = self.cursor.y;
      for (I64 x = self.screen_size.x - 1; x >= self.cursor.x; x--) {
        if (x - count >= self.cursor.x) {
          self.screen[x + y * self.screen_size.x] = self.screen[(x - count) + y * self.screen_size.x];
        } else {
          self.screen[x + y * self.screen_size.x] = { ' ', self.bg, self.fg };
        }
      }
      _VtReset(self);
    } else if (byte == 'M') { /* Delete Lines (DL) */
      if (self.state.n == 0) self.state.n = 1;
      I64 count = self.state.n;
      for (I64 i = 0; i < count; i++) {
        if (self.cursor.y < self.screen_size.y) {
          auto it = self.screen.begin() + self.cursor.y * self.screen_size.x;
          self.screen.erase(it, it + self.screen_size.x);
          self.screen.resize(self.screen_size.x * self.screen_size.y, VtWindow::Cell{});
        }
      }
      _VtReset(self);
    } else if (byte == 'H' || byte == 'f') { /* set cursor position (CUP / HVP) */
      if (self.state.n == 0) self.state.n = 1;
      if (self.state.m == 0) self.state.m = 1;
      if (self.state.n > self.screen_size.y) self.state.n = self.screen_size.y;
      if (self.state.m > self.screen_size.x) self.state.m = self.screen_size.x;

      Doctor::LogInfo("VtWindow: set cursor position: %d %d", self.state.m, self.state.n);

      self.cursor = {self.state.m-1, self.state.n-1};
      _VtReset(self);
    } else if (byte == 'm') { /* SGR style / color */
      for (I64 i = 0; i <= self.state.nums_i; i++) {
        int skip = 0;
        _VtSetColorArg(self, i, skip);
        i += skip;
      }

      _VtReset(self);
    } else if (byte == 's') { /* Save Cursor Position */
      self.saved_cursor = self.cursor;
      _VtReset(self);
    } else if (byte == 'u') { /* Restore Cursor Position */
      self.cursor = self.saved_cursor;
      if (self.cursor.x >= self.screen_size.x) self.cursor.x = self.screen_size.x - 1;
      if (self.cursor.y >= self.screen_size.y) self.cursor.y = self.screen_size.y - 1;
      _VtReset(self);
    } else if (byte == 'h') {
      if (self.state.is_private) {
        for (I64 i = 0; i <= self.state.nums_i; i++) {
          I64 arg = self.state.nums[i];
          if (arg == 25) { /* CSI ? 25 h = show cursor */
            self.show_cursor = true;
          } else if (arg == 1049 || arg == 47) { /* Switch to Alternate Screen Buffer */
            if (!self.alt_screen_active) {
              self.alt_screen = self.screen;
              self.alt_saved_cursor = self.cursor;
              _VtClearScreen(self);
              self.alt_screen_active = true;
            }
          } else if (arg == 2004) { /* Bracketed paste mode on */
            self.bracketed_paste = true;
          } else if (arg == 1000 || arg == 1002) { /* Mouse reporting on */
            self.mouse_reporting = true;
          } else if (arg == 1006) { /* SGR extended mouse on */
            self.mouse_sgr = true;
          }
        }
      }
      _VtReset(self);
    } else if (byte == 'l') {
      if (self.state.is_private) {
        for (I64 i = 0; i <= self.state.nums_i; i++) {
          I64 arg = self.state.nums[i];
          if (arg == 25) { /* CSI ? 25 l = hide cursor */
            self.show_cursor = false;
          } else if (arg == 1049 || arg == 47) { /* Switch to Main Screen Buffer */
            if (self.alt_screen_active) {
              self.screen = self.alt_screen;
              self.cursor = self.alt_saved_cursor;
              self.alt_screen_active = false;
            }
          } else if (arg == 2004) { /* Bracketed paste mode off */
            self.bracketed_paste = false;
          } else if (arg == 1000 || arg == 1002) { /* Mouse reporting off */
            self.mouse_reporting = false;
          } else if (arg == 1006) { /* SGR extended mouse off */
            self.mouse_sgr = false;
          }
        }
      }
      _VtReset(self);
    } else if (byte == 'q') {
      /* DECSCUSR — cursor style (CSI Ps SP q) */
      if (self.state.intermediate == 0x20) {
        switch (self.state.n) {
        case 0: case 1: case 2: self.cursor_style = VtWindow::CursorStyle::Block;     break;
        case 3: case 4:         self.cursor_style = VtWindow::CursorStyle::Underline;  break;
        case 5: case 6:         self.cursor_style = VtWindow::CursorStyle::Bar;        break;
        }
      }
      _VtReset(self);
    } else if (byte == 't') {
      /* Window management (CSI Ps t) */
      switch (self.state.n) {
      case 11:
        _VtRespondF(self, "\x1b[1t"); // Report non-iconified
        break;
      case 13:
        _VtRespondF(self, "\x1b[3;0;0t"); // Report position
        break;
      case 14:
        _VtRespondF(self, "\x1b[4;%d;%dt", self.screen_size.y * 16, self.screen_size.x * 8); // Report pixel size (estimate)
        break;
      case 18:
        _VtRespondF(self, "\x1b[8;%d;%dt", (int)self.screen_size.y, (int)self.screen_size.x); // Report chars size
        break;
      case 21:
        _VtRespondF(self, "\x1b]l%s\x1b\\", self.title.c_str()); // Report title
        break;
      }
      _VtReset(self);
    } else if (byte == 'r') { /* DECSTBM — Set Top and Bottom Margins */
      if (!self.state.is_private) {
        I64 top = (self.state.n == 0) ? 1 : self.state.n;
        I64 bot = (self.state.m == 0) ? self.screen_size.y : self.state.m;
        top = Math::Clamp<I64>(top - 1, 0, self.screen_size.y - 1);
        bot = Math::Clamp<I64>(bot - 1, 0, self.screen_size.y - 1);
        if (top < bot) {
          self.scroll_top = top;
          self.scroll_bottom = bot;
        }
        self.cursor = {0, 0};
      }
      _VtReset(self);
    } else if (byte == 'L') { /* Insert Line */
      if (self.state.n == 0) self.state.n = 1;
      I64 count = self.state.n;
      for (I64 i = 0; i < count; i++) {
        if (self.cursor.y < self.screen_size.y) {
          auto it = self.screen.begin() + self.cursor.y * self.screen_size.x;
          self.screen.insert(it, self.screen_size.x, VtWindow::Cell{});
          self.screen.resize(self.screen_size.x * self.screen_size.y);
        }
      }
      _VtReset(self);
    } else if (byte == 'c') { /* Device Attributes (DA) */
      if (self.state.is_gt) {
        /* Secondary DA (CSI > c) — respond as xterm */
        _VtRespondF(self, "\x1b[>41;0;0c");
      } else {
        /* Primary DA — respond as VT100 / VT220: CSI ? 1 ; 2 c */
        _VtRespondF(self, "\x1b[?1;2c");
      }
      _VtReset(self);
    } else if (byte == 'n') { /* Device Status Report (DSR) */
      switch (self.state.n) {
      case 5: /* Status Report - respond with CSI 0 n */
        _VtRespondF(self, "\x1b[0n");
        break;
      case 6: /* Report Cursor Position - respond with CSI r ; c R */
        _VtRespondF(self, "\x1b[%d;%dR", self.cursor.y+1, self.cursor.x+1);
        break;
      default:
        Doctor::LogWarning("VtWindow: Unhandled CSI %d n", (int)self.state.n);
        break;
      }
      _VtReset(self);
    } else if (byte >= 0x40 && byte <= 0x7E) {
      Doctor::LogWarning("Unhandled CSI sequence ending with char '%c'", byte);
      _VtReset(self);
    } else {
      Doctor::LogWarning("Unhandled CSI byte %d", byte);
      _VtReset(self);
    }
    break;
  }
}

VtWindow::VtWindow(I16 width, I16 height)
{
  Doctor::LogInfo("Creating VtWindow: %dx%d", (int)width, (int)height);
  this->screen_size = {width, height};
  this->screen.resize(width*height);
  this->scroll_top = 0;
  this->scroll_bottom = height > 0 ? height - 1 : 0;
}

auto VtWindow::Write(std::span<U8> bytes) -> void
{
  for (auto byte : bytes) {
    _VtFeed(*this, byte);
  }
}

void VtWindow::Resize(I16 width, I16 height)
{
  std::vector<Cell> new_screen;
  new_screen.resize(width*height);

  for (I16 x=0; x<Math::Min<I64>(width, this->screen_size.x); x++)
    for (I16 y=0; y<Math::Min<I64>(height, this->screen_size.y); y++) {
      new_screen[x+y*width] = this->screen[x+y*this->screen_size.x];
    }

  // If the scroll region covered the full old screen, expand it to the new full screen
  bool was_full = (this->scroll_bottom == this->screen_size.y - 1);
  this->screen_size = {width, height};
  if (width > 0 && height > 0) {
    this->cursor.x = Math::Clamp<I64>(this->cursor.x, 0, width - 1);
    this->cursor.y = Math::Clamp<I64>(this->cursor.y, 0, height - 1);
    if (was_full) {
      this->scroll_bottom = height - 1;
    } else {
      this->scroll_bottom = Math::Clamp<I64>(this->scroll_bottom, 0, height - 1);
    }
    this->scroll_top = Math::Clamp<I64>(this->scroll_top, 0, this->scroll_bottom);
  } else {
    this->cursor = {0, 0};
    this->scroll_top = 0;
    this->scroll_bottom = 0;
  }
  this->screen = new_screen;
}

std::vector<U8> VtWindow::Flush()
{
  auto response = this->response;
  this->response.clear();
  return response;
}