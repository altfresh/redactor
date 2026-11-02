#include "VtWindow.hpp"
#include "Basics/Mem.hpp"
#include "Doctor/Doctor.hpp"
#include "Terminal/TermColor.hpp"
#include <algorithm>
#include <cassert>
#include "Basics/Base64.hpp"

#ifndef REDACTOR_VERSION
#define REDACTOR_VERSION "dev"
#endif

void VtWindow::Screen::Reset(I64 w, I64 h)
{
  w = Math::Max<I64>(w, 0);
  h = Math::Max<I64>(h, 0);
  this->width = w;
  this->cells.assign((UZ)(w * h), Cell{});
  this->rows.resize((UZ)h);
  for (I64 y = 0; y < h; y++) this->rows[(UZ)y] = (I32)y;
}

void VtWindow::Screen::ScrollUp(I64 top, I64 bottom, I64 count)
{
  if (top > bottom || count <= 0) return;
  count = Math::Min<I64>(count, bottom - top + 1);
  std::rotate(this->rows.begin() + top, this->rows.begin() + top + count, this->rows.begin() + bottom + 1);
  for (I64 y = bottom - count + 1; y <= bottom; y++) std::fill_n(this->Row(y), this->width, Cell{});
}

void VtWindow::Screen::ScrollDown(I64 top, I64 bottom, I64 count)
{
  if (top > bottom || count <= 0) return;
  count = Math::Min<I64>(count, bottom - top + 1);
  std::rotate(this->rows.begin() + top, this->rows.begin() + bottom + 1 - count, this->rows.begin() + bottom + 1);
  for (I64 y = top; y < top + count; y++) std::fill_n(this->Row(y), this->width, Cell{});
}

// Scroll the scroll region up by count lines (used for LF at bottom margin and SU)
static void _VtScrollRegionUp(VtWindow &self, int count = 1) {
  int w = self.screen_size.x;
  if (w <= 0 || self.scroll_top > self.scroll_bottom) return;
  count = Math::Clamp<int>(count, 1, (int)(self.scroll_bottom - self.scroll_top + 1));

  if (!self.alt_screen_active && self.scroll_top == 0 && self.scroll_bottom == self.screen_size.y - 1) {
    for (int c = 0; c < count; c++) {
      // At the limit, the oldest row's storage takes the new one.
      std::vector<VtWindow::Cell> row;
      if (self.scrollback_limit > 0 && self.scrollback.size() >= self.scrollback_limit) {
        row = std::move(self.scrollback.front());
        self.scrollback.pop_front();
      }
      const VtWindow::Cell *src = self.screen.Row(c);
      row.assign(src, src + w);
      self.scrollback.push_back(std::move(row));
      self.rows_scrolled++;
      while (self.scrollback.size() > self.scrollback_limit) {
        self.scrollback.pop_front();
      }
    }
  }
  self.screen.ScrollUp(self.scroll_top, self.scroll_bottom, count);
}

// Scroll the scroll region down by count lines (used for reverse-index at top margin and SD)
static void _VtScrollRegionDown(VtWindow &self, int count = 1) {
  I64 w = self.screen_size.x;
  if (w <= 0 || self.scroll_top > self.scroll_bottom) return;
  count = Math::Clamp<int>(count, 1, (int)(self.scroll_bottom - self.scroll_top + 1));
  self.screen.ScrollDown(self.scroll_top, self.scroll_bottom, count);
}

static
Rune _DecodeUtf8(const U8 *buf, int len)
{
  if (len == 1) return buf[0];
  if (len == 2) return ((buf[0] & 0x1F) << 6)  | (buf[1] & 0x3F);
  if (len == 3) return ((buf[0] & 0x0F) << 12) | ((buf[1] & 0x3F) << 6)  | (buf[2] & 0x3F);
  return         ((buf[0] & 0x07) << 18) | ((buf[1] & 0x3F) << 12) | ((buf[2] & 0x3F) << 6) | (buf[3] & 0x3F);
}

// Marks that join the character before them into one cluster: combining
// marks (Mn, Me), the joiners, variation selectors, emoji skin tones, tags.
static bool _IsExtend(Rune r)
{
  if (r < 0x0300) return false;
  return (r <= 0x036F) ||
         (r >= 0x0483 && r <= 0x0489) ||
         (r >= 0x0591 && r <= 0x05BD) || r == 0x05BF || r == 0x05C1 || r == 0x05C2 || r == 0x05C4 || r == 0x05C5 || r == 0x05C7 ||
         (r >= 0x0610 && r <= 0x061A) || (r >= 0x064B && r <= 0x065F) || r == 0x0670 ||
         (r >= 0x06D6 && r <= 0x06DC) || (r >= 0x06DF && r <= 0x06E4) || r == 0x06E7 || r == 0x06E8 || (r >= 0x06EA && r <= 0x06ED) ||
         (r >= 0x0900 && r <= 0x0902) || r == 0x093A || r == 0x093C || (r >= 0x0941 && r <= 0x0948) || r == 0x094D ||
         (r >= 0x0951 && r <= 0x0957) || r == 0x0962 || r == 0x0963 ||
         r == 0x0E31 || (r >= 0x0E34 && r <= 0x0E3A) || (r >= 0x0E47 && r <= 0x0E4E) ||
         (r >= 0x1AB0 && r <= 0x1AFF) || (r >= 0x1DC0 && r <= 0x1DFF) ||
         r == 0x200C || r == 0x200D ||
         (r >= 0x20D0 && r <= 0x20FF) ||
         r == 0x3099 || r == 0x309A ||
         (r >= 0xFE00 && r <= 0xFE0F) || (r >= 0xFE20 && r <= 0xFE2F) ||
         (r >= 0x1F3FB && r <= 0x1F3FF) ||
         (r >= 0xE0020 && r <= 0xE007F) || (r >= 0xE0100 && r <= 0xE01EF);
}

// Emoji that a ZWJ (U+200D) joins to the one before it (👩‍💻).
static bool _IsPictographic(Rune r)
{
  return r == 0x00A9 || r == 0x00AE || r == 0x203C || r == 0x2049 || r == 0x2122 || r == 0x2139 ||
         (r >= 0x2194 && r <= 0x21AA) || (r >= 0x231A && r <= 0x23FF) || r == 0x24C2 ||
         (r >= 0x25AA && r <= 0x25FE) || (r >= 0x2600 && r <= 0x27BF) || r == 0x2934 || r == 0x2935 ||
         (r >= 0x2B05 && r <= 0x2B55) || r == 0x3030 || r == 0x303D || r == 0x3297 || r == 0x3299 ||
         (r >= 0x1F000 && r <= 0x1FAFF);
}

// Regional indicators: two make a flag.
static bool _IsRegional(Rune r) { return r >= 0x1F1E6 && r <= 0x1F1FF; }

static int _RuneWidth(Rune r)
{
  if (r == 0 || r < 0x20 || (r >= 0x7F && r < 0xA0)) return 0;
  // Joining marks take no column (emoji skin tones do: they're emoji too)
  if (_IsExtend(r) && !(r >= 0x1F3FB && r <= 0x1F3FF)) return 0;
  // Zero-width / combining characters
  if (r >= 0x0300 && r <= 0x036F) return 0;
  if (r >= 0x1DC0 && r <= 0x1DFF) return 0;
  if (r >= 0x200B && r <= 0x200F) return 0;
  if (r >= 0x202A && r <= 0x202E) return 0;
  if (r >= 0x2060 && r <= 0x206F) return 0;
  if (r >= 0xFE00 && r <= 0xFE0F) return 0;
  if (r >= 0xE0100 && r <= 0xE01EF) return 0;

  // Double-width ranges (CJK & Emojis)
  if (r >= 0x1100 &&
      (r <= 0x115F ||
       r == 0x2329 || r == 0x232A ||
       (r >= 0x2E80 && r <= 0xA4CF && r != 0x303F) ||
       (r >= 0xAC00 && r <= 0xD7A3) ||
       (r >= 0xF900 && r <= 0xFAFF) ||
       (r >= 0xFE10 && r <= 0xFE19) ||
       (r >= 0xFE30 && r <= 0xFE6F) ||
       (r >= 0xFF01 && r <= 0xFF60) ||
       (r >= 0xFFE0 && r <= 0xFFE6) ||
       (r >= 0x1F000 && r <= 0x1FAFF) ||
       (r >= 0x20000 && r <= 0x3FFFD))) {
    return 2;
  }
  return 1;
}

static
void _VtSetCell(VtWindow &self, Vector2i cursor, Rune rune, U16 attrs = 0)
{
  if (cursor.y < 0 || cursor.y >= self.screen_size.y) return;
  if (cursor.x < 0 || cursor.x >= self.screen_size.x) return;

  VtWindow::Cell &cell = self.screen[cursor.x+cursor.y*self.screen_size.x];
  U16 marks = cell.attrs & VtWindow::ATTR_MARKS;
  cell = {rune, self.bg, self.fg, (U16)(attrs | marks), (attrs & VtWindow::ATTR_UNDERLINE_MASK) ? self.ul : TermColor{}};
}

// DEC Special Graphics ("ESC ( 0"), 0x5F-0x7E: the line drawing set that
// tmux, mc and dialog draw boxes with. Same table as xterm's.
static const Rune DEC_GRAPHICS[32] = {
  0x00A0, 0x25C6, 0x2592, 0x2409, 0x240C, 0x240D, 0x240A, 0x00B0, // _ ` a b c d e f
  0x00B1, 0x2424, 0x240B, 0x2518, 0x2510, 0x250C, 0x2514, 0x253C, // g h i j k l m n
  0x23BA, 0x23BB, 0x2500, 0x23BC, 0x23BD, 0x251C, 0x2524, 0x2534, // o p q r s t u v
  0x252C, 0x2502, 0x2264, 0x2265, 0x03C0, 0x2260, 0x00A3, 0x00B7, // w x y z { | } ~
};

// A printable ASCII byte as the character set in use draws it.
static Rune _VtCharsetRune(VtWindow &self, U8 byte)
{
  if (self.charsets[self.charset_shift] == '0' && byte >= 0x5F && byte <= 0x7E) {
    return DEC_GRAPHICS[byte - 0x5F];
  }
  return byte;
}

// Marks the cursor's row as running on into the next one.
static void _VtMarkWrapped(VtWindow &self)
{
  I64 w = self.screen_size.x;
  if (w <= 0 || self.cursor.y < 0 || self.cursor.y >= self.screen_size.y) return;
  self.screen[(self.cursor.y + 1) * w - 1].attrs |= VtWindow::ATTR_WRAPPED;
}

// count blank cells at the cursor, pushing the rest of its row right (what
// falls off the end goes): ICH, and printing in insert mode.
static void _VtInsertBlanks(VtWindow &self, I64 count)
{
  I64 y = self.cursor.y, w = self.screen_size.x;
  if (y < 0 || y >= self.screen_size.y) return;
  for (I64 x = w - 1; x >= self.cursor.x; x--) {
    if (x - count >= self.cursor.x) {
      self.screen[x + y * w] = self.screen[(x - count) + y * w];
    } else {
      self.screen[x + y * w] = { ' ', self.bg, self.fg, 0 };
    }
  }
}

// The cluster id for `text` (a new one if it hasn't been seen); 0 when the
// table is full.
static Rune _VtCluster(VtWindow &self, const std::u32string &text)
{
  if (auto it = self.cluster_ids.find(text); it != self.cluster_ids.end()) return it->second;
  if (self.clusters.size() >= VtWindow::MAX_CLUSTERS) return 0;
  Rune id = VtWindow::CLUSTER_BASE + (Rune)self.clusters.size();
  self.clusters.push_back(text);
  self.cluster_ids.emplace(text, id);
  return id;
}

// Joins `rune` to the character printed just before it (the cursor hasn't
// moved since, nor the screen scrolled) when it continues that grapheme
// cluster: a combining mark, an emoji after a ZWJ, a flag's second half.
// The cluster takes as many columns as its parts would (wcwidth's count,
// what shells and editors expect): an emoji joined on adds its two.
static bool _VtJoinCluster(VtWindow &self, Rune rune, int w)
{
  Vector2i at = self.cluster_cell;
  if (at.x < 0 || !(self.cursor == self.cluster_cursor) || self.wrap_next != self.cluster_wrap ||
      self.rows_scrolled != self.cluster_scrolled || at.y >= self.screen_size.y || at.x >= self.screen_size.x) {
    return false;
  }
  VtWindow::Cell &cell = self.screen[(UZ)(at.x + at.y * self.screen_size.x)];
  if (cell.rune == 0 || cell.rune == ' ') return false;
  std::u32string text = self.CellText(cell.rune);
  bool join = _IsExtend(rune) || (text.back() == 0x200D && _IsPictographic(rune)) ||
              (_IsRegional(rune) && text.size() == 1 && _IsRegional((Rune)text[0]));
  if (!join) return false;
  text += (char32_t)rune;
  Rune id = _VtCluster(self, text);
  if (!id) return w == 0; // table full: a mark is dropped, anything else printed
  cell.rune = id;
  for (int i = 0; i < w && !self.wrap_next; i++) {
    _VtSetCell(self, self.cursor, 0, self.attrs);
    if (self.cursor.x + 1 >= self.screen_size.x) {
      self.cursor.x = self.screen_size.x - 1;
      if (self.auto_wrap) self.wrap_next = true;
    } else {
      self.cursor.x += 1;
    }
  }
  self.cluster_cursor = self.cursor;
  self.cluster_wrap = self.wrap_next;
  return true;
}

static
void _VtPrintRune(VtWindow &self, Rune rune)
{
  int w = _RuneWidth(rune);
  if (_VtJoinCluster(self, rune, w)) return;
  if (w == 0) return;

  // Handle deferred autowrap
  if (self.wrap_next) {
    _VtMarkWrapped(self);
    self.cursor.x = 0;
    if (self.cursor.y == self.scroll_bottom) {
      _VtScrollRegionUp(self);
    } else {
      self.cursor.y = Math::Min<I64>(self.cursor.y + 1, self.screen_size.y - 1);
    }
    self.wrap_next = false;
  }

  // If a double-width character doesn't fit in the last column, wrap first
  if (w == 2 && self.cursor.x >= self.screen_size.x - 1) {
    if (self.auto_wrap) {
      _VtSetCell(self, self.cursor, ' ', self.attrs);
      _VtMarkWrapped(self);
      self.cursor.x = 0;
      if (self.cursor.y == self.scroll_bottom) {
        _VtScrollRegionUp(self);
      } else {
        self.cursor.y = Math::Min<I64>(self.cursor.y + 1, self.screen_size.y - 1);
      }
    }
  }

  if (self.insert_mode) _VtInsertBlanks(self, w);
  _VtSetCell(self, self.cursor, rune, self.attrs);
  self.last_printed_rune = rune;
  self.cluster_cell = self.cursor;

  if (w == 2) {
    if (self.cursor.x + 1 < self.screen_size.x) {
      _VtSetCell(self, {self.cursor.x + 1, self.cursor.y}, 0, self.attrs);
    }
    if (self.cursor.x + 2 >= self.screen_size.x) {
      self.cursor.x = self.screen_size.x - 1;
      if (self.auto_wrap) {
        self.wrap_next = true;
      }
    } else {
      self.cursor.x += 2;
    }
  } else {
    if (self.cursor.x + 1 >= self.screen_size.x) {
      self.cursor.x = self.screen_size.x - 1;
      if (self.auto_wrap) {
        self.wrap_next = true;
      }
    } else {
      self.cursor.x += 1;
    }
  }
  self.cluster_cursor = self.cursor;
  self.cluster_wrap = self.wrap_next;
  self.cluster_scrolled = self.rows_scrolled;
}

auto VtWindow::CellText(Rune rune) const -> std::u32string
{
  if (rune >= CLUSTER_BASE && (UZ)(rune - CLUSTER_BASE) < clusters.size()) return clusters[(UZ)(rune - CLUSTER_BASE)];
  return std::u32string(1, (char32_t)rune);
}

auto VtWindow::BaseRune(Rune rune) const -> Rune
{
  if (rune >= CLUSTER_BASE && (UZ)(rune - CLUSTER_BASE) < clusters.size()) return (Rune)clusters[(UZ)(rune - CLUSTER_BASE)][0];
  return rune;
}

auto VtWindow::AppendUtf8(Rune rune, std::string &out) const -> void
{
  auto put = [&](U32 r) {
    if (r < 0x80) {
      out += (char)r;
    } else if (r < 0x800) {
      out += (char)(0xC0 | (r >> 6));
      out += (char)(0x80 | (r & 0x3F));
    } else if (r < 0x10000) {
      out += (char)(0xE0 | (r >> 12));
      out += (char)(0x80 | ((r >> 6) & 0x3F));
      out += (char)(0x80 | (r & 0x3F));
    } else {
      out += (char)(0xF0 | (r >> 18));
      out += (char)(0x80 | ((r >> 12) & 0x3F));
      out += (char)(0x80 | ((r >> 6) & 0x3F));
      out += (char)(0x80 | (r & 0x3F));
    }
  };
  if (rune >= CLUSTER_BASE && (UZ)(rune - CLUSTER_BASE) < clusters.size()) {
    for (char32_t c : clusters[(UZ)(rune - CLUSTER_BASE)]) put((U32)c);
  } else {
    put((U32)rune);
  }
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
  if (self.osc_buf.capacity() > 65536) self.osc_buf.shrink_to_fit(); // after a big OSC 52
}

static void _VtRespondF(VtWindow &self, const char *response, ...);
static auto _HexDecode(std::string_view hex, std::string &out) -> bool;
static auto _HexDecodeByte(std::string_view hex, std::string &out) -> bool { return hex.size() == 2 && _HexDecode(hex, out); }

// The colour of palette entry `index` (0-15 the scheme's, 16-255 xterm's).
static auto _VtPaletteRgb(const VtWindow &self, int index) -> Rgba
{
  if (index < 8) return self.colors.dark[index];
  if (index < 16) return self.colors.light[index - 8];
  return TermColor::From256(index).rgb;
}

// An OSC colour reply: "rgb:rrrr/gggg/bbbb", each channel's byte twice,
// ended as the query was (BEL or ST).
static void _VtRespondColor(VtWindow &self, const char *prefix, Rgba c)
{
  int r = (int)(c >> 24) & 0xFF, g = (int)(c >> 16) & 0xFF, b = (int)(c >> 8) & 0xFF;
  _VtRespondF(self, "\x1b]%srgb:%02x%02x/%02x%02x/%02x%02x%s", prefix, r, r, g, g, b, b,
              self.state.osc_bel ? "\x07" : "\x1b\\");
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

  if (self.state.osc_overflow && num_str != "0" && num_str != "2") return; // cut short: not what was meant
  if (num_str == "0" || num_str == "2") {
    self.title = std::string(arg_str);
  } else if (num_str == "7") {
    // file://host/path, the path percent-encoded
    std::string_view url = arg_str;
    if (url.substr(0, 7) != "file://") return;
    url = url.substr(7);
    size_t slash = url.find('/');
    if (slash == std::string_view::npos) return;
    std::string path;
    for (size_t i = slash; i < url.size(); i++) {
      std::string decoded;
      if (url[i] == '%' && i + 2 < url.size() && _HexDecodeByte(url.substr(i + 1, 2), decoded)) {
        path += decoded;
        i += 2;
      } else {
        path += url[i];
      }
    }
    self.cwd_host = std::string(url.substr(0, slash));
    self.cwd = path;
  } else if (num_str == "52") {
    // OSC 52 ; targets ; base64: onto the clipboard. "?" asks to read it,
    // which isn't allowed (a program could read whatever was copied).
    size_t semi = arg_str.find(';');
    if (semi == std::string_view::npos) return;
    std::string_view targets = arg_str.substr(0, semi), data = arg_str.substr(semi + 1);
    if (data == "?") return;
    auto bytes = Base64::Decode(data);
    if (!bytes) return;
    std::string text(bytes->begin(), bytes->end());
    bool primary = targets.find('p') != std::string_view::npos;
    bool clipboard = targets.empty() || targets.find_first_of("cs01234567") != std::string_view::npos;
    if (clipboard) self.clipboard_writes.push_back({'c', text});
    if (primary) self.clipboard_writes.push_back({'p', text});
  } else if (num_str == "133") {
    // Shell integration: A a prompt starts, C a command's output does (B the
    // command line, D its end, aren't needed).
    if (arg_str.empty() || self.cursor.y < 0 || self.cursor.y >= self.screen_size.y || self.screen_size.x <= 0) return;
    U16 mark = arg_str[0] == 'A' ? VtWindow::ATTR_PROMPT : arg_str[0] == 'C' ? VtWindow::ATTR_OUTPUT : 0;
    if (mark) self.screen[(UZ)(self.cursor.y * self.screen_size.x)].attrs |= mark;
  } else if (num_str == "9") {
    // iTerm2's notification. "9;4;..." (progress) and the other "9;n;"
    // ones are ConEmu's, not notifications.
    size_t digits = 0;
    while (digits < arg_str.size() && arg_str[digits] >= '0' && arg_str[digits] <= '9') digits++;
    if (digits > 0 && digits < arg_str.size() && arg_str[digits] == ';') return;
    if (!arg_str.empty() && self.notifications.size() < 16) self.notifications.push_back({"", std::string(arg_str)});
  } else if (num_str == "777") {
    // 777 ; notify ; title ; body (rxvt, foot, Ghostty)
    if (arg_str.substr(0, 7) != "notify;") return;
    std::string_view rest = arg_str.substr(7);
    size_t semi = rest.find(';');
    std::string title(rest.substr(0, semi));
    std::string body = semi == std::string_view::npos ? "" : std::string(rest.substr(semi + 1));
    if (self.notifications.size() < 16) self.notifications.push_back({title, body});
  } else if (num_str == "4") {
    // OSC 4 ; index ; spec [; index ; spec ...]: a "?" spec asks for the
    // colour. Setting the palette isn't supported; those pairs are skipped.
    std::string_view rest = arg_str;
    while (!rest.empty()) {
      size_t a = rest.find(';');
      if (a == std::string_view::npos) break;
      std::string_view idx = rest.substr(0, a);
      rest = rest.substr(a + 1);
      size_t b = rest.find(';');
      std::string_view spec = rest.substr(0, b);
      rest = b == std::string_view::npos ? std::string_view() : rest.substr(b + 1);
      int index = 0;
      bool ok = !idx.empty() && idx.size() <= 3;
      for (char ch : idx) {
        if (ch < '0' || ch > '9') ok = false;
        else index = index * 10 + (ch - '0');
      }
      if (ok && index <= 255 && spec == "?") {
        char prefix[16];
        snprintf(prefix, sizeof(prefix), "4;%d;", index);
        _VtRespondColor(self, prefix, _VtPaletteRgb(self, index));
      }
    }
  } else if (num_str == "10" || num_str == "11" || num_str == "12") {
    // OSC 10 / 11 / 12 ; ?: the text, background and cursor colours. Further
    // arguments go to the next ones (OSC 10 ; ? ; ? asks for 10 and 11).
    int which = num_str[1] - '0' + 10;
    std::string_view rest = arg_str;
    while (which <= 12) {
      size_t a = rest.find(';');
      std::string_view spec = rest.substr(0, a);
      if (spec == "?") {
        Rgba c = which == 11 ? self.colors.background : self.colors.default_text;
        char prefix[8];
        snprintf(prefix, sizeof(prefix), "%d;", which);
        _VtRespondColor(self, prefix, c);
      }
      if (a == std::string_view::npos) break;
      rest = rest.substr(a + 1);
      which++;
    }
  }
}

// The SGR parameters of a colour: base 30 the text's, 40 the background's,
// 58 the underline's. Empty for the default.
static auto _VtSgrColor(const TermColor &c, int base) -> std::string
{
  char buf[32];
  if (c.kind == TermColor::Kind::TEXT) return "";
  if (c.kind == TermColor::Kind::RGB) {
    snprintf(buf, sizeof(buf), ";%d:2::%d:%d:%d", base == 58 ? 58 : base + 8,
             (int)(c.rgb >> 24) & 0xFF, (int)(c.rgb >> 16) & 0xFF, (int)(c.rgb >> 8) & 0xFF);
  } else if (base == 58) {
    snprintf(buf, sizeof(buf), ";58:5:%d", (int)c.kind - 1 + (c.is_bright ? 8 : 0));
  } else {
    snprintf(buf, sizeof(buf), ";%d", base + (c.is_bright ? 60 : 0) + (int)c.kind - 1);
  }
  return buf;
}

// The printing pen as SGR parameters ("0;1;31"), for DECRQSS.
static auto _VtSgrState(const VtWindow &self) -> std::string
{
  std::string out = "0";
  U16 a = self.attrs;
  if (a & VtWindow::ATTR_BOLD) out += ";1";
  if (a & VtWindow::ATTR_DIM) out += ";2";
  if (a & VtWindow::ATTR_ITALIC) out += ";3";
  switch (VtWindow::UnderlineOf(a)) {
  case VtWindow::Underline::None: break;
  case VtWindow::Underline::Single: out += ";4"; break;
  default: out += ";4:" + std::to_string((int)VtWindow::UnderlineOf(a)); break;
  }
  if (a & VtWindow::ATTR_BLINK) out += ";5";
  if (a & VtWindow::ATTR_REVERSE) out += ";7";
  if (a & VtWindow::ATTR_INVISIBLE) out += ";8";
  if (a & VtWindow::ATTR_STRIKE) out += ";9";
  if (a & VtWindow::ATTR_OVERLINE) out += ";53";
  out += _VtSgrColor(self.fg, 30);
  out += _VtSgrColor(self.bg, 40);
  out += _VtSgrColor(self.ul, 58);
  return out;
}

static auto _HexDecode(std::string_view hex, std::string &out) -> bool
{
  if (hex.size() % 2) return false;
  out.clear();
  for (size_t i = 0; i < hex.size(); i += 2) {
    int v = 0;
    for (size_t k = i; k < i + 2; k++) {
      char ch = hex[k];
      int d = ch >= '0' && ch <= '9' ? ch - '0' : ch >= 'a' && ch <= 'f' ? ch - 'a' + 10 : ch >= 'A' && ch <= 'F' ? ch - 'A' + 10 : -1;
      if (d < 0) return false;
      v = v * 16 + d;
    }
    out += (char)v;
  }
  return true;
}

static auto _HexEncode(std::string_view s) -> std::string
{
  static const char *DIGITS = "0123456789ABCDEF";
  std::string out;
  for (unsigned char ch : s) {
    out += DIGITS[ch >> 4];
    out += DIGITS[ch & 15];
  }
  return out;
}

// What XTGETTCAP answers: terminfo capabilities in terminfo's own
// notation, as foot and kitty send them. nullptr value: a boolean one.
struct _VtTermcap { const char *name; const char *value; };
static const _VtTermcap VT_TERMCAPS[] = {
  {"TN", "xterm-256color"},
  {"Co", "256"},
  {"colors", "256"},
  {"RGB", nullptr},
  {"Tc", nullptr},
  {"Su", nullptr},
  {"Smulx", "\\E[4:%p1%dm"},
  {"Setulc", "\\E[58:2::%p1%{65536}%/%d:%p1%{256}%/%{255}%&%d:%p1%{255}%&%dm"},
  {"Ss", "\\E[%p1%d q"},
  {"Se", "\\E[2 q"},
  {"Sync", "\\E[?2026%?%p1%{1}%-%tl%eh%;"},
  {"BE", "\\E[?2004h"},
  {"BD", "\\E[?2004l"},
  {"PS", "\\E[200~"},
  {"PE", "\\E[201~"},
  {"fsl", "^G"},
  {"tsl", "\\E]2;"},
};

// A DCS that ended: XTGETTCAP (DCS + q hex-names ST) and DECRQSS
// (DCS $ q setting ST) are answered.
static void _VtHandleDcs(VtWindow &self)
{
  std::string_view s = self.osc_buf;
  if (s.substr(0, 2) == "+q") {
    // One reply a name: 1 and its value (hex) if we have it, 0 if not.
    std::string_view rest = s.substr(2);
    while (!rest.empty()) {
      size_t semi = rest.find(';');
      std::string_view hex = rest.substr(0, semi);
      rest = semi == std::string_view::npos ? std::string_view() : rest.substr(semi + 1);
      std::string name;
      const _VtTermcap *found = nullptr;
      if (_HexDecode(hex, name)) {
        for (auto &cap : VT_TERMCAPS) {
          if (name == cap.name) found = &cap;
        }
      }
      std::string hex_s(hex);
      if (!found) {
        _VtRespondF(self, "\x1bP0+r%s\x1b\\", hex_s.c_str());
      } else if (!found->value) {
        _VtRespondF(self, "\x1bP1+r%s\x1b\\", hex_s.c_str());
      } else {
        _VtRespondF(self, "\x1bP1+r%s=%s\x1b\\", hex_s.c_str(), _HexEncode(found->value).c_str());
      }
    }
  } else if (s.substr(0, 2) == "$q") {
    std::string_view what = s.substr(2);
    std::string value;
    if (what == "m") {
      value = _VtSgrState(self) + "m";
    } else if (what == "r") {
      value = std::to_string(self.scroll_top + 1) + ";" + std::to_string(self.scroll_bottom + 1) + "r";
    } else if (what == " q") {
      int n = 0;
      if (self.cursor_style_set) n = (int)self.cursor_style * 2 + (self.cursor_blink ? 1 : 2);
      value = std::to_string(n) + " q";
    } else if (what == "\"p") {
      value = "64;1\"p"; // DECSCL: VT400-level, 7-bit controls
    }
    if (value.empty()) {
      _VtRespondF(self, "\x1bP0$r\x1b\\");
    } else {
      _VtRespondF(self, "\x1bP1$r%s\x1b\\", value.c_str());
    }
  }
}

// `width` columns of tab stops, every 8 columns from column `from` on.
static void _VtDefaultTabStops(VtWindow &self, I64 from, I64 width)
{
  self.tab_stops.resize((UZ)Math::Max<I64>(width, 0));
  for (I64 x = Math::Max<I64>(from, 0); x < (I64)self.tab_stops.size(); x++) {
    self.tab_stops[(UZ)x] = x > 0 && x % 8 == 0;
  }
}

// HT / CHT: to the `count`th next tab stop, or the last column. CBT
// (count < 0): back to the previous ones, or the first.
static void _VtTab(VtWindow &self, I64 count)
{
  I64 last = self.screen_size.x - 1;
  if (last < 0) return;
  I64 x = Math::Clamp<I64>(self.cursor.x, 0, last);
  for (; count > 0 && x < last; count--) {
    do x++; while (x < last && !self.tab_stops[(UZ)x]);
  }
  for (; count < 0 && x > 0; count++) {
    do x--; while (x > 0 && !self.tab_stops[(UZ)x]);
  }
  self.cursor.x = x;
  self.wrap_next = false;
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
      self.wrap_next = false;
      if (self.cursor.y == self.scroll_bottom) {
        _VtScrollRegionUp(self);
      } else {
        self.cursor.y = Math::Min<I64>(self.cursor.y + 1, self.screen_size.y - 1);
      }
    } else if (byte == '\r') {
      self.wrap_next = false;
      self.cursor.x = 0;
    } else if (byte == '\t') {
      _VtTab(self, 1);
    } else if (byte >= ' ') {
      _VtPrintRune(self, _VtCharsetRune(self, byte));
    } else if (byte == 0x0E) { /* SO: G1 */
      self.charset_shift = 1;
    } else if (byte == 0x0F) { /* SI: G0 */
      self.charset_shift = 0;
    } else if (byte == '\b') {
      self.wrap_next = false;
      if (self.cursor.x > 0) {
        self.cursor.x -= 1;
      }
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
  self.wrap_next = false;
}

// How many params after i are its ':' sub-parameters (38:2::r:g:b).
static int _VtSubParams(VtWindow &self, int i)
{
  int count = 0;
  while (i + 1 + count <= self.state.nums_i && i + 1 + count < 16 &&
         (self.state.colon_mask & (1u << (i + 1 + count)))) {
    count++;
  }
  return count;
}

// An extended color (SGR 38, 48 or 58) starting at param i, in either form:
// "38;5;n" / "38;2;r;g;b" with ';', or "38:5:n" / "38:2:cs:r:g:b" /
// "38:2:r:g:b" with ':'. `skip` is how many params after i it took.
static bool _VtExtendedColor(VtWindow &self, int i, bool is_bg, TermColor &out, int &skip)
{
  const I64 *nums = self.state.nums;
  int subs = _VtSubParams(self, i);
  if (subs > 0) {
    skip = subs;
    if (nums[i+1] == 5 && subs >= 2) {
      out = TermColor::From256((int)nums[i+2], is_bg);
      return true;
    }
    if (nums[i+1] == 2 && subs >= 4) {
      int first = i + 2 + (subs >= 5 ? 1 : 0); // 5 or more: a color space id comes first
      out = TermColor::FromRgb((U8)nums[first], (U8)nums[first+1], (U8)nums[first+2], is_bg);
      return true;
    }
    return false;
  }
  if (i + 1 <= self.state.nums_i) {
    if (nums[i+1] == 5 && i + 2 <= self.state.nums_i) {
      out = TermColor::From256((int)nums[i+2], is_bg);
      skip = 2;
      return true;
    }
    if (nums[i+1] == 2 && i + 4 <= self.state.nums_i) {
      out = TermColor::FromRgb((U8)nums[i+2], (U8)nums[i+3], (U8)nums[i+4], is_bg);
      skip = 4;
      return true;
    }
  }
  return false;
}

static void _VtSetUnderline(VtWindow &self, int style)
{
  self.attrs = (U16)((self.attrs & ~VtWindow::ATTR_UNDERLINE_MASK) | (style << VtWindow::ATTR_UNDERLINE_SHIFT));
}

static
void _VtSetColorArg(VtWindow &self, int i, int &skip)
{
  skip = 0;
  int arg = (int)self.state.nums[i];
  TermColor color;

  switch (arg) {
  case 0:
    self.bg = {};
    self.fg = {};
    self.ul = {};
    self.attrs = 0;
    break;
  case 1:
    self.attrs |= VtWindow::ATTR_BOLD;
    break;
  case 2:
    self.attrs |= VtWindow::ATTR_DIM;
    break;
  case 22: /* Neither bold nor faint */
    self.attrs &= ~(VtWindow::ATTR_BOLD | VtWindow::ATTR_DIM);
    break;
  case 3:
    self.attrs |= VtWindow::ATTR_ITALIC;
    break;
  case 23:
    self.attrs &= ~VtWindow::ATTR_ITALIC;
    break;
  case 4: { /* Underline; 4:n picks the style (4:0 is off) */
    int style = 1;
    if (_VtSubParams(self, i) >= 1) style = (int)Math::Clamp<I64>(self.state.nums[i + 1], 0, 5);
    _VtSetUnderline(self, style);
    break;
  }
  case 21: /* Double underline (ECMA-48; kitty, foot, VTE) */
    _VtSetUnderline(self, 2);
    break;
  case 24:
    _VtSetUnderline(self, 0);
    break;
  case 5:
  case 6:
    self.attrs |= VtWindow::ATTR_BLINK;
    break;
  case 25:
    self.attrs &= ~VtWindow::ATTR_BLINK;
    break;
  case 8:
    self.attrs |= VtWindow::ATTR_INVISIBLE;
    break;
  case 28:
    self.attrs &= ~VtWindow::ATTR_INVISIBLE;
    break;
  case 9:
    self.attrs |= VtWindow::ATTR_STRIKE;
    break;
  case 29:
    self.attrs &= ~VtWindow::ATTR_STRIKE;
    break;
  case 53:
    self.attrs |= VtWindow::ATTR_OVERLINE;
    break;
  case 55:
    self.attrs &= ~VtWindow::ATTR_OVERLINE;
    break;
  case 7: /* Reverse video */
    self.attrs |= VtWindow::ATTR_REVERSE;
    break;
  case 27:
    self.attrs &= ~VtWindow::ATTR_REVERSE;
    break;
  case 38: /* Extended FG */
    if (_VtExtendedColor(self, i, false, color, skip)) self.fg = color;
    break;
  case 48: /* Extended BG */
    if (_VtExtendedColor(self, i, true, color, skip)) self.bg = color;
    break;
  case 58: /* Underline colour */
    if (_VtExtendedColor(self, i, false, color, skip)) self.ul = color;
    break;
  case 59:
    self.ul = {};
    break;
  case 39:
    self.fg = {};
    break;
  case 49:
    self.bg = {};
    break;
  default:
    if ((arg >= 30 && arg <= 37) || (arg >= 40 && arg <= 47) ||
        (arg >= 90 && arg <= 97) || (arg >= 100 && arg <= 107)) {
      color = TermColor::FromColorCode(arg);
      if (color.is_background)
        self.bg = color;
      else
        self.fg = color;
    }
    // Other codes (fonts, frames...) leave everything alone.
    break;
  }
  // Sub-parameters of a code (4:3, a curly underline) are part of it.
  if (skip == 0) skip = _VtSubParams(self, i);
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
          _VtPrintRune(self, r);
          self.utf8_pos = 0;
          self.utf8_len = 0;
        }
        return;
      }
      // Cut short: the replacement character, then the byte as itself
      self.utf8_pos = 0;
      self.utf8_len = 0;
      _VtPrintRune(self, 0xFFFD);
    }
    if (byte >= 0xC2 && byte <= 0xF4) { // multi-byte start
      self.utf8_buf[0] = byte;
      self.utf8_pos = 1;
      self.utf8_len = (byte < 0xE0) ? 2 : (byte < 0xF0) ? 3 : 4;
      return;
    }
    // A byte no UTF-8 character starts with: a continuation byte on its
    // own, or 0xC0, 0xC1, 0xF5-0xFF. It printed as a Latin-1 character.
    // (0x9B and 0x9D stay the 8-bit CSI and OSC.)
    if (byte >= 0x80 && byte != 0x9B && byte != 0x9D && (byte <= 0xC1 || byte >= 0xF5)) {
      _VtPrintRune(self, 0xFFFD);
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
    } else if (byte == 'P' || byte == 'X' || byte == '^' || byte == '_' || byte == 'k') {
      /* DCS, SOS, PM, APC: up to ST; a DCS's start is kept. ESC k: screen's
         window name (ranger sends it under any terminal), skipped too: as a
         title it'd outlast the program, which renames only a multiplexer back. */
      self.state.kind = VtState::Kind::STRING;
      self.state.string_kind = byte;
      self.osc_buf.clear();
      self.feed.clear();
    } else if (byte == 'H') { // HTS: a tab stop at the cursor
      if (self.cursor.x >= 0 && self.cursor.x < (I64)self.tab_stops.size()) self.tab_stops[(UZ)self.cursor.x] = 1;
      _VtReset(self);
    } else if (byte >= 0x20 && byte <= 0x2F) {
      /* ESC ( B, ESC ) 0, ESC # 8, ESC % G, ...: the final byte is still to come */
      self.state.intermediate = byte;
      self.state.kind = VtState::Kind::ESCAPE_INTERMEDIATE;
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
      self.wrap_next = false;
      _VtReset(self);
    } else if (byte == 'D') { // Index (IND: scroll down or move cursor down)
      if (self.cursor.y == self.scroll_bottom) {
        _VtScrollRegionUp(self);
      } else if (self.cursor.y < self.screen_size.y - 1) {
        self.cursor.y++;
      }
      self.wrap_next = false;
      _VtReset(self);
    } else if (byte == 'E') { // Next Line (NEL: move to col 0 and down)
      self.cursor.x = 0;
      if (self.cursor.y == self.scroll_bottom) {
        _VtScrollRegionUp(self);
      } else if (self.cursor.y < self.screen_size.y - 1) {
        self.cursor.y++;
      }
      self.wrap_next = false;
      _VtReset(self);
    } else if (byte == 'M') { // Reverse Index (scroll up or move cursor up)
      if (self.cursor.y == self.scroll_top) {
        _VtScrollRegionDown(self);
      } else if (self.cursor.y > 0) {
        self.cursor.y--;
      }
      self.wrap_next = false;
      _VtReset(self);
    } else if (byte == 'c') { // Full Reset (RIS)
      _VtClearScreen(self);
      self.auto_wrap = true;
      self.origin_mode = false;
      self.wrap_next = false;
      self.bg = {};
      self.fg = {};
      self.ul = {};
      self.attrs = 0;
      self.charsets[0] = self.charsets[1] = 'B';
      self.charset_shift = 0;
      self.cursor_style_set = false;
      self.synchronized = false;
      self.insert_mode = false;
      self.app_cursor_keys = false;
      self.focus_reporting = false;
      self.alt_scroll = true;
      self.mouse_tracking = 0;
      self.mouse_reporting = false;
      _VtDefaultTabStops(self, 0, self.screen_size.x);
      self.title_stack.clear();
      self.kitty_keys[0] = {};
      self.kitty_keys[1] = {};
      _VtReset(self);
    } else if (byte == '\\') {
      /* ESC \ - String Terminator */
      _VtReset(self);
    } else {
      _VtReset(self);
    }
    break;
  case VtState::Kind::ESCAPE_INTERMEDIATE:
    if (byte >= 0x20 && byte <= 0x2F) {
      // More intermediates (ESC ( " 4): only the first one matters here
    } else if (byte >= 0x30 && byte <= 0x7E) {
      // SCS: designate a character set to G0 or G1. Others (G2/G3, DOCS)
      // are swallowed with their final byte.
      if (self.state.intermediate == '(') {
        self.charsets[0] = byte;
      } else if (self.state.intermediate == ')') {
        self.charsets[1] = byte;
      } else if (self.state.intermediate == '#' && byte == '8') {
        // DECALN (vttest's screen alignment test): the screen full of E,
        // the margins the whole screen, the cursor home.
        for (auto &c : self.screen) c = {'E'};
        self.scroll_top = 0;
        self.scroll_bottom = self.screen_size.y - 1;
        self.cursor = {0, 0};
        self.wrap_next = false;
      }
      _VtReset(self);
    } else {
      _VtReset(self);
    }
    break;
  case VtState::Kind::STRING:
    // A sixel image or kitty graphics payload can be megabytes: nothing of
    // it is kept.
    self.feed.clear();
    if (byte == '\x1b') {
      self.state.kind = VtState::Kind::STRING_ESCAPE;
    } else if (byte == 0x18 || byte == 0x1A) { /* CAN, SUB: abort */
      _VtReset(self);
    } else if (self.state.string_kind == 'P') {
      // Requests are short; a longer DCS (a sixel image) isn't one.
      if (self.osc_buf.size() < 4096) self.osc_buf += (char)byte;
      else self.state.string_kind = 0;
    }
    break;
  case VtState::Kind::STRING_ESCAPE:
    if (byte == '\\') {
      if (self.state.string_kind == 'P') _VtHandleDcs(self);
      _VtReset(self);
    } else {
      // An ESC not followed by '\\' ends the string and starts a sequence
      _VtReset(self);
      _VtFeed(self, '\x1b');
      _VtFeed(self, byte);
    }
    break;
  case VtState::Kind::OSC:
    if (byte == '\x07') {
      self.state.osc_bel = true;
      _VtHandleOsc(self);
      _VtReset(self);
    } else if (byte == '\x1b') {
      self.state.kind = VtState::Kind::OSC_ESCAPE;
    } else {
      // A clipboard write (OSC 52) can be long; anything else is cut at 4 KB.
      size_t limit = self.osc_buf.starts_with("52;") ? (1u << 22) : 4096;
      if (self.osc_buf.size() < limit) {
        self.osc_buf += (char)byte;
      } else {
        self.state.osc_overflow = true;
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
    } else if ((byte == ';' || byte == ':') && self.state.nums_i < 15) {
      self.state.nums_i++;
      if (byte == ':') self.state.colon_mask |= (U16)(1u << self.state.nums_i);
    } else if (byte == '?') {
      self.state.is_private = true;
    } else if (byte == '>') {
      self.state.is_gt = true;
    } else if (byte == '=') {
      self.state.is_eq = true;
    } else if (byte == '<') {
      self.state.is_lt = true;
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
      self.wrap_next = false;
      _VtReset(self);
    } else if (byte == 'I') { /* CHT: forward n tab stops */
      _VtTab(self, self.state.n == 0 ? 1 : self.state.n);
      _VtReset(self);
    } else if (byte == 'Z') { /* CBT: back n tab stops */
      _VtTab(self, -(self.state.n == 0 ? 1 : self.state.n));
      _VtReset(self);
    } else if (byte == 'g') { /* TBC: 0 clears the stop at the cursor, 3 all */
      if (self.state.n == 0 && self.cursor.x >= 0 && self.cursor.x < (I64)self.tab_stops.size()) {
        self.tab_stops[(UZ)self.cursor.x] = 0;
      } else if (self.state.n == 3) {
        std::fill(self.tab_stops.begin(), self.tab_stops.end(), 0);
      }
      _VtReset(self);
    } else if (byte == 'E') { /* Cursor Next Line */
      if (self.state.n == 0) self.state.n = 1;
      self.cursor.x = 0;
      self.cursor.y += self.state.n;
      if (self.cursor.y > self.screen_size.y-1) self.cursor.y = self.screen_size.y-1;
      self.wrap_next = false;
      _VtReset(self);
    } else if (byte == 'F') { /* Cursor Previous Line */
      if (self.state.n == 0) self.state.n = 1;
      self.cursor.x = 0;
      self.cursor.y -= self.state.n;
      if (self.cursor.y < 0) self.cursor.y = 0;
      self.wrap_next = false;
      _VtReset(self);
    } else if (byte == 'G' || byte == '`') { /* Cursor Character Absolute (CHA) */
      if (self.state.n == 0) self.state.n = 1;
      self.cursor.x = (self.state.n - 1);
      if (self.cursor.x < 0) self.cursor.x = 0;
      if (self.cursor.x > self.screen_size.x - 1) self.cursor.x = self.screen_size.x - 1;
      self.wrap_next = false;
      _VtReset(self);
    } else if (byte == 'd') { /* Line Position Absolute (VPA) */
      if (self.state.n == 0) self.state.n = 1;
      self.cursor.y = (self.state.n - 1);
      if (self.cursor.y < 0) self.cursor.y = 0;
      if (self.cursor.y > self.screen_size.y - 1) self.cursor.y = self.screen_size.y - 1;
      self.wrap_next = false;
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
      case 2: /* erase whole screen, cursor stays put */
        for (auto &c : self.screen) {
          c = {};
        }
        break;
      case 3: /* erase scrollback only */
        self.scrollback.clear();
        break;
      default:
        Doctor::LogWarning("VtWindow: Unhandled CSI %d J", (int)self.state.n);
        break;
      }
      self.wrap_next = false;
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
      self.wrap_next = false;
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
      self.wrap_next = false;
      _VtReset(self);
    } else if (byte == 'P') { /* Delete Characters (DCH) */
      if (self.state.n == 0) self.state.n = 1;
      I64 count = self.state.n;
      I64 y = self.cursor.y;
      for (I64 x = self.cursor.x; x < self.screen_size.x; x++) {
        if (x + count < self.screen_size.x) {
          self.screen[x + y * self.screen_size.x] = self.screen[(x + count) + y * self.screen_size.x];
        } else {
          self.screen[x + y * self.screen_size.x] = { ' ', self.bg, self.fg, 0 };
        }
      }
      self.wrap_next = false;
      _VtReset(self);
    } else if (byte == '@') { /* Insert Characters (ICH) */
      if (self.state.n == 0) self.state.n = 1;
      _VtInsertBlanks(self, self.state.n);
      self.wrap_next = false;
      _VtReset(self);
    } else if (byte == 'b') { /* Repeat Preceding Character (REP) */
      I64 count = (self.state.n == 0) ? 1 : self.state.n;
      for (I64 i = 0; i < count; i++) {
        _VtPrintRune(self, self.last_printed_rune);
      }
      _VtReset(self);
    } else if (byte == 'S') { /* Scroll Up (SU) */
      I64 count = (self.state.n == 0) ? 1 : self.state.n;
      _VtScrollRegionUp(self, (int)count);
      self.wrap_next = false;
      _VtReset(self);
    } else if (byte == 'T') { /* Scroll Down (SD) */
      I64 count = (self.state.n == 0) ? 1 : self.state.n;
      _VtScrollRegionDown(self, (int)count);
      self.wrap_next = false;
      _VtReset(self);
    } else if (byte == 'M') { /* Delete Lines (DL) */
      if (self.cursor.y >= self.scroll_top && self.cursor.y <= self.scroll_bottom) {
        I64 count = (self.state.n == 0) ? 1 : self.state.n;
        count = Math::Clamp<I64>(count, 1, self.scroll_bottom - self.cursor.y + 1);
        self.screen.ScrollUp(self.cursor.y, self.scroll_bottom, count);
      }
      self.wrap_next = false;
      _VtReset(self);
    } else if (byte == 'H' || byte == 'f') { /* set cursor position (CUP / HVP) */
      if (self.state.n == 0) self.state.n = 1;
      if (self.state.m == 0) self.state.m = 1;

      I64 min_y = self.origin_mode ? self.scroll_top : 0;
      I64 max_y = self.origin_mode ? self.scroll_bottom : self.screen_size.y - 1;
      I64 y = (self.origin_mode ? self.scroll_top : 0) + (self.state.n - 1);
      I64 x = self.state.m - 1;

      self.cursor.y = Math::Clamp<I64>(y, min_y, max_y);
      self.cursor.x = Math::Clamp<I64>(x, 0, self.screen_size.x - 1);
      self.wrap_next = false;
      _VtReset(self);
    } else if (byte == 'm') { /* SGR style / color */
      // Not "CSI > 4 ; 2 m" (XTMODKEYS, sent by vim) or "CSI ? ... m": those aren't SGR
      for (I64 i = 0; !self.state.is_gt && !self.state.is_private && i <= self.state.nums_i; i++) {
        int skip = 0;
        _VtSetColorArg(self, i, skip);
        i += skip;
      }

      _VtReset(self);
    } else if (byte == 's') { /* Save Cursor Position */
      self.saved_cursor = self.cursor;
      self.wrap_next = false;
      _VtReset(self);
    } else if (byte == 'u' && (self.state.is_gt || self.state.is_lt || self.state.is_eq || self.state.is_private)) {
      /* The kitty keyboard protocol: CSI > f u pushes flags, CSI < n u pops
         n, CSI = f ; m u sets (1), adds (2) or removes (3) them, CSI ? u asks. */
      VtWindow::KittyKeys &keys = self.kitty_keys[self.alt_screen_active ? 1 : 0];
      U8 f = (U8)(self.state.n & 31);
      if (self.state.is_gt) {
        if (keys.stack.size() >= 32) keys.stack.erase(keys.stack.begin());
        keys.stack.push_back(keys.flags);
        keys.flags = f;
      } else if (self.state.is_lt) {
        for (I64 i = 0; i < Math::Max<I64>(self.state.n, 1); i++) {
          if (keys.stack.empty()) {
            keys.flags = 0;
            break;
          }
          keys.flags = keys.stack.back();
          keys.stack.pop_back();
        }
      } else if (self.state.is_eq) {
        I64 mode = self.state.m == 0 ? 1 : self.state.m;
        if (mode == 1) keys.flags = f;
        else if (mode == 2) keys.flags |= f;
        else if (mode == 3) keys.flags &= (U8)~f;
      } else {
        _VtRespondF(self, "\x1b[?%du", (int)keys.flags);
      }
      _VtReset(self);
    } else if (byte == 'u') { /* Restore Cursor Position */
      self.cursor = self.saved_cursor;
      if (self.cursor.x >= self.screen_size.x) self.cursor.x = self.screen_size.x - 1;
      if (self.cursor.y >= self.screen_size.y) self.cursor.y = self.screen_size.y - 1;
      self.wrap_next = false;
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
              // A blank screen; the cursor stays where it was, as in xterm
              _VtClearScreen(self);
              self.cursor = self.alt_saved_cursor;
              self.alt_screen_active = true;
              self.kitty_keys[1] = {};
            }
          } else if (arg == 2004) { /* Bracketed paste mode on */
            self.bracketed_paste = true;
          } else if (arg == 2026) { /* Synchronized output: begin */
            if (!self.synchronized) {
              self.synchronized = true;
              self.sync_count++;
              self.sync_screen = self.screen;
              self.sync_cursor = self.cursor;
              self.sync_show_cursor = self.show_cursor;
            }
          } else if (arg == 1000 || arg == 1002 || arg == 1003) { /* Mouse reports on */
            self.mouse_tracking = (int)arg;
            self.mouse_reporting = true;
          } else if (arg == 1006) { /* SGR extended mouse on */
            self.mouse_sgr = true;
          } else if (arg == 1) { /* DECCKM: application cursor keys */
            self.app_cursor_keys = true;
          } else if (arg == 1004) { /* Focus in / out reports */
            self.focus_reporting = true;
          } else if (arg == 1007) { /* Alternate scroll */
            self.alt_scroll = true;
          } else if (arg == 7) { /* CSI ? 7 h = autowrap on */
            self.auto_wrap = true;
          } else if (arg == 6) { /* CSI ? 6 h = origin mode on */
            self.origin_mode = true;
            self.cursor = {0, self.scroll_top};
            self.wrap_next = false;
          }
        }
      } else {
        for (I64 i = 0; i <= self.state.nums_i; i++) {
          if (self.state.nums[i] == 4) self.insert_mode = true; /* IRM */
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
          } else if (arg == 2026) { /* Synchronized output: done */
            self.synchronized = false;
          } else if (arg == 1000 || arg == 1002 || arg == 1003) { /* Mouse reports off (any of them, as in xterm) */
            self.mouse_tracking = 0;
            self.mouse_reporting = false;
          } else if (arg == 1006) { /* SGR extended mouse off */
            self.mouse_sgr = false;
          } else if (arg == 1) {
            self.app_cursor_keys = false;
          } else if (arg == 1004) {
            self.focus_reporting = false;
          } else if (arg == 1007) {
            self.alt_scroll = false;
          } else if (arg == 7) { /* CSI ? 7 l = autowrap off */
            self.auto_wrap = false;
            self.wrap_next = false;
          } else if (arg == 6) { /* CSI ? 6 l = origin mode off */
            self.origin_mode = false;
            self.cursor = {0, 0};
            self.wrap_next = false;
          }
        }
      } else {
        for (I64 i = 0; i <= self.state.nums_i; i++) {
          if (self.state.nums[i] == 4) self.insert_mode = false; /* IRM */
        }
      }
      _VtReset(self);
    } else if (byte == 'q') {
      /* DECSCUSR — cursor style (CSI Ps SP q) */
      if (self.state.is_gt) { /* XTVERSION (CSI > q): name and version */
        _VtRespondF(self, "\x1bP>|Redactor %s\x1b\\", REDACTOR_VERSION);
      } else if (self.state.intermediate == 0x20) {
        switch (self.state.n) {
        case 0:                 self.cursor_style_set = false;                      break;
        case 1: case 2: self.cursor_style = VtWindow::CursorStyle::Block;     break;
        case 3: case 4: self.cursor_style = VtWindow::CursorStyle::Underline; break;
        case 5: case 6: self.cursor_style = VtWindow::CursorStyle::Bar;       break;
        }
        // 1, 3 and 5 blink; 2, 4 and 6 don't.
        if (self.state.n >= 1 && self.state.n <= 6) {
          self.cursor_style_set = true;
          self.cursor_blink = self.state.n % 2 == 1;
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
      case 14: // the text area's size in pixels
        _VtRespondF(self, "\x1b[4;%d;%dt", (int)(self.screen_size.y * self.cell_pixels.y), (int)(self.screen_size.x * self.cell_pixels.x));
        break;
      case 16: // a cell's
        _VtRespondF(self, "\x1b[6;%d;%dt", (int)self.cell_pixels.y, (int)self.cell_pixels.x);
        break;
      case 18:
        _VtRespondF(self, "\x1b[8;%d;%dt", (int)self.screen_size.y, (int)self.screen_size.x); // Report chars size
        break;
      case 21:
        _VtRespondF(self, "\x1b]l%s\x1b\\", self.title.c_str()); // Report title
        break;
      case 22: // push the title
        if (self.title_stack.size() >= 10) self.title_stack.erase(self.title_stack.begin());
        self.title_stack.push_back(self.title);
        break;
      case 23: // pop it
        if (!self.title_stack.empty()) {
          self.title = self.title_stack.back();
          self.title_stack.pop_back();
        }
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
        } else {
          self.scroll_top = 0;
          self.scroll_bottom = self.screen_size.y - 1;
        }
        self.cursor = {0, self.origin_mode ? self.scroll_top : 0};
        self.wrap_next = false;
      }
      _VtReset(self);
    } else if (byte == 'L') { /* Insert Line (IL) */
      if (self.cursor.y >= self.scroll_top && self.cursor.y <= self.scroll_bottom) {
        I64 count = (self.state.n == 0) ? 1 : self.state.n;
        count = Math::Clamp<I64>(count, 1, self.scroll_bottom - self.cursor.y + 1);
        self.screen.ScrollDown(self.cursor.y, self.scroll_bottom, count);
      }
      self.wrap_next = false;
      _VtReset(self);
    } else if (byte == 'c') { /* Device Attributes (DA) */
      if (self.state.is_eq) {
        /* Tertiary DA (CSI = c): the unit ID, zeros as in xterm and foot */
        _VtRespondF(self, "\x1bP!|00000000\x1b\\");
      } else if (self.state.is_gt) {
        /* Secondary DA (CSI > c) — respond as xterm */
        _VtRespondF(self, "\x1b[>41;0;0c");
      } else {
        /* Primary DA — respond as VT100 / VT220: CSI ? 1 ; 2 c */
        _VtRespondF(self, "\x1b[?1;2c");
      }
      _VtReset(self);
    } else if (byte == 'p' && self.state.intermediate == '!') { /* DECSTR: soft reset */
      // The modes and the pen back to their defaults; the screen stays.
      self.show_cursor = true;
      self.insert_mode = false;
      self.origin_mode = false;
      self.auto_wrap = true;
      self.app_cursor_keys = false;
      self.alt_keypad_mode = false;
      self.scroll_top = 0;
      self.scroll_bottom = self.screen_size.y - 1;
      self.bg = {};
      self.fg = {};
      self.ul = {};
      self.attrs = 0;
      self.charsets[0] = self.charsets[1] = 'B';
      self.charset_shift = 0;
      self.saved_cursor = {0, 0};
      self.wrap_next = false;
      _VtReset(self);
    } else if (byte == 'p' && self.state.intermediate == '$') { /* DECRQM: is mode n set? */
      // CSI ? n ; m $ y: 1 set, 2 reset, 0 a mode we don't know. Programs
      // ask before they use one (synchronized output above all).
      int state = 0;
      auto flag = [](bool on) { return on ? 1 : 2; };
      if (!self.state.is_private) {
        if (self.state.n == 4) state = flag(self.insert_mode);
      } else {
        switch (self.state.n) {
        case 1:    state = flag(self.app_cursor_keys); break;
        case 1004: state = flag(self.focus_reporting); break;
        case 1007: state = flag(self.alt_scroll); break;
        case 6:    state = flag(self.origin_mode); break;
        case 7:    state = flag(self.auto_wrap); break;
        case 25:   state = flag(self.show_cursor); break;
        case 47:
        case 1049: state = flag(self.alt_screen_active); break;
        case 1000:
        case 1002:
        case 1003: state = flag(self.mouse_tracking == self.state.n); break;
        case 1006: state = flag(self.mouse_sgr); break;
        case 2004: state = flag(self.bracketed_paste); break;
        case 2026: state = flag(self.synchronized); break;
        default: break;
        }
      }
      _VtRespondF(self, "\x1b[%s%d;%d$y", self.state.is_private ? "?" : "", (int)self.state.n, state);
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
  this->screen.Reset(width, height);
  this->scroll_top = 0;
  this->scroll_bottom = height > 0 ? height - 1 : 0;
  _VtDefaultTabStops(*this, 0, width);
}

auto VtWindow::Write(std::span<U8> bytes) -> void
{
  for (auto byte : bytes) {
    _VtFeed(*this, byte);
  }
}

// A cell nothing was written to, or only spaces without a background.
static bool _VtBlank(const VtWindow::Cell &c)
{
  // An underlined or struck-through space shows
  constexpr U16 SHOWN = VtWindow::ATTR_REVERSE | VtWindow::ATTR_UNDERLINE_MASK | VtWindow::ATTR_STRIKE | VtWindow::ATTR_OVERLINE;
  return c.rune == ' ' && c.bg.kind == TermColor::Kind::TEXT && !(c.attrs & SHOWN);
}

// The main screen at a new size: its lines (the scrollback's rows and the
// screen's, joined where they wrapped) wrapped again at the new width. The
// screen shows the last rows up to the cursor's; the rows above it go to
// the scrollback, so growing the window brings rows back from there.
static void _VtReflow(VtWindow &self, VtWindow::Screen &screen, Vector2i &cursor, bool &wrap_next,
                      I64 width, I64 height)
{
  using Cell = VtWindow::Cell;
  I64 old_w = screen.width, old_h = (I64)screen.rows.size();
  cursor.x = Math::Clamp<I64>(cursor.x, 0, Math::Max<I64>(old_w - 1, 0));
  cursor.y = Math::Clamp<I64>(cursor.y, 0, Math::Max<I64>(old_h - 1, 0));

  // The screen's rows past the cursor and its last written row are blank.
  I64 last_row = cursor.y;
  for (I64 y = old_h - 1; y > last_row; y--) {
    const Cell *row = screen.Row(y);
    if (!std::all_of(row, row + old_w, _VtBlank)) {
      last_row = y;
      break;
    }
  }

  // The rows taken out of the scrollback; their storage is used again.
  std::vector<std::vector<Cell>> spare;
  auto take_row = [&](const Cell *from, I64 n) {
    std::vector<Cell> row;
    if (!spare.empty()) {
      row = std::move(spare.back());
      spare.pop_back();
    }
    row.assign(from, from + n);
    return row;
  };

  // The same width: no line wraps differently, rows only move between the
  // screen and the scrollback.
  if (width == old_w) {
    I64 sb = (I64)self.scrollback.size();
    I64 total = sb + last_row + 1;
    I64 cursor_row = sb + cursor.y;
    I64 top = Math::Min<I64>(Math::Max<I64>(total - height, 0), cursor_row);
    std::vector<std::vector<Cell>> back; // scrollback rows coming back on screen
    while ((I64)self.scrollback.size() > top) {
      back.push_back(std::move(self.scrollback.back()));
      self.scrollback.pop_back();
    }
    for (I64 y = 0; sb + y < top; y++) self.scrollback.push_back(take_row(screen.Row(y), old_w));
    VtWindow::Screen out;
    out.Reset(width, height);
    I64 y = 0;
    for (auto it = back.rbegin(); it != back.rend() && y < height; ++it, ++y) {
      std::copy_n(it->begin(), Math::Min<I64>((I64)it->size(), width), out.Row(y));
    }
    for (I64 sy = Math::Max<I64>(top - sb, 0); sy <= last_row && y < height; sy++, y++) {
      std::copy_n(screen.Row(sy), width, out.Row(y));
    }
    while (self.scrollback.size() > self.scrollback_limit) self.scrollback.pop_front();
    screen = std::move(out);
    cursor.y = cursor_row - top;
    return;
  }

  // 1. The lines, one after another in `text`, and where in its line the
  // next character would go.
  std::vector<Cell> text;
  std::vector<UZ> line_start;
  UZ cells = (UZ)((last_row + 1) * old_w);
  for (const auto &row : self.scrollback) cells += row.size();
  text.reserve(cells);
  line_start.push_back(0);
  bool pad_before = false; // the row before ended in a blank and wrapped
  UZ cursor_line = 0;
  I64 cursor_off = 0;
  auto end_line = [&]() {
    while (text.size() > line_start.back() && _VtBlank(text.back())) text.pop_back();
    line_start.push_back(text.size());
  };
  auto add_row = [&](const Cell *row, I64 n, bool is_cursor_row) {
    // A wide character that didn't fit at the end of the row before left a
    // blank there; it isn't part of the text.
    if (pad_before && n >= 2 && row[0].rune != 0 && row[1].rune == 0 && text.size() > line_start.back()) {
      text.pop_back();
    }
    if (is_cursor_row) {
      cursor_line = line_start.size() - 1;
      cursor_off = (I64)(text.size() - line_start.back()) + cursor.x + (wrap_next ? 1 : 0);
    }
    bool wrapped = n > 0 && (row[n - 1].attrs & VtWindow::ATTR_WRAPPED);
    // A row that ends its line goes in without its trailing blanks.
    I64 keep = n;
    if (!wrapped) {
      while (keep > 0 && _VtBlank(row[keep - 1])) keep--;
    }
    UZ at = text.size();
    text.resize(at + (UZ)keep);
    std::copy_n(row, keep, text.data() + at);
    if (wrapped) {
      text.back().attrs &= ~VtWindow::ATTR_WRAPPED;
      pad_before = _VtBlank(text.back());
      return;
    }
    pad_before = false;
    end_line();
  };
  for (const auto &row : self.scrollback) add_row(row.data(), (I64)row.size(), false);
  for (I64 y = 0; y <= last_row; y++) add_row(screen.Row(y), old_w, y == cursor.y);
  if (text.size() > line_start.back() || line_start.size() == 1) end_line();
  UZ lines = line_start.size() - 1;
  cursor_line = Math::Min<UZ>(cursor_line, lines - 1);
  for (auto &row : self.scrollback) spare.push_back(std::move(row));
  self.scrollback.clear();

  // 2. Each line's rows at the new width: where they start, how many cells.
  // n: the cells it takes from the text; the rest of the row is blank.
  struct NewRow { UZ start; I64 n; bool wrapped; };
  std::vector<NewRow> rows;
  I64 cursor_row = 0, cursor_x = 0;
  bool cursor_wraps = false;
  for (UZ li = 0; li < lines; li++) {
    UZ start = line_start[li];
    I64 len = (I64)(line_start[li + 1] - start);
    I64 text_len = len;
    bool has_cursor = li == cursor_line;
    // Right after a full last row, the cursor waits there for a wrap, as it
    // would have had the text been written at this width.
    bool wait_at_end = has_cursor && cursor_off == len && len > 0 && len % width == 0;
    // The cursor past the text: blanks up to it.
    if (has_cursor && !wait_at_end && cursor_off >= len) len = cursor_off + 1;
    I64 pos = 0;
    do {
      I64 take = Math::Min<I64>(width, len - pos);
      // Don't split a wide character: it goes to the next row whole.
      if (take == width && width >= 2 && pos + take < text_len && text[start + (UZ)(pos + take)].rune == 0) {
        take--;
      }
      if (take == 0) break; // width 1 and a wide character: the rest is dropped
      if (has_cursor && !wait_at_end && cursor_off >= pos && cursor_off < pos + take) {
        cursor_row = (I64)rows.size();
        cursor_x = cursor_off - pos;
      }
      rows.push_back({start + (UZ)pos, Math::Clamp<I64>(text_len - pos, 0, take), pos + take < len});
      pos += take;
    } while (pos < len);
    if (pos == 0) rows.push_back({start, 0, false}); // an empty line
    if (wait_at_end) {
      cursor_row = (I64)rows.size() - 1;
      cursor_x = width - 1;
      cursor_wraps = true;
    }
  }

  // 3. The screen: the last rows that fit, up to the cursor's.
  I64 total = (I64)rows.size();
  I64 top = Math::Min<I64>(Math::Max<I64>(total - height, 0), cursor_row);
  auto put = [&](const NewRow &r, Cell *out) {
    std::copy_n(text.begin() + (I64)r.start, r.n, out);
    if (r.wrapped) out[width - 1].attrs |= VtWindow::ATTR_WRAPPED;
  };
  for (I64 i = Math::Max<I64>(top - (I64)self.scrollback_limit, 0); i < top; i++) {
    std::vector<Cell> row;
    if (!spare.empty()) {
      row = std::move(spare.back());
      spare.pop_back();
    }
    const NewRow &r = rows[(UZ)i];
    row.assign(text.begin() + (I64)r.start, text.begin() + (I64)r.start + r.n);
    row.resize((UZ)width, Cell{});
    if (r.wrapped) row.back().attrs |= VtWindow::ATTR_WRAPPED;
    self.scrollback.push_back(std::move(row));
  }
  screen.Reset(width, height);
  for (I64 y = 0; y < height && top + y < total; y++) put(rows[(UZ)(top + y)], screen.Row(y));
  cursor = {cursor_x, cursor_row - top};
  wrap_next = cursor_wraps;
}

void VtWindow::Resize(I16 width, I16 height)
{
  // The kept screen is the old size; the program draws again after a resize anyway.
  this->synchronized = false;
  // Stops set or cleared are kept; new columns get the default ones.
  _VtDefaultTabStops(*this, (I64)this->tab_stops.size(), width);

  if (width <= 0 || height <= 0) {
    this->screen.Reset(0, 0);
    if (this->alt_screen_active) this->alt_screen.Reset(0, 0);
    this->screen_size = {width, height};
    this->cursor = {0, 0};
    this->scroll_top = 0;
    this->scroll_bottom = 0;
    this->wrap_next = false;
    return;
  }

  // The alternate screen is cut or padded: its program draws it again.
  auto resized = [&](const Screen &old) {
    Screen out;
    out.Reset(width, height);
    if (old.size() == 0) return out;
    for (I16 x=0; x<Math::Min<I64>(width, old.width); x++)
      for (I16 y=0; y<Math::Min<I64>(height, (I64)old.rows.size()); y++) {
        out[x+y*width] = old[x+y*old.width];
        out[x+y*width].attrs &= ~VtWindow::ATTR_WRAPPED;
      }
    return out;
  };
  bool was_full = (this->scroll_bottom == this->screen_size.y - 1);
  if (this->alt_screen_active) {
    this->screen = resized(this->screen);
    this->cursor.x = Math::Clamp<I64>(this->cursor.x, 0, width - 1);
    this->cursor.y = Math::Clamp<I64>(this->cursor.y, 0, height - 1);
    this->wrap_next = false;
    // The main screen behind it is reflowed, ready for when it comes back.
    bool saved_wrap = false;
    if (this->alt_screen.size() == 0) {
      this->alt_screen.Reset(width, height);
      this->alt_saved_cursor = {0, 0};
    } else {
      _VtReflow(*this, this->alt_screen, this->alt_saved_cursor, saved_wrap, width, height);
    }
  } else if (this->screen.size() == 0) {
    this->screen.Reset(width, height);
    this->cursor = {0, 0};
    this->wrap_next = false;
  } else {
    _VtReflow(*this, this->screen, this->cursor, this->wrap_next, width, height);
  }

  // If the scroll region covered the full old screen, expand it to the new full screen
  this->screen_size = {width, height};
  if (was_full) {
    this->scroll_bottom = height - 1;
  } else {
    this->scroll_bottom = Math::Clamp<I64>(this->scroll_bottom, 0, height - 1);
  }
  this->scroll_top = Math::Clamp<I64>(this->scroll_top, 0, this->scroll_bottom);
  this->saved_cursor.x = Math::Clamp<I64>(this->saved_cursor.x, 0, width - 1);
  this->saved_cursor.y = Math::Clamp<I64>(this->saved_cursor.y, 0, height - 1);
}

std::vector<U8> VtWindow::Flush()
{
  auto out = this->response;
  this->response.clear();
  return out;
}