#include "HexView.hpp"
#include "TextEngine/DocDetect.hpp"
#include "TextEngine/Editor.hpp"
#include "Gfx/ResourcePack.hpp"
#include "UI/Theme.hpp"
#include "Basics/FS.hpp"
#include "Basics/TempStringBuf.hpp"
#include <algorithm>
#include <cmath>

static constexpr F32 HEX_PAD = 12.0f;

// Characters in the offset column of a row at `offset`: 8, or more past 4 GiB.
static UZ _HexOffsetDigits(U64 offset)
{
  UZ digits = 1;
  while (offset >>= 4) digits++;
  return std::max<UZ>(digits, 8);
}

static bool _HexPrintable(U8 b) { return b >= 0x20 && b <= 0x7e; }

auto HexView::FormatRow(U64 offset, std::span<const U8> bytes) -> std::string
{
  static const char *digits = "0123456789abcdef";
  std::string row = TempStringBuf::Fmt("%08llx  ", (unsigned long long)offset).data;
  for (U64 i = 0; i < BYTES_PER_ROW; i++) {
    if (i < bytes.size()) {
      row.push_back(digits[bytes[i] >> 4]);
      row.push_back(digits[bytes[i] & 0xf]);
      row.push_back(' ');
    } else {
      row.append("   ");
    }
    if (i == 7) row.push_back(' ');
  }
  row.append(" |");
  for (UZ i = 0; i < bytes.size() && i < BYTES_PER_ROW; i++) row.push_back(_HexPrintable(bytes[i]) ? (char)bytes[i] : '.');
  row.push_back('|');
  return row;
}

auto HexView::ParseOffset(std::string_view text) -> std::optional<U64>
{
  while (!text.empty() && text.front() == ' ') text.remove_prefix(1);
  while (!text.empty() && text.back() == ' ') text.remove_suffix(1);
  U64 base = 10;
  if (text.size() >= 2 && text[0] == '0' && (text[1] == 'x' || text[1] == 'X')) {
    base = 16;
    text.remove_prefix(2);
  }
  if (text.empty()) return std::nullopt;
  U64 value = 0;
  for (char c : text) {
    U64 d;
    if (c >= '0' && c <= '9') d = (U64)(c - '0');
    else if (base == 16 && c >= 'a' && c <= 'f') d = (U64)(c - 'a' + 10);
    else if (base == 16 && c >= 'A' && c <= 'F') d = (U64)(c - 'A' + 10);
    else return std::nullopt;
    if (value > (UINT64_MAX - d) / base) return std::nullopt;
    value = value * base + d;
  }
  return value;
}

auto HexView::Open(std::string_view path) -> bool
{
  this->file_path = std::string(path);
  this->pages.clear();
  this->cursor = this->anchor = this->top_row = 0;
  std::optional<U64> size = FS::GetFileSize(this->file_path);
  if (!size) {
    this->loaded = false;
    this->file_size = 0;
    this->error_msg = "Could not read file: " + this->file_path;
    return false;
  }
  this->file_size = *size;
  this->last_mod_time = FS::GetFileModTime(this->file_path).value_or(std::filesystem::file_time_type{});
  this->loaded = true;
  this->error_msg.clear();
  // The first page is the sniffed head (PAGE_BYTES == DOC_SNIFF_BYTES).
  const std::vector<U8> *head = this->GetPage(0);
  this->head_is_text = !head || !DocIsBinary({(const char *)head->data(), head->size()});
  return true;
}

auto HexView::GetPage(U64 index) -> const std::vector<U8> *
{
  this->page_clock++;
  for (Page &page : this->pages) {
    if (page.index == index) {
      page.used = this->page_clock;
      return &page.bytes;
    }
  }
  if (!this->loaded || index * PAGE_BYTES >= this->file_size) return nullptr;
  std::optional<std::vector<U8>> bytes = FS::ReadFileRange(this->file_path, index * PAGE_BYTES, PAGE_BYTES);
  if (!bytes) return nullptr;
  this->bytes_read += bytes->size();
  if (this->pages.size() >= MAX_PAGES) {
    auto oldest = std::min_element(this->pages.begin(), this->pages.end(),
                                   [](const Page &a, const Page &b) { return a.used < b.used; });
    this->pages.erase(oldest);
  }
  this->pages.push_back({index, this->page_clock, std::move(*bytes)});
  return &this->pages.back().bytes;
}

auto HexView::ByteAt(U64 offset) -> std::optional<U8>
{
  if (offset >= this->file_size) return std::nullopt;
  const std::vector<U8> *page = this->GetPage(offset / PAGE_BYTES);
  U64 at = offset % PAGE_BYTES;
  if (!page || at >= page->size()) return std::nullopt;  // shorter than its size said
  return (*page)[at];
}

auto HexView::RowCount() const -> U64
{
  return (this->file_size + BYTES_PER_ROW - 1) / BYTES_PER_ROW;
}

auto HexView::RowText(U64 row) -> std::string
{
  U64 start = row * BYTES_PER_ROW;
  U8 bytes[BYTES_PER_ROW];
  UZ n = 0;
  for (; n < BYTES_PER_ROW; n++) {
    std::optional<U8> b = this->ByteAt(start + n);
    if (!b) break;
    bytes[n] = *b;
  }
  return FormatRow(start, {bytes, n});
}

auto HexView::SelectionSize() const -> U64
{
  return (this->cursor > this->anchor ? this->cursor - this->anchor : this->anchor - this->cursor) + 1;
}

auto HexView::VisibleRows() const -> U64
{
  if (this->row_h <= 0 || this->view.h <= 0) return 0;
  return (U64)std::max(1.0f, std::floor((this->view.h - HEX_PAD - this->row_h) / this->row_h));
}

auto HexView::ClampTop() -> void
{
  U64 rows = this->RowCount(), visible = std::max<U64>(this->VisibleRows(), 1);
  this->top_row = std::min(this->top_row, rows > visible ? rows - visible : 0);
}

auto HexView::ScrollToCursor() -> void
{
  U64 row = this->cursor / BYTES_PER_ROW, visible = std::max<U64>(this->VisibleRows(), 1);
  if (row < this->top_row) this->top_row = row;
  else if (row >= this->top_row + visible) this->top_row = row - visible + 1;
}

auto HexView::MoveCursor(U64 to, bool extend) -> void
{
  this->cursor = this->file_size ? std::min(to, this->file_size - 1) : 0;
  if (!extend) this->anchor = this->cursor;
  this->ScrollToCursor();
}

auto HexView::GotoOffset(U64 offset) -> void
{
  this->MoveCursor(offset, false);
}

auto HexView::CellRect(U64 offset) const -> Rect
{
  if (this->row_h <= 0) return {};
  U64 row = offset / BYTES_PER_ROW, col = offset % BYTES_PER_ROW;
  F32 y = this->view.y + HEX_PAD / 2 + this->row_h * (1 + (F32)row - (F32)this->top_row);
  UZ chars = _HexOffsetDigits(row * BYTES_PER_ROW) + 2 + col * 3 + (col >= 8 ? 1 : 0);
  return {this->view.x + HEX_PAD + chars * this->char_w, y, this->char_w * 2, this->row_h};
}

auto HexView::OffsetAt(F32 x, F32 y) const -> std::optional<U64>
{
  if (this->row_h <= 0 || this->char_w <= 0 || !this->file_size) return std::nullopt;
  F32 rows_y = this->view.y + HEX_PAD / 2 + this->row_h;
  if (y < rows_y) return std::nullopt;
  U64 row = this->top_row + (U64)((y - rows_y) / this->row_h);
  if (row >= this->RowCount()) return this->file_size - 1;
  // The hex cell, or the ASCII character, under x.
  F32 col = (x - this->view.x - HEX_PAD) / this->char_w;
  F32 digits = (F32)_HexOffsetDigits(row * BYTES_PER_ROW);
  F32 hex_col = col - digits - 2;
  I64 byte = -1;
  if (hex_col >= 0 && hex_col < 49) byte = (I64)((hex_col >= 25 ? hex_col - 1 : hex_col) / 3);
  F32 ascii_col = col - digits - 53;
  if (ascii_col >= 0 && ascii_col < BYTES_PER_ROW) byte = (I64)ascii_col;
  if (byte < 0) return std::nullopt;
  return std::min(row * BYTES_PER_ROW + (U64)std::min<I64>(byte, BYTES_PER_ROW - 1), this->file_size - 1);
}

auto HexView::StatusText() -> std::string
{
  if (!this->file_size) return "Empty file";
  std::optional<U8> b = this->ByteAt(this->cursor);
  std::string text = TempStringBuf::Fmt("Offset 0x%llx (%llu)", (unsigned long long)this->cursor, (unsigned long long)this->cursor).data;
  if (b) {
    text += TempStringBuf::Fmt(": 0x%02x = %u", *b, *b).data;
    if (_HexPrintable(*b)) text += TempStringBuf::Fmt(" '%c'", *b).data;
  }
  if (this->SelectionSize() > 1) text += TempStringBuf::Fmt(" (%llu bytes sel)", (unsigned long long)this->SelectionSize()).data;
  return text;
}

auto HexView::Draw(Editor &editor, Rect area, GfxBuilder &gfx, ResourcePack &res) -> void
{
  (void)editor;

  // Pick up changes on disk now and then: the pages kept would be stale.
  if (++this->poll_counter % 60 == 0 && FS::IsBackendLocal()) {
    std::optional<std::filesystem::file_time_type> mod = FS::GetFileModTime(this->file_path);
    if (mod && *mod != this->last_mod_time) {
      U64 saved_cursor = this->cursor, saved_anchor = this->anchor, top = this->top_row;
      this->Open(this->file_path);
      U64 last = this->file_size ? this->file_size - 1 : 0;
      this->cursor = std::min(saved_cursor, last);
      this->anchor = std::min(saved_anchor, last);
      this->top_row = top;
    }
  }

  this->view = area;
  {
    ScopedFontPhase render_phase(res, FontPhase::RENDER);
    Vector2f size = GetTextSize(res, "font.code", "0123456789abcdef");
    this->char_w = size.x / 16;
    this->row_h = std::ceil(size.y * 1.25f);
  }
  this->ClampTop();

  const Rgba bg = Th(0x1E1E1EFF), dim = Th(0x777777FF), text = Th(0xD4D4D4FF), ascii = Th(0xB5CEA8FF);
  const Rgba sel_fill = Th(0x264F78FF), cursor_line = Th(0x5E9BFFFF);
  gfx.AddRect(bg, area);
  if (!this->loaded) {
    gfx.AddText("font.ui", this->error_msg.empty() ? "Could not read file" : this->error_msg, 0xF7768EFF, {area.x + 20, area.y + 40, 0, 0});
    return;
  }

  gfx.BeginClip(area);
  F32 x0 = area.x + HEX_PAD, y = area.y + HEX_PAD / 2;
  UZ head_digits = _HexOffsetDigits(this->top_row * BYTES_PER_ROW);
  std::string header = std::string("Offset") + std::string(head_digits - 4, ' ') + "00 01 02 03 04 05 06 07  08 09 0a 0b 0c 0d 0e 0f  ASCII";
  gfx.AddText("font.code", header, dim, {x0, y, 0, 0});
  gfx.AddRect(Th(0x333333FF), {area.x, y + this->row_h - 2, area.w, 1});

  if (!this->file_size) {
    gfx.AddText("font.ui", "Empty file", dim, {x0, y + this->row_h * 1.5f, 0, 0});
    gfx.EndClip();
    return;
  }

  U64 sel_lo = std::min(this->cursor, this->anchor), sel_hi = std::max(this->cursor, this->anchor);
  U64 end_row = std::min(this->RowCount(), this->top_row + this->VisibleRows() + 1);
  for (U64 row = this->top_row; row < end_row; row++) {
    F32 ry = y + this->row_h * (1 + (F32)(row - this->top_row));
    U64 start = row * BYTES_PER_ROW;
    UZ digits = _HexOffsetDigits(start);
    // The selection and the cursor, behind the hex cells and the ASCII.
    for (U64 i = 0; i < BYTES_PER_ROW && start + i < this->file_size; i++) {
      U64 at = start + i;
      if (at < sel_lo || at > sel_hi) continue;
      Rect cell = this->CellRect(at);
      Rect chr = {x0 + (digits + 53 + i) * this->char_w, ry, this->char_w, this->row_h};
      bool is_cursor = at == this->cursor;
      if (sel_hi > sel_lo || !is_cursor) {
        gfx.AddRect(sel_fill, {cell.x - this->char_w / 2, cell.y, cell.w + this->char_w, cell.h});
        gfx.AddRect(sel_fill, chr);
      }
      if (is_cursor) {
        gfx.AddRectLine(cursor_line, {cell.x - 1, cell.y, cell.w + 2, cell.h});
        gfx.AddRectLine(cursor_line, chr);
      }
    }
    std::string line = this->RowText(row);
    UZ bar = line.find('|', digits);
    gfx.AddText("font.code", std::string_view(line).substr(0, digits), dim, {x0, ry, 0, 0});
    gfx.AddText("font.code", std::string_view(line).substr(digits, bar - digits), text, {x0 + digits * this->char_w, ry, 0, 0});
    gfx.AddText("font.code", std::string_view(line).substr(bar), ascii, {x0 + bar * this->char_w, ry, 0, 0});
  }

  // Where the view is in the file: a thumb on the right (not draggable).
  U64 rows = this->RowCount(), visible = std::max<U64>(this->VisibleRows(), 1);
  if (rows > visible) {
    F32 track_y = y + this->row_h, track_h = area.y + area.h - track_y;
    F32 thumb_h = std::max(16.0f, track_h * (F32)((double)visible / (double)rows));
    F32 thumb_y = track_y + (track_h - thumb_h) * (F32)((double)this->top_row / (double)(rows - visible));
    gfx.AddRect(Th(0x79797966), {area.x + area.w - 8, thumb_y, 6, thumb_h});
  }
  gfx.EndClip();
}

auto HexView::Event(Editor &editor, SDL_Event &event, ResourcePack &res) -> bool
{
  (void)res;
  switch (event.type) {
  case SDL_EVENT_MOUSE_BUTTON_DOWN: {
    F32 mx = event.button.x, my = event.button.y;
    if (mx < editor.rect.x || mx > editor.rect.x + editor.rect.w ||
        my < editor.rect.y || my > editor.rect.y + editor.rect.h) {
      return false;
    }
    if (event.button.button != SDL_BUTTON_LEFT) return true;
    if (std::optional<U64> at = this->OffsetAt(mx, my)) {
      this->MoveCursor(*at, SDL_GetModState() & SDL_KMOD_SHIFT);
      this->selecting = true;
    }
    return true;
  }
  case SDL_EVENT_MOUSE_BUTTON_UP:
    if (this->selecting) {
      this->selecting = false;
      return true;
    }
    break;
  case SDL_EVENT_MOUSE_MOTION:
    if (this->selecting) {
      if (std::optional<U64> at = this->OffsetAt(event.motion.x, event.motion.y)) this->MoveCursor(*at, true);
      return true;
    }
    break;
  case SDL_EVENT_MOUSE_WHEEL: {
    if (!editor.is_hovered) return false;
    I64 delta = (I64)std::lround(-event.wheel.y * 3);
    if (delta < 0) this->top_row -= std::min<U64>(this->top_row, (U64)-delta);
    else this->top_row += (U64)delta;
    this->ClampTop();
    return true;
  }
  case SDL_EVENT_KEY_DOWN: {
    if (!editor.is_focused) return false;
    SDL_Keycode key = event.key.key;
    bool shift = event.key.mod & SDL_KMOD_SHIFT;
    U64 c = this->cursor, row_start = c - c % BYTES_PER_ROW;
    U64 page = std::max<U64>(this->VisibleRows(), 1) * BYTES_PER_ROW;
    switch (key) {
    case SDLK_LEFT:     this->MoveCursor(c ? c - 1 : 0, shift); return true;
    case SDLK_RIGHT:    this->MoveCursor(c + 1, shift); return true;
    case SDLK_UP:       this->MoveCursor(c >= BYTES_PER_ROW ? c - BYTES_PER_ROW : c, shift); return true;
    case SDLK_DOWN:     this->MoveCursor(c + BYTES_PER_ROW < this->file_size ? c + BYTES_PER_ROW : c, shift); return true;
    case SDLK_HOME:     this->MoveCursor(row_start, shift); return true;
    case SDLK_END:      this->MoveCursor(row_start + BYTES_PER_ROW - 1, shift); return true;
    case SDLK_PAGEUP:   this->MoveCursor(c > page ? c - page : 0, shift); return true;
    case SDLK_PAGEDOWN: this->MoveCursor(c + page, shift); return true;
    case SDLK_C:
      // The selected bytes, as hex.
      if (event.key.mod & (SDL_KMOD_CTRL | SDL_KMOD_GUI)) {
        U64 lo = std::min(this->cursor, this->anchor);
        U64 n = std::min<U64>(this->SelectionSize(), 1024 * 1024);
        std::string hex;
        for (U64 i = 0; i < n; i++) {
          std::optional<U8> b = this->ByteAt(lo + i);
          if (!b) break;
          if (!hex.empty()) hex.push_back(' ');
          hex += TempStringBuf::Fmt("%02x", *b).data;
        }
        SDL_SetClipboardText(hex.c_str());
      }
      return true;
    default:
      return true;  // read-only: no other key does anything here
    }
  }
  case SDL_EVENT_KEY_UP:
  case SDL_EVENT_TEXT_INPUT:
    return true;
  default:
    break;
  }
  return false;
}
