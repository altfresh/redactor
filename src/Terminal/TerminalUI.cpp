#include "TerminalUI.hpp"
#include "Terminal/TerminalKey.hpp"
#include "SDL3/SDL_stdinc.h"
#include "Services/RemoteClient.hpp"
#include <algorithm>
#include <cmath>
#include "UI/Theme.hpp"
#include "Basics/Types.hpp"
#include "Doctor/Doctor.hpp"
#include "Gfx/ResourcePack.hpp"
#include "SDL3/SDL_events.h"
#include "SDL3/SDL_keycode.h"
#include "Basics/Clipboard.hpp"
#include "SDL3/SDL_clipboard.h"
#include "Terminal/Teletype.hpp"
#include "Terminal/TermColor.hpp"
#include "Terminal/VtWindow.hpp"
#include "TextEngine/TextEngine.hpp"
#include "Basics/TempStringBuf.hpp"
#include <array>
#include <string_view>
#include <unordered_map>
#include <cmath>
#include <algorithm>

#include "TerminalKey.hpp"

static int _EncodeUtf8(Rune r, char *buf);

// The modifier bits of a mouse report: Shift 4, Alt (Meta) 8, Ctrl 16.
static int _MouseMods(SDL_Keymod mod)
{
  return ((mod & SDL_KMOD_SHIFT) ? 4 : 0) | ((mod & SDL_KMOD_ALT) ? 8 : 0) | ((mod & SDL_KMOD_CTRL) ? 16 : 0);
}

auto TerminalUI::TranslateKey(const SDL_KeyboardEvent &key, bool alt_is_meta, bool app_cursor) -> std::string
{
  return TerminalKey::Translate(key, alt_is_meta, app_cursor);
}

auto TerminalUI::ParseOptionAsAlt(std::string_view value) -> OptionAsAlt
{
  if (value == "left") return OptionAsAlt::LEFT;
  if (value == "right") return OptionAsAlt::RIGHT;
  if (value == "both") return OptionAsAlt::BOTH;
  return OptionAsAlt::NONE;
}

auto TerminalUI::AltIsMeta(SDL_Keymod mod) const -> bool
{
#if defined(__APPLE__)
  switch (option_as_alt) {
  case OptionAsAlt::NONE:  return false;
  case OptionAsAlt::LEFT:  return (mod & SDL_KMOD_LALT) != 0;
  case OptionAsAlt::RIGHT: return (mod & SDL_KMOD_RALT) != 0;
  case OptionAsAlt::BOTH:  return (mod & SDL_KMOD_ALT) != 0;
  }
  return false;
#else
  return (mod & SDL_KMOD_ALT) != 0;
#endif
}

void TerminalUI::SetWordDelimiters(std::string_view utf8)
{
  std::u32string runes;
  for (size_t i = 0; i < utf8.size();) {
    unsigned char c = (unsigned char)utf8[i];
    int len = c < 0x80 ? 1 : (c >> 5) == 0x6 ? 2 : (c >> 4) == 0xE ? 3 : (c >> 3) == 0x1E ? 4 : 1;
    if (i + len > utf8.size()) break;
    char32_t r = len == 1 ? c : c & (0x7F >> len);
    for (int k = 1; k < len; k++) r = (r << 6) | ((unsigned char)utf8[i + k] & 0x3F);
    runes.push_back(r);
    i += len;
  }
  word_delimiters = std::move(runes);
  word_delimiters_utf8 = std::string(utf8);
}

TerminalUI::TerminalUI(const std::vector<std::string> &cmd, TermColorscheme c, const std::string &dir) : m_tty(cmd, dir, 80, 25), m_vt(m_tty.Size().x, m_tty.Size().y), colorscheme(c), cwd(dir)
{
}

TerminalUI::TerminalUI(RemoteClient *client, const std::string &session_id, TermColorscheme c, int cols, int rows)
  : m_tty({}, "", cols, rows), m_vt(cols, rows), colorscheme(c), remote_client(client), remote_session_id(session_id)
{
}

void TerminalUI::OnRemoteOutput(std::string_view bytes)
{
  std::span<U8> span((U8*)bytes.data(), bytes.size());
  WriteOutput(span);
}

void TerminalUI::WriteOutput(std::span<U8> bytes)
{
  // What the replies report (colour queries, CSI 14/16 t): the colours and
  // cell size as drawn now.
  m_vt.colors = colorscheme;
  if (m_chr_dims.x >= 1 && m_chr_dims.y >= 1) m_vt.cell_pixels = {(I64)std::lround(m_chr_dims.x), (I64)std::lround(m_chr_dims.y)};
  m_vt.Write(bytes);
  // OSC 52: what a program (vim, tmux, one over ssh) copied
  for (auto &write : m_vt.clipboard_writes) {
    if (write.target == 'p') Clipboard::SetPrimaryText(write.text);
    else Clipboard::SetText(write.text);
  }
  m_vt.clipboard_writes.clear();
  // Rows count up from the bottom of the scrollback: a row that scrolled up
  // is now that much further back, and the selection goes with its text.
  I64 moved = (I64)(m_vt.rows_scrolled - sel_rows_scrolled);
  sel_rows_scrolled = m_vt.rows_scrolled;
  if (moved > 0) {
    sel_start.y -= (int)moved;
    sel_end.y -= (int)moved;
    sel_anchor_start.y -= (int)moved;
    sel_anchor_end.y -= (int)moved;
  }
}

void TerminalUI::OnRemoteExit(int code)
{
  is_process_exited = true;
  exit_code = code;
}

template <UZ N>
auto _SendKeys(TerminalUI &tui, std::array<U8, N> data) -> void
{
  tui.Write(data);
}

static const char *_TermFont(ResourcePack &res)
{
  return res.GetFont("font.terminal") ? "font.terminal" : "font.code";
}

// A cell's size: the font's "m", its height times `line_height` and its
// width plus `letter_spacing` (the glyphs sit in the middle of it).
static auto _CellDims(ResourcePack &res, const char *font_id, F32 line_height, F32 letter_spacing) -> Vector2f
{
  Vector2f glyph = GetTextSize(res, font_id, "m");
  return {std::max(1.0f, glyph.x + letter_spacing), glyph.y * line_height};
}

auto TerminalUI::SetViewport(Rect rect, ResourcePack &res) -> void
{
  const char *font_id = _TermFont(res);
  Vector2f chr_dims = this->m_chr_dims = _CellDims(res, font_id, line_height, letter_spacing);
  // Padding takes no more than a quarter of the viewport on each side.
  F32 pad_x = std::min(padding, rect.w / 4), pad_y = std::min(padding, rect.h / 4);
  this->m_text_origin = {rect.x + pad_x, rect.y + pad_y};
  Vector2i prev_chars = remote_client ? m_vt.screen_size : m_tty.Size();
  Vector2i curr_chars = {(I64)floor((rect.w - 2 * pad_x)/chr_dims.x), (I64)floor((rect.h - 2 * pad_y)/chr_dims.y)};
  this->m_viewport = rect;
  if (prev_chars == curr_chars || curr_chars.x <= 0 || curr_chars.y <= 0) {
    return;
  }

  if (remote_client && !remote_session_id.empty()) {
    remote_client->TermResize(remote_session_id, (int)curr_chars.x, (int)curr_chars.y);
  } else {
    this->m_tty.Resize(curr_chars.x, curr_chars.y);
  }
  this->m_vt.Resize(curr_chars.x, curr_chars.y);

  // The lines were wrapped again, so rows moved: a selection would cover
  // other text, and the search's matches are elsewhere.
  if (!m_vt.alt_screen_active) {
    selecting = false;
    sel_active = false;
    sel_block = false;
    sel_start = sel_end = {0, 0};
    sel_rows_scrolled = m_vt.rows_scrolled;
    if (search_open) {
      I64 offset = scroll_offset;
      int selected = search_selected_match;
      UpdateSearchMatches();
      scroll_offset = offset;
      if (selected >= 0 && selected < (int)search_matches.size()) search_selected_match = selected;
    }
  }
  scroll_offset = std::clamp<I64>(scroll_offset, 0, (I64)m_vt.scrollback.size());
}

auto TerminalUI::GetSelectedText() -> std::string
{
  if (sel_start == sel_end && !sel_active) return "";
  std::string text = "";

  // Normalize selection so s_start is always before s_end
  Vector2i s_start = sel_start, s_end = sel_end;
  if (s_start.y > s_end.y || (s_start.y == s_end.y && s_start.x > s_end.x)) {
    std::swap(s_start, s_end);
  }

  for (I64 r = s_start.y; r <= s_end.y; r++) {
    I64 row_len = RowLength(r);
    I64 c_min = (r == s_start.y) ? s_start.x : 0;
    I64 c_max = (r == s_end.y) ? s_end.x : row_len - 1;
    if (sel_block) {
      c_min = std::min(sel_start.x, sel_end.x);
      c_max = std::max(sel_start.x, sel_end.x);
    }
    std::string line;
    for (I64 c = std::max<I64>(c_min, 0); c <= c_max && c < row_len; c++) {
      const VtWindow::Cell *cell = CellAt(c, r);
      // A wide character's right half (rune 0) is part of it, not a space
      if (cell && cell->rune) {
        char u[5] = {};
        _EncodeUtf8(cell->rune, u);
        line += u;
      }
    }
    // A row the text ran on from continues on the next: no line break, and
    // its blanks are text. Where a row really ends, its blanks aren't.
    bool to_row_end = c_max >= row_len - 1;
    bool joined = !sel_block && to_row_end && RowWrapped(r);
    if (!joined && (to_row_end || sel_block)) {
      while (!line.empty() && line.back() == ' ') line.pop_back();
    }
    text += line;
    if (r < s_end.y && !joined) text += "\n";
  }
  return text;
}

auto TerminalUI::RowLength(I64 row) const -> I64
{
  if (row < 0) {
    I64 sb_idx = (I64)m_vt.scrollback.size() + row;
    return sb_idx >= 0 ? (I64)m_vt.scrollback[sb_idx].size() : 0;
  }
  return row < m_vt.screen_size.y ? m_vt.screen_size.x : 0;
}

auto TerminalUI::RowWrapped(I64 row) const -> bool
{
  I64 len = RowLength(row);
  const VtWindow::Cell *last = len > 0 ? CellAt(len - 1, row) : nullptr;
  return last && (last->attrs & VtWindow::ATTR_WRAPPED);
}

auto TerminalUI::CopyToClipboard() -> void
{
  std::string text = GetSelectedText();
  if (!text.empty()) {
    SDL_SetClipboardText(text.c_str());
  }
}

auto TerminalUI::ParseCopyOnSelect(std::string_view value) -> CopyOnSelect
{
  if (value == "clipboard") return CopyOnSelect::CLIPBOARD;
  if (value == "primary") return CopyOnSelect::PRIMARY;
  return CopyOnSelect::OFF;
}

auto TerminalUI::PasteFromSelection() -> void
{
  if (copy_on_select != CopyOnSelect::PRIMARY) {
    PasteFromClipboard();
    return;
  }
  std::string text = Clipboard::GetPrimaryText();
  if (!text.empty()) Paste(text);
}

auto TerminalUI::PasteFromClipboard() -> void
{
  std::string text = Clipboard::GetText();
  if (!text.empty()) {
    Paste(text);
  }
}

auto TerminalUI::Paste(std::string_view text) -> void
{
  std::string bytes = m_vt.bracketed_paste ? "\x1b[200~" + std::string(text) + "\x1b[201~" : std::string(text);
  Write({(U8*)bytes.data(), bytes.size()});
}

auto TerminalUI::PasteWhenReady(std::string text) -> void
{
  this->pending_paste = std::move(text);
  this->pending_paste_since = SDL_GetTicks();
}

void TerminalUI::UpdateSearchMatches()
{
  search_matches.clear();
  search_selected_match = -1;
  if (search_query.empty()) return;

  std::string query_lower = search_query;
  for (auto &c : query_lower) c = (char)tolower(c);

  Vector2i tty_size = m_tty.Size();
  I64 sb_size = (I64)m_vt.scrollback.size();

  // 1. Search scrollback buffer (logical_y from -sb_size to -1)
  for (I64 i = 0; i < sb_size; i++) {
    I64 logical_y = i - sb_size;
    std::string line_text;
    const auto &row_cells = m_vt.scrollback[i];
    line_text.reserve(row_cells.size());
    for (const auto &cell : row_cells) {
      char c = cell.rune ? (char)cell.rune : ' ';
      line_text += (char)tolower(c);
    }
    size_t pos = 0;
    while ((pos = line_text.find(query_lower, pos)) != std::string::npos) {
      search_matches.push_back({
        .logical_y = logical_y,
        .col_start = (int)pos,
        .col_end = (int)(pos + query_lower.size())
      });
      pos += query_lower.size();
    }
  }

  // 2. Search active screen (logical_y from 0 to tty_size.y - 1)
  for (I64 y = 0; y < tty_size.y; y++) {
    std::string line_text;
    line_text.reserve(tty_size.x);
    for (I64 x = 0; x < tty_size.x; x++) {
      I64 idx = x + y * tty_size.x;
      char c = ' ';
      if (idx >= 0 && idx < (I64)m_vt.screen.size()) {
        c = m_vt.screen[idx].rune ? (char)m_vt.screen[idx].rune : ' ';
      }
      line_text += (char)tolower(c);
    }
    size_t pos = 0;
    while ((pos = line_text.find(query_lower, pos)) != std::string::npos) {
      search_matches.push_back({
        .logical_y = y,
        .col_start = (int)pos,
        .col_end = (int)(pos + query_lower.size())
      });
      pos += query_lower.size();
    }
  }

  if (!search_matches.empty()) {
    search_selected_match = 0;
    I64 match_y = search_matches[0].logical_y;
    if (match_y < 0) {
      scroll_offset = -match_y;
    } else {
      scroll_offset = 0;
    }
  }
}

void TerminalUI::SearchNextMatch()
{
  if (search_matches.empty()) return;
  search_selected_match = (search_selected_match + 1) % (int)search_matches.size();
  I64 match_y = search_matches[search_selected_match].logical_y;
  if (match_y < 0) {
    scroll_offset = -match_y;
  } else {
    scroll_offset = 0;
  }
}

void TerminalUI::SearchPrevMatch()
{
  if (search_matches.empty()) return;
  search_selected_match = (search_selected_match > 0)
    ? search_selected_match - 1
    : (int)search_matches.size() - 1;
  I64 match_y = search_matches[search_selected_match].logical_y;
  if (match_y < 0) {
    scroll_offset = -match_y;
  } else {
    scroll_offset = 0;
  }
}

void TerminalUI::Restart()
{
  m_tty.Restart();
  m_vt = VtWindow(m_tty.Size().x, m_tty.Size().y);
  selecting = false;
  sel_active = false;
  sel_block = false;
  sel_start = sel_end = {0, 0};
  sel_rows_scrolled = 0;
  is_process_exited = false;
  exit_code = 0;
  scroll_offset = 0;
  search_open = false;
  search_matches.clear();
  search_selected_match = -1;
}

auto TerminalUI::CellAt(I64 col, I64 row) const -> const VtWindow::Cell *
{
  I64 w = m_vt.screen_size.x;
  if (col < 0) return nullptr;
  if (row < 0) {
    // Its own width: the screen's when it scrolled off, maybe not now's
    I64 sb_idx = (I64)m_vt.scrollback.size() + row;
    if (sb_idx < 0) return nullptr;
    const auto &line = m_vt.scrollback[sb_idx];
    return col < (I64)line.size() ? &line[col] : nullptr;
  }
  if (col >= w) return nullptr;
  I64 idx = col + row * w;
  return row < m_vt.screen_size.y && idx < (I64)m_vt.screen.size() ? &m_vt.screen[idx] : nullptr;
}

// Whether row `row`'s first cell carries an OSC 133 mark.
static bool _RowMarked(const TerminalUI &term, I64 row, U16 mark)
{
  const VtWindow::Cell *cell = term.CellAt(0, row);
  return cell && (cell->attrs & mark);
}

auto TerminalUI::JumpToPrompt(int dir) -> bool
{
  if (m_vt.alt_screen_active || dir == 0) return false;
  I64 lo = -(I64)m_vt.scrollback.size(), hi = m_vt.screen_size.y - 1;
  I64 top = -scroll_offset;
  I64 found = 0;
  bool any = false;
  for (I64 r = top + (dir < 0 ? -1 : 1); r >= lo && r <= hi; r += dir < 0 ? -1 : 1) {
    if (_RowMarked(*this, r, VtWindow::ATTR_PROMPT)) {
      found = r;
      any = true;
      break;
    }
  }
  if (!any) return false;
  I64 offset = std::clamp<I64>(-found, 0, (I64)m_vt.scrollback.size());
  if (offset == scroll_offset) return false;
  scroll_offset = offset;
  return true;
}

auto TerminalUI::SelectCommandOutput() -> bool
{
  if (m_vt.alt_screen_active) return false;
  I64 lo = -(I64)m_vt.scrollback.size(), hi = m_vt.screen_size.y - 1;
  // At the bottom, the last command's; scrolled up (to a prompt, say), the
  // first that starts in view, else the last above it.
  I64 top = -scroll_offset;
  I64 first = lo - 1;
  if (scroll_offset > 0) {
    for (I64 r = top; r <= std::min(hi, top + m_vt.screen_size.y - 1); r++) {
      if (_RowMarked(*this, r, VtWindow::ATTR_OUTPUT)) {
        first = r;
        break;
      }
    }
  }
  if (first < lo) {
    first = scroll_offset > 0 ? top - 1 : hi;
    while (first >= lo && !_RowMarked(*this, first, VtWindow::ATTR_OUTPUT)) first--;
  }
  if (first < lo) return false;
  // Up to the next prompt; without one (still running), the screen's end.
  I64 last = first + 1;
  while (last <= hi && !_RowMarked(*this, last, VtWindow::ATTR_PROMPT)) last++;
  last--;
  auto blank = [&](I64 row) {
    for (I64 c = 0; c < RowLength(row); c++) {
      const VtWindow::Cell *cell = CellAt(c, row);
      if (cell && cell->rune != ' ' && cell->rune != 0) return false;
    }
    return true;
  };
  while (last >= first && blank(last)) last--;
  if (last < first) return false;
  selecting = false;
  sel_block = false;
  sel_unit = SelUnit::LINE;
  sel_active = true;
  sel_start = sel_anchor_start = {0, first};
  sel_end = sel_anchor_end = {std::max<I64>(RowLength(last) - 1, 0), last};
  if (first < -scroll_offset) scroll_offset = std::clamp<I64>(-first, 0, (I64)m_vt.scrollback.size());
  return true;
}

auto TerminalUI::CellUnder(F32 x, F32 y) const -> Vector2i
{
  I64 col = (I64)std::floor((x - m_text_origin.x) / m_chr_dims.x);
  I64 row = (I64)std::floor((y - m_text_origin.y) / m_chr_dims.y) - scroll_offset;
  col = std::clamp<I64>(col, 0, std::max<I64>(m_vt.screen_size.x - 1, 0));
  return {col, row};
}

// Part of a word for a double-click: not a blank, not one of the word
// delimiters (by default foot's, and │, a box's side), so paths, flags and
// URLs come out whole.
static bool _IsWordCell(const VtWindow::Cell *cell, const std::u32string &delimiters)
{
  if (!cell) return false;
  Rune r = cell->rune;
  if (r == 0) return true; // the right half of a wide character
  if (r == ' ' || r == '\t') return false;
  return delimiters.find((char32_t)r) == std::u32string::npos;
}

void TerminalUI::UnitRange(Vector2i at, SelUnit unit, Vector2i &start, Vector2i &end) const
{
  start = end = at;
  if (unit == SelUnit::LINE) {
    start.x = 0;
    end.x = std::max<I64>(m_vt.screen_size.x - 1, 0);
  } else if (unit == SelUnit::WORD && _IsWordCell(CellAt(at.x, at.y), word_delimiters)) {
    while (_IsWordCell(CellAt(start.x - 1, at.y), word_delimiters)) start.x--;
    while (_IsWordCell(CellAt(end.x + 1, at.y), word_delimiters)) end.x++;
  }
  // A blank or a delimiter is a word of its own, one cell
}

void TerminalUI::ExtendSelection(Vector2i at)
{
  if (sel_unit == SelUnit::CELL) {
    sel_start = sel_anchor_start;
    sel_end = at;
    return;
  }
  // Whole words or lines: from the anchor's far side to the pointer's
  Vector2i start, end;
  UnitRange(at, sel_unit, start, end);
  bool before = at.y < sel_anchor_start.y || (at.y == sel_anchor_start.y && at.x < sel_anchor_start.x);
  sel_start = before ? start : sel_anchor_start;
  sel_end = before ? sel_anchor_end : end;
  if (sel_end.y < sel_anchor_end.y || (sel_end.y == sel_anchor_end.y && sel_end.x < sel_anchor_end.x)) {
    sel_end = sel_anchor_end;
  }
}

auto TerminalUI::InSelection(I64 col, I64 row) const -> bool
{
  Vector2i a = sel_start;
  Vector2i b = sel_end;
  if (sel_block) {
    return row >= std::min(a.y, b.y) && row <= std::max(a.y, b.y) &&
           col >= std::min(a.x, b.x) && col <= std::max(a.x, b.x);
  }
  if (a.y > b.y || (a.y == b.y && a.x > b.x)) {
    std::swap(a, b);
  }
  if (row < a.y || row > b.y) return false;
  if (row == a.y && col < a.x) return false;
  if (row == b.y && col > b.x) return false;
  return true;
}

auto TerminalUI::UrlAt(Vector2i at) const -> std::string
{
  std::string line_text;
  for (I64 x = 0; x < m_vt.screen_size.x; x++) {
    const VtWindow::Cell *cell = CellAt(x, at.y);
    // A URL is ASCII; anything else (a wide character's halves too) ends it
    line_text += (cell && cell->rune > ' ' && cell->rune < 0x7F) ? (char)cell->rune : ' ';
  }
  size_t pos = 0;
  while ((pos = line_text.find("http", pos)) != std::string::npos) {
    if (line_text.compare(pos, 7, "http://") == 0 || line_text.compare(pos, 8, "https://") == 0) {
      size_t end = line_text.find_first_of(" \"'<>", pos);
      if (end == std::string::npos) end = line_text.size();
      if (at.x >= (I64)pos && at.x < (I64)end) return line_text.substr(pos, end - pos);
      pos = end;
    } else {
      pos++;
    }
  }
  return "";
}

auto TerminalUI::UrlModifier() -> SDL_Keymod
{
#if defined(__APPLE__)
  return SDL_KMOD_GUI;
#else
  return SDL_KMOD_CTRL;
#endif
}

// A press on the scrollbar, and the drag it starts. The scrollbar takes the
// mouse even from a program that reads it, and before the press focuses the
// terminal.
auto TerminalUI::ScrollbarEvent(SDL_Event &event) -> bool
{
  auto scroll_to = [&](F32 offset) {
    I64 scrollback = m_vt.scrollback.size();
    scroll_offset = std::clamp<I64>(scrollback - (I64)std::lround(offset), 0, scrollback);
  };
  switch (event.type) {
  case SDL_EVENT_MOUSE_BUTTON_DOWN: {
    F32 offset = 0;
    if (event.button.button != SDL_BUTTON_LEFT || !this->scrollbar.Press(event.button.x, event.button.y, &offset)) return false;
    scroll_to(offset);
    return true;
  }
  case SDL_EVENT_MOUSE_MOTION:
    if (!this->scrollbar.Dragging()) return false;
    scroll_to(this->scrollbar.DragTo(event.motion.x, event.motion.y));
    return true;
  case SDL_EVENT_MOUSE_BUTTON_UP:
    if (!this->scrollbar.Dragging()) return false;
    this->scrollbar.Release();
    return true;
  default:
    return false;
  }
}

auto TerminalUI::Event(SDL_Event &event) -> bool
{
  if (this->ScrollbarEvent(event)) return true;
  if (!is_focused) {
    return false;
  }

  if (!is_process_exited && m_tty.HasExited(&exit_code)) {
    is_process_exited = true;
  }

  // A kitty key waiting for its text that another key came before: sent
  // without it.
  if (!kitty_pending.empty() && event.type != SDL_EVENT_TEXT_INPUT) FlushKittyPending();

  if (is_process_exited) {
    if (event.type == SDL_EVENT_KEY_DOWN) {
      if (event.key.key == SDLK_RETURN || event.key.key == SDLK_KP_ENTER || event.key.key == SDLK_R) {
        Restart();
        return true;
      }
    }
  }

  if (event.type == SDL_EVENT_KEY_DOWN) {
    if (((event.key.mod & SDL_KMOD_GUI) && event.key.key == SDLK_F) ||
        ((event.key.mod & SDL_KMOD_CTRL) && (event.key.mod & SDL_KMOD_SHIFT) && event.key.key == SDLK_F) ||
        ((event.key.mod & SDL_KMOD_CTRL) && event.key.key == SDLK_F)) {
      search_open = !search_open;
      if (search_open) {
        UpdateSearchMatches();
      }
      return true;
    }
  }

  if (search_open) {
    if (event.type == SDL_EVENT_TEXT_INPUT) {
      search_query += event.text.text;
      UpdateSearchMatches();
      return true;
    }
    if (event.type == SDL_EVENT_KEY_DOWN) {
      if (event.key.key == SDLK_ESCAPE) {
        search_open = false;
        return true;
      }
      if (event.key.key == SDLK_BACKSPACE) {
        if (!search_query.empty()) {
          search_query.pop_back();
          UpdateSearchMatches();
        }
        return true;
      }
      if (event.key.key == SDLK_RETURN || event.key.key == SDLK_KP_ENTER) {
        if (event.key.mod & SDL_KMOD_SHIFT) {
          SearchPrevMatch();
        } else {
          SearchNextMatch();
        }
        return true;
      }
    }
  }

  switch (event.type) {
  case SDL_EVENT_TEXT_INPUT:
    if (!kitty_pending.empty()) {
      // The key's text, as code points before its final byte
      std::string cps;
      const char *p = event.text.text;
      size_t len = strlen(p);
      while (len > 0) {
        Uint32 cp = SDL_StepUTF8(&p, &len);
        if (!cps.empty()) cps += ':';
        cps += std::to_string(cp);
      }
      std::string seq = kitty_pending.substr(0, kitty_pending.size() - 1) + ";" + cps + kitty_pending.back();
      kitty_pending.clear();
      Write({(U8*)seq.data(), seq.size()});
      return true;
    }
    if (drop_text_input) {
      drop_text_input = false;
      return true;
    }
    {
      std::span<U8> bytes((U8*)event.text.text, strlen(event.text.text));
      Write(bytes);
    }
    return true;
  case SDL_EVENT_KEY_DOWN:
    {
      drop_text_input = false;
      blink_epoch = SDL_GetTicks();
      if (event.key.mod & SDL_KMOD_GUI) {
        if (event.key.key == SDLK_C) {
          CopyToClipboard();
          return true;
        } else if (event.key.key == SDLK_V) {
          PasteFromClipboard();
          return true;
        }
      }
      if ((event.key.mod & SDL_KMOD_CTRL) && (event.key.mod & SDL_KMOD_SHIFT)) {
        if (event.key.key == SDLK_C) {
          CopyToClipboard();
          return true;
        } else if (event.key.key == SDLK_V) {
          PasteFromClipboard();
          return true;
        }
      }
      if ((event.key.mod & SDL_KMOD_SHIFT) && event.key.key == SDLK_INSERT) {
        PasteFromClipboard();
        return true;
      }
      bool meta = AltIsMeta(event.key.mod);
      if (int kitty = m_vt.KittyFlags()) {
        // A program asked for the kitty keyboard protocol (CSI > flags u)
        TerminalKey::KittyKey key = TerminalKey::Kitty(event.key, kitty, meta, m_vt.app_cursor_keys);
        if (key.wants_text) {
          kitty_pending = key.seq;
          return true;
        }
        if (!key.seq.empty()) {
          this->Write({(U8*)key.seq.data(), key.seq.size()});
          // A key that types text went as a key: its text isn't sent too
          drop_text_input = key.text_key;
          return true;
        }
        break;
      }
      std::string seq = TranslateKey(event.key, meta, m_vt.app_cursor_keys);
      if (!seq.empty()) {
        this->Write({(U8*)seq.data(), seq.size()});
        // Alt+B sent as Esc b: the "∫" Option+B makes on macOS comes next as
        // text, and isn't sent too. Other keys' text (if any) is left alone:
        // text without a key-down of its own (an input method's) follows them.
        drop_text_input = meta && seq.size() >= 2 && seq[0] == '\x1b' && seq[1] != '[' && seq[1] != 'O';
        return true;
      }
    }
    break;
  case SDL_EVENT_KEY_UP:
    // Releases, for a program that asked for them (kitty flag 2)
    if (!search_open && (m_vt.KittyFlags() & TerminalKey::KITTY_EVENT_TYPES)) {
      TerminalKey::KittyKey key = TerminalKey::Kitty(event.key, m_vt.KittyFlags(), AltIsMeta(event.key.mod), m_vt.app_cursor_keys);
      if (!key.seq.empty()) {
        this->Write({(U8*)key.seq.data(), key.seq.size()});
        return true;
      }
    }
    break;
  case SDL_EVENT_MOUSE_WHEEL:
    if (m_vt.mouse_reporting) {
      Vector2i cell = MouseCell(event.wheel.mouse_x, event.wheel.mouse_y);
      // button 64 = scroll up, 65 = scroll down
      int steps = (int)(event.wheel.y < 0 ? -event.wheel.y : event.wheel.y);
      if (steps < 1) steps = 1;
      int button = (event.wheel.y > 0 ? 64 : 65) | _MouseMods(SDL_GetModState());
      for (int i = 0; i < steps; i++) SendMouse(button, cell, false);
      return true;
    } else if (m_vt.alt_screen_active && m_vt.alt_scroll) {
      // Alternate scroll: a program on the alternate screen that doesn't
      // read the mouse (less, man) gets arrow keys, three a notch.
      float wy = event.wheel.direction == SDL_MOUSEWHEEL_FLIPPED ? -event.wheel.y : event.wheel.y;
      int lines = (int)std::lround(std::fabs(wy) * 3);
      if (lines < 1) lines = 1;
      const char *arrow = wy > 0 ? (m_vt.app_cursor_keys ? "\x1bOA" : "\x1b[A")
                                 : (m_vt.app_cursor_keys ? "\x1bOB" : "\x1b[B");
      std::string keys;
      for (int i = 0; i < lines; i++) keys += arrow;
      Write({(U8 *)keys.data(), keys.size()});
      return true;
    } else {
      // Positive is a scroll up (away from the user), which goes back into the
      // history; a flipped (natural scrolling) wheel reports it negated.
      float wy = event.wheel.direction == SDL_MOUSEWHEEL_FLIPPED ? -event.wheel.y : event.wheel.y;
      scroll_offset += (I64)(wy * 3);
      if (scroll_offset < 0) scroll_offset = 0;
      if (scroll_offset > (I64)m_vt.scrollback.size()) scroll_offset = m_vt.scrollback.size();
      return true;
    }
    break;
  case SDL_EVENT_MOUSE_MOTION:
    last_mouse_x = event.motion.x;
    last_mouse_y = event.motion.y;
    if (mouse_button_held >= 0 && !(event.motion.state & SDL_BUTTON_MASK(mouse_button_held + 1))) {
      mouse_button_held = -1; // its release went elsewhere
    }
    // Motion reports: drags of a reported press (?1002, ?1003), and any
    // motion over the text (?1003). Shift keeps the mouse for selecting.
    if (m_vt.mouse_reporting && !selecting && !(SDL_GetModState() & SDL_KMOD_SHIFT)) {
      SDL_FPoint point = {event.motion.x, event.motion.y};
      bool drag = mouse_button_held >= 0 && m_vt.mouse_tracking >= 1002;
      bool hover = mouse_button_held < 0 && m_vt.mouse_tracking == 1003 && SDL_PointInRectFloat(&point, &m_viewport);
      if (drag || hover) {
        Vector2i cell = MouseCell(event.motion.x, event.motion.y);
        if (cell != mouse_last_cell) {
          mouse_last_cell = cell;
          SendMouse(32 + (drag ? mouse_button_held : 3) + _MouseMods(SDL_GetModState()), cell, false);
        }
        return true;
      }
    }
    // The release went elsewhere (the window dragged by its title bar, a tab
    // switched, a program turned mouse reporting on): with the button up, the
    // pointer moving on doesn't extend the selection.
    if (selecting && !(event.motion.state & SDL_BUTTON_LMASK)) {
      selecting = false;
    }
    // Only a drag that started here selects (with a program reading the
    // mouse, a Shift+drag)
    if (selecting) {
      ExtendSelection(CellUnder(event.motion.x, event.motion.y));
      return true;
    }
    break;
  case SDL_EVENT_MOUSE_BUTTON_DOWN:
  case SDL_EVENT_MOUSE_BUTTON_UP: {
    // The focused terminal sees presses anywhere in the window: one on the tab
    // bar or a toolbar button is theirs, not the start of a selection on the
    // row above the text.
    SDL_FPoint point = {event.button.x, event.button.y};
    if (event.type == SDL_EVENT_MOUSE_BUTTON_DOWN && !SDL_PointInRectFloat(&point, &m_viewport)) {
      return false;
    }
  }
    // Shift keeps the mouse from a program that reads it, for selecting
    // (as in xterm and foot); a drag started that way ends here too.
    bool shift = (SDL_GetModState() & SDL_KMOD_SHIFT) != 0;
    bool finishing_drag = event.type == SDL_EVENT_MOUSE_BUTTON_UP && selecting;
    if (m_vt.mouse_reporting && !shift && !finishing_drag) {
      Vector2i cell = MouseCell(event.button.x, event.button.y);
      // SDL's 1-3 (left, middle, right) are 0-2; the side buttons 128, 129
      int button = event.button.button <= 3 ? event.button.button - 1 : 128 + (event.button.button - 4);
      bool release = (event.type == SDL_EVENT_MOUSE_BUTTON_UP);
      if (event.button.button <= 3) {
        mouse_button_held = release ? -1 : button;
        mouse_last_cell = cell;
      }
      SendMouse(button | _MouseMods(SDL_GetModState()), cell, release);
      return true;
    } else {
      if (event.button.button == SDL_BUTTON_MIDDLE) {
        if (event.type == SDL_EVENT_MOUSE_BUTTON_DOWN) {
          PasteFromSelection();
        }
        return true;
      }
      if (event.button.button == SDL_BUTTON_LEFT) {
        float mx = event.button.x;
        float my = event.button.y;
        Vector2i at = CellUnder(mx, my);

        if (event.type == SDL_EVENT_MOUSE_BUTTON_DOWN) {
          // Clicks cycle cell, word, line (a fourth click is a press again)
          int clicks = std::max<int>(event.button.clicks, 1);
          sel_unit = (SelUnit)((clicks - 1) % 3);
          UnitRange(at, sel_unit, sel_anchor_start, sel_anchor_end);
          sel_start = sel_anchor_start;
          sel_end = sel_anchor_end;
          sel_active = sel_unit != SelUnit::CELL;
          // Alt (Option) + drag: a block, for columns of output
          sel_block = sel_unit == SelUnit::CELL && (SDL_GetModState() & SDL_KMOD_ALT);
          selecting = true;
        } else if (event.type == SDL_EVENT_MOUSE_BUTTON_UP) {
          if (!selecting) return true;
          selecting = false;
          ExtendSelection(at);
          if (sel_unit == SelUnit::CELL && sel_start == sel_end && (SDL_GetModState() & UrlModifier())) {
             // Cmd/Ctrl + click on a URL opens it (as its hover underline shows)
             std::string url = UrlAt(at);
             if (!url.empty() && open_url) open_url(url.c_str());
          } else if (copy_on_select == CopyOnSelect::CLIPBOARD) {
             CopyToClipboard();
          } else if (copy_on_select == CopyOnSelect::PRIMARY) {
             std::string text = GetSelectedText();
             if (!text.empty()) Clipboard::SetPrimaryText(text);
          }
        }
        return true;
      }
    }
    break;
  }

  return false;
}

static
int _EncodeUtf8(Rune r, char *buf)
{
  if (r < 0x80) {
    buf[0] = (char)r;
    return 1;
  } else if (r < 0x800) {
    buf[0] = (char)(0xC0 | (r >> 6));
    buf[1] = (char)(0x80 | (r & 0x3F));
    return 2;
  } else if (r < 0x10000) {
    buf[0] = (char)(0xE0 | (r >> 12));
    buf[1] = (char)(0x80 | ((r >> 6) & 0x3F));
    buf[2] = (char)(0x80 | (r & 0x3F));
    return 3;
  } else {
    buf[0] = (char)(0xF0 | (r >> 18));
    buf[1] = (char)(0x80 | ((r >> 12) & 0x3F));
    buf[2] = (char)(0x80 | ((r >> 6) & 0x3F));
    buf[3] = (char)(0x80 | (r & 0x3F));
    return 4;
  }
}

// a and b mixed, half and half (a dim colour: the text's halfway to its background).
static Rgba _Mix(Rgba a, Rgba b)
{
  Rgba out = 0;
  for (int shift = 0; shift < 32; shift += 8) {
    U32 ca = (a >> shift) & 0xFF, cb = (b >> shift) & 0xFF;
    out |= ((ca + cb) / 2) << shift;
  }
  return out;
}

// Where a cell's lines go, from the font: its baseline and line thickness.
struct _CellLines
{
  F32 ascent; // the top of the cell's glyphs to their baseline
  F32 glyph_dy;
  F32 thickness;
  Vector2f origin;
};

// A cell's underline (SGR 4, 4:n, 21), strikethrough (9) and overline (53).
// Curly and dotted ones follow the text area's grid, so they run on from
// cell to cell.
static void _DrawCellLines(GfxBuilder &gfx, const _CellLines &l, Rect r, U16 attrs, Rgba text_color, Rgba ul_color)
{
  F32 t = l.thickness;
  F32 baseline = r.y + l.glyph_dy + l.ascent;
  switch (VtWindow::UnderlineOf(attrs)) {
  case VtWindow::Underline::None:
    break;
  case VtWindow::Underline::Single:
    gfx.AddRect(ul_color, {r.x, std::min(baseline + t, r.y + r.h - t), r.w, t});
    break;
  case VtWindow::Underline::Double: {
    F32 y = std::min(baseline + t, r.y + r.h - 3 * t);
    gfx.AddRect(ul_color, {r.x, y, r.w, t});
    gfx.AddRect(ul_color, {r.x, y + 2 * t, r.w, t});
    break;
  }
  case VtWindow::Underline::Curly: {
    // A triangle wave, one period a cell wide, in steps of a line's thickness
    F32 amplitude = std::max(t, std::round(l.ascent / 8));
    F32 top = std::min(baseline + t, r.y + r.h - amplitude - t);
    F32 period = r.w;
    for (F32 px = 0; px < r.w; px += t) {
      F32 phase = std::fmod(r.x + px - l.origin.x, period) / period;
      F32 wave = phase < 0.5f ? phase * 2 : 2 - phase * 2;
      gfx.AddRect(ul_color, {r.x + px, std::round(top + wave * amplitude), std::min(t, r.w - px), t});
    }
    break;
  }
  case VtWindow::Underline::Dotted: {
    F32 y = std::min(baseline + t, r.y + r.h - t);
    F32 step = 2 * t;
    F32 first = step - std::fmod(r.x - l.origin.x, step);
    if (first >= step) first = 0;
    for (F32 px = first; px < r.w; px += step) gfx.AddRect(ul_color, {r.x + px, y, std::min(t, r.w - px), t});
    break;
  }
  case VtWindow::Underline::Dashed:
    // A dash half a cell long in each cell, so the gaps show
    gfx.AddRect(ul_color, {std::round(r.x + r.w * 0.25f), std::min(baseline + t, r.y + r.h - t), std::round(r.w * 0.5f), t});
    break;
  }
  if (attrs & VtWindow::ATTR_STRIKE) {
    // Through the middle of the lowercase letters
    gfx.AddRect(text_color, {r.x, std::round(baseline - l.ascent * 0.3f - t / 2), r.w, t});
  }
  if (attrs & VtWindow::ATTR_OVERLINE) {
    gfx.AddRect(text_color, {r.x, r.y + l.glyph_dy, r.w, t});
  }
}

// Reads what the shell wrote and answers the program's queries. Draw does
// it, and the window does it every frame for the terminals it doesn't draw
// (tabs in the background), so their output, title and notifications keep up.
auto TerminalUI::FlushKittyPending() -> void
{
  if (kitty_pending.empty()) return;
  std::string seq = std::move(kitty_pending);
  kitty_pending.clear();
  Write({(U8*)seq.data(), seq.size()});
}

auto TerminalUI::Pump() -> void
{
  // Its text didn't come within the frame (a dead key): the key goes alone.
  FlushKittyPending();
  if (remote_client) {
    auto response = m_vt.Flush();
    if (!response.empty()) {
      Write(response);
    }
  } else {
    for (;;) {
      auto buf = std::array<U8, 1024>();
      auto [ok, bytes_read] = m_tty.Read(buf.size(), buf.data());

      if (ok && bytes_read>0) {
        std::span span = buf;
        WriteOutput(span.subspan(0, bytes_read));
        auto response = m_vt.Flush();
        if (!response.empty()) {
          auto [write_ok, _] = m_tty.Write(response.size(), response.data());
          if (!write_ok) {
            Doctor::LogWarning("TerminalUI: failed to write response to tty");
          }
        }
      } else {
        break;
      }
    }
    // Here, not only in Event: otherwise the "Process completed" banner waited
    // for the next key press after the shell exited.
    if (!is_process_exited && m_tty.HasExited(&exit_code)) {
      is_process_exited = true;
    }
  }
}

auto TerminalUI::Draw(ResourcePack &res, GfxBuilder &gfx) -> void
{
  const char *font_id = _TermFont(res);
  // Bold text in the bold face, where the window has one.
  const char *bold_font_id = res.GetFont("font.terminal.bold") ? "font.terminal.bold" : font_id;
  // Italic (SGR 3), and bold italic, likewise.
  const char *italic_font_id = res.GetFont("font.terminal.italic") ? "font.terminal.italic" : font_id;
  const char *bold_italic_font_id = res.GetFont("font.terminal.bold_italic") ? "font.terminal.bold_italic" : bold_font_id;
  Vector2f chr_dims = _CellDims(res, font_id, line_height, letter_spacing);
  // The glyphs' own size, centred in the cell.
  Vector2f glyph = GetTextSize(res, font_id, "m");
  F32 glyph_h = glyph.y;
  F32 glyph_dy = (chr_dims.y - glyph_h) / 2;
  F32 glyph_dx = (chr_dims.x - glyph.x) / 2;
  // Runs of glyphs are shaped together (ligatures), which only lines them up
  // with the cells while there's no spacing between them, and in the regular
  // face: a bold one's glyphs are wider (made bold, wider still), so each
  // goes in its own cell.
  bool shape_runs = letter_spacing == 0.0f;
  // The cursor's style, and whether it's in the off half of a blink.
  VtWindow::CursorStyle cursor_style = m_vt.cursor_style_set ? m_vt.cursor_style : default_cursor_style;
  bool cursor_blinks = m_vt.cursor_style_set ? m_vt.cursor_blink : default_cursor_blink;
  static constexpr Uint64 BLINK_MS = 530;
  bool cursor_blinked_off = cursor_blinks && is_focused && ((SDL_GetTicks() - blink_epoch) / BLINK_MS) % 2 == 1;
  Vector2f origin = m_text_origin;
  // Underlines and strikethrough: the font's baseline, scaled to the glyphs'
  // drawn height, and a line as thick as the font size calls for.
  _CellLines lines = {};
  {
    TTF_Font *ttf = res.GetFont(font_id);
    F32 ascent_ratio = ttf && TTF_GetFontHeight(ttf) > 0 ? (F32)TTF_GetFontAscent(ttf) / (F32)TTF_GetFontHeight(ttf) : 0.8f;
    lines = {glyph_h * ascent_ratio, glyph_dy, std::max(1.0f, std::round(glyph_h / 14)), origin};
  }
  // Blinking text (SGR 5) is hidden in the off half of its own blink.
  static constexpr Uint64 TEXT_BLINK_MS = 600;
  bool text_blinked_off = (SDL_GetTicks() / TEXT_BLINK_MS) % 2 == 1;
  Vector2i tty_size = remote_client ? m_vt.screen_size : m_tty.Size();

  gfx.AddRect(colorscheme.background, m_viewport);

  Pump();

  // Focus reports (?1004): the program is told when this terminal gains or
  // loses the keyboard, the window's included. Off, it's kept in step, so
  // turning it on doesn't send a report of its own.
  bool focused_now = is_focused && window_focused;
  if (m_vt.focus_reporting && focused_now != focus_reported) {
    Send(focused_now ? "\x1b[I" : "\x1b[O");
  }
  focus_reported = focused_now;

  // While a program's redraw is under way (synchronized output), the screen
  // as it was before it began.
  if (m_vt.synchronized && m_vt.sync_count != sync_count_seen) {
    sync_count_seen = m_vt.sync_count;
    sync_since = SDL_GetTicks();
  }
  bool frozen = m_vt.synchronized && SDL_GetTicks() - sync_since < SYNC_TIMEOUT_MS &&
                m_vt.sync_screen.size() == m_vt.screen.size();
  const VtWindow::Screen &screen = frozen ? m_vt.sync_screen : m_vt.screen;
  Vector2i vt_cursor = frozen ? m_vt.sync_cursor : m_vt.cursor;
  bool show_cursor = frozen ? m_vt.sync_show_cursor : m_vt.show_cursor;

  if (!this->pending_paste.empty()) {
    static constexpr Uint64 PASTE_WAIT_MS = 2000;
    if (m_vt.bracketed_paste) {
      Paste(this->pending_paste);
      this->pending_paste.clear();
    } else if (SDL_GetTicks() - this->pending_paste_since > PASTE_WAIT_MS) {
      if (this->pending_paste.find('\n') == std::string::npos) {
        Paste(this->pending_paste);
      } else {
        SDL_SetClipboardText(this->pending_paste.c_str());
      }
      this->pending_paste.clear();
    }
  }

  for (I64 y=0; y<tty_size.y; y++) {
    I64 logical_y = y - scroll_offset;
    std::string line_text;
    line_text.reserve(tty_size.x);
    for (I64 x=0; x<tty_size.x; x++) {
      VtWindow::Cell cell = {};
      if (logical_y < 0) {
        int sb_idx = m_vt.scrollback.size() + logical_y;
        if (sb_idx >= 0 && sb_idx < (int)m_vt.scrollback.size()) {
          if (x < (I64)m_vt.scrollback[sb_idx].size()) cell = m_vt.scrollback[sb_idx][x];
        }
      } else {
        I64 idx = x + logical_y * tty_size.x;
        if (idx >= 0 && idx < (I64)screen.size()) cell = screen[idx];
      }
      line_text += cell.rune ? (char)cell.rune : ' ';
    }
    
    struct UrlMatch { int start, end; std::string url; };
    std::vector<UrlMatch> urls;
    size_t pos = 0;
    while ((pos = line_text.find("http", pos)) != std::string::npos) {
      if (line_text.compare(pos, 7, "http://") == 0 || line_text.compare(pos, 8, "https://") == 0) {
        size_t end = pos;
        while (end < line_text.size() && line_text[end] != ' ' && line_text[end] != '\n' && line_text[end] != '\r' && line_text[end] != '"' && line_text[end] != '\'' && line_text[end] != '>' && line_text[end] != '<') {
          end++;
        }
        urls.push_back(UrlMatch{(int)pos, (int)end, line_text.substr(pos, end - pos)});
        pos = end;
      } else {
        pos++;
      }
    }

    // This row's search matches. They're in row and then column order, so
    // the cells walk them once (each cell checking every match took a
    // frame to 200 ms with a common letter and a full scrollback).
    UZ match_i = search_matches.size();
    if (search_open) {
      match_i = (UZ)(std::lower_bound(search_matches.begin(), search_matches.end(), logical_y,
                                      [](const auto &m, I64 row) { return m.logical_y < row; }) -
                     search_matches.begin());
    }

    std::string run_text;
    I64 run_start_x = -1;
    I64 run_cols = 0;
    Rgba run_color = 0;
    const char *run_font = font_id;
    bool run_plain = true; // neither bold nor italic: shaped in runs

    auto FlushRun = [&]() {
      if (run_start_x >= 0 && !run_text.empty()) {
        Rect r_run = {run_start_x * chr_dims.x + origin.x + glyph_dx, y * chr_dims.y + origin.y + glyph_dy,
                      (F32)run_cols * chr_dims.x, glyph_h};
        gfx.AddText(run_font, run_text, run_color, r_run);
        run_text.clear();
        run_start_x = -1;
        run_cols = 0;
      }
    };

    for (I64 x=0; x<tty_size.x; x++) {
      VtWindow::Cell cell = {};
      if (logical_y < 0) {
        int sb_idx = m_vt.scrollback.size() + logical_y;
        if (sb_idx >= 0 && sb_idx < (int)m_vt.scrollback.size()) {
          if (x < (I64)m_vt.scrollback[sb_idx].size()) {
            cell = m_vt.scrollback[sb_idx][x];
          }
        }
      } else {
        I64 idx = x + logical_y * tty_size.x;
        if (idx >= 0 && idx < (I64)screen.size()) {
          cell = screen[idx];
        }
      }

      Rect r = {x*chr_dims.x+origin.x, y*chr_dims.y+origin.y, chr_dims.x, chr_dims.y};
      bool is_continuation = (cell.rune == 0);
      bool is_wide = false;
      if (!is_continuation && x + 1 < tty_size.x) {
        VtWindow::Cell next_cell = {};
        if (logical_y < 0) {
          int sb_idx = m_vt.scrollback.size() + logical_y;
          if (sb_idx >= 0 && sb_idx < (int)m_vt.scrollback.size()) {
            if (x + 1 < (I64)m_vt.scrollback[sb_idx].size()) next_cell = m_vt.scrollback[sb_idx][x + 1];
          }
        } else {
          I64 next_idx = (x + 1) + logical_y * tty_size.x;
          if (next_idx >= 0 && next_idx < (I64)screen.size()) next_cell = screen[next_idx];
        }
        if (next_cell.rune == 0 && cell.rune != 0 && cell.rune != ' ') {
          is_wide = true;
        }
      }

      bool selected = (selecting || sel_active || sel_start != sel_end) && InSelection(x, logical_y);

      // The cell's colors; reverse video (SGR 7) swaps them, defaults included,
      // so a reversed cell always has a background.
      bool has_bg = cell.bg.kind != TermColor::Kind::TEXT;
      bool bold = (cell.attrs & VtWindow::ATTR_BOLD) != 0;
      bool italic = (cell.attrs & VtWindow::ATTR_ITALIC) != 0;
      const char *cell_font = bold ? (italic ? bold_italic_font_id : bold_font_id) : (italic ? italic_font_id : font_id);
      TermColor fg = cell.fg;
      if (bold && bold_is_bright && fg.kind != TermColor::Kind::TEXT && fg.kind != TermColor::Kind::RGB) {
        fg.is_bright = true;
      }
      Rgba fg_color = colorscheme.Get(fg);
      Rgba bg_color = has_bg ? colorscheme.Get(cell.bg) : colorscheme.background;
      // Dim (SGR 2): the text halfway to its background
      if (cell.attrs & VtWindow::ATTR_DIM) fg_color = _Mix(fg_color, bg_color);
      if (cell.attrs & VtWindow::ATTR_REVERSE) {
        std::swap(fg_color, bg_color);
        has_bg = true;
      }
      Rgba text_color = fg_color;

      bool is_cursor_cell = (x == vt_cursor.x && logical_y == vt_cursor.y);
      if (is_cursor_cell && (show_cursor || is_focused) && !(show_cursor && cursor_blinked_off)) {
        if (show_cursor) {
          switch (cursor_style) {
          case VtWindow::CursorStyle::Block:
            gfx.AddRect(colorscheme.default_text, r);
            text_color = colorscheme.background;
            break;
          case VtWindow::CursorStyle::Bar: {
            if (has_bg) {
              gfx.AddRect(bg_color, r);
            }
            Rect bar = {r.x, r.y, 3.0f, r.h};
            gfx.AddRect(colorscheme.default_text, bar);
            break;
          }
          case VtWindow::CursorStyle::Underline: {
            if (has_bg) {
              gfx.AddRect(bg_color, r);
            }
            Rect underline = {r.x, r.y + r.h - 2.0f, r.w, 2.0f};
            gfx.AddRect(colorscheme.default_text, underline);
            break;
          }
          }
        } else {
          // Software cursor is hidden by TUI app (e.g. Claude Code \x1b[?25l), but terminal is focused.
          // Draw cell content with a hollow outline cursor box around it so the cursor position is always visible.
          if (has_bg) {
            gfx.AddRect(bg_color, r);
          }
          F32 bw = 1.0f;
          gfx.AddRect(colorscheme.default_text, {r.x, r.y, r.w, bw});
          gfx.AddRect(colorscheme.default_text, {r.x, r.y + r.h - bw, r.w, bw});
          gfx.AddRect(colorscheme.default_text, {r.x, r.y, bw, r.h});
          gfx.AddRect(colorscheme.default_text, {r.x + r.w - bw, r.y, bw, r.h});
        }
      } else {
        bool in_search_match = false;
        bool in_selected_search_match = false;
        while (match_i < search_matches.size() && search_matches[match_i].logical_y == logical_y &&
               search_matches[match_i].col_end <= x) {
          match_i++;
        }
        if (match_i < search_matches.size() && search_matches[match_i].logical_y == logical_y &&
            x >= search_matches[match_i].col_start) {
          in_search_match = true;
          in_selected_search_match = (int)match_i == search_selected_match;
        }

        bool is_url_hovered = false;
        for (const auto &u : urls) {
          if (x >= u.start && x < u.end) {
            if ((SDL_GetModState() & UrlModifier()) &&
                last_mouse_x >= origin.x + u.start * chr_dims.x &&
                last_mouse_x < origin.x + u.end * chr_dims.x &&
                last_mouse_y >= origin.y + y * chr_dims.y &&
                last_mouse_y < origin.y + (y + 1) * chr_dims.y) {
              is_url_hovered = true;
            }
            break;
          }
        }

        if (in_selected_search_match) {
          gfx.AddRect(0xFF8800EE, r);
          text_color = 0x000000FF;
        } else if (in_search_match) {
          gfx.AddRect(0xAA7700AA, r);
          text_color = 0xFFFFFFFF;
        } else if (selected) {
          gfx.AddRect(colorscheme.selection_bg, r);
          text_color = colorscheme.selection_fg;
        } else {
          if (is_url_hovered) {
             gfx.AddRect(Th(0x444444FF), r);
          } else if (has_bg) {
            gfx.AddRect(bg_color, r);
          }
          
          if (is_url_hovered) {
             Rect underline = {r.x, r.y + r.h - 1.0f, r.w, 1.0f};
             gfx.AddRect(fg_color, underline);
          }
        }
      }

      // Invisible text (SGR 8), and blinking text in its off half: the
      // background only.
      bool hidden = (cell.attrs & VtWindow::ATTR_INVISIBLE) ||
                    ((cell.attrs & VtWindow::ATTR_BLINK) && text_blinked_off);
      constexpr U16 LINES = VtWindow::ATTR_UNDERLINE_MASK | VtWindow::ATTR_STRIKE | VtWindow::ATTR_OVERLINE;
      if (!hidden && (cell.attrs & LINES)) {
        // The underline colour (SGR 58), unless the text's own colour was
        // replaced (selected, a search match, under the cursor)
        Rgba ul_color = cell.ul.kind != TermColor::Kind::TEXT && text_color == fg_color ? colorscheme.Get(cell.ul) : text_color;
        _DrawCellLines(gfx, lines, r, cell.attrs, text_color, ul_color);
      }

      // Text rendering: batch non-wide, non-space glyphs into runs for HarfBuzz
      // ligature shaping. Only in the regular face: a bold or italic one's
      // glyphs can be wider (made bold or slanted), so each goes in its cell.
      if (hidden || is_continuation || cell.rune == 0 || cell.rune == ' ') {
        FlushRun();
      } else if (is_wide) {
        FlushRun();
        char buf[5] = {};
        _EncodeUtf8(cell.rune, buf);
        Rect r_wide = {r.x + glyph_dx, r.y + glyph_dy, chr_dims.x * 2.0f, glyph_h};
        gfx.AddText(cell_font, buf, text_color, r_wide);
      } else {
        bool plain = !bold && !italic;
        if (shape_runs && plain && run_start_x >= 0 && run_color == text_color && run_plain &&
            run_start_x + run_cols == x) {
          char buf[5] = {};
          int n = _EncodeUtf8(cell.rune, buf);
          run_text.append(buf, n);
          run_cols++;
        } else {
          FlushRun();
          char buf[5] = {};
          int n = _EncodeUtf8(cell.rune, buf);
          run_text.append(buf, n);
          run_start_x = x;
          run_cols = 1;
          run_color = text_color;
          run_font = cell_font;
          run_plain = plain;
        }
      }
    }
    FlushRun();
  }

  // The scrollbar, over the scrollback: its offset counts lines from the top.
  I64 scrollback = m_vt.scrollback.size();
  if (scrollback > 0) {
    this->scrollbar.Place(m_viewport, ScrollAxis::VERTICAL, (F32)m_vt.screen_size.y, (F32)scrollback,
                          (F32)(scrollback - scroll_offset));
  } else {
    this->scrollbar.Hide();
  }
  this->scrollbar.Draw(gfx);

  // Process completed banner
  if (is_process_exited) {
    char banner_buf[128];
    snprintf(banner_buf, sizeof(banner_buf), "[Process completed (exit code %d) - Press Enter to restart]", exit_code);
    Rect banner_rect = {m_viewport.x + 8, m_viewport.y + m_viewport.h - glyph_h * 1.8f - 4, m_viewport.w - 16, glyph_h * 1.6f};
    gfx.AddRect(Th(0x331111EE), banner_rect);
    gfx.AddText(font_id, banner_buf, Th(0xFFAAAAFF), banner_rect);
  }

  // Search Bar Overlay
  if (search_open) {
    F32 bar_w = std::min(m_viewport.w - 20.0f, 320.0f);
    F32 bar_h = glyph_h + 10;
    F32 bar_x = m_viewport.x + m_viewport.w - bar_w - 15;
    F32 bar_y = m_viewport.y + 6;
    Rect bar_rect = {bar_x, bar_y, bar_w, bar_h};
    gfx.AddRect(Th(0x22252BEE), bar_rect);

    std::string match_info = (search_selected_match >= 0 && !search_matches.empty())
      ? TempStringBuf::Fmt(" (%d/%d)", search_selected_match + 1, (int)search_matches.size()).c_str()
      : (!search_query.empty() ? " (0/0)" : "");

    std::string text_to_draw = "Find: " + search_query + match_info;
    gfx.AddText(font_id, text_to_draw, Th(0xEEEEEEFF), {bar_x + 6, bar_y + 5, bar_w - 12, bar_h - 10});
  }
}

auto TerminalUI::Write(std::span<U8> bytes) -> void
{
  has_input = true;
  Send({(const char *)bytes.data(), bytes.size()});
}

auto TerminalUI::Send(std::string_view bytes) -> void
{
  if (remote_client && !remote_session_id.empty()) {
    remote_client->TermWrite(remote_session_id, std::string(bytes));
    return;
  }
  std::string data(bytes);
  this->m_tty.Write(data.size(), (U8 *)data.data());
}

auto TerminalUI::MouseCell(F32 x, F32 y) const -> Vector2i
{
  I64 col = (I64)std::floor((x - m_text_origin.x) / m_chr_dims.x) + 1;
  I64 row = (I64)std::floor((y - m_text_origin.y) / m_chr_dims.y) + 1;
  return {std::clamp<I64>(col, 1, std::max<I64>(m_vt.screen_size.x, 1)),
          std::clamp<I64>(row, 1, std::max<I64>(m_vt.screen_size.y, 1))};
}

auto TerminalUI::SendMouse(int code, Vector2i cell, bool release) -> void
{
  char buf[64];
  if (m_vt.mouse_sgr) {
    snprintf(buf, sizeof(buf), "\x1b[<%d;%d;%d%c", code, (int)cell.x, (int)cell.y, release ? 'm' : 'M');
  } else {
    // The old encoding: a release is button 3, and each number is a byte
    // (+32), so columns and rows past 223 can't be told.
    int b = release ? (code & ~3) | 3 : code;
    snprintf(buf, sizeof(buf), "\x1b[M%c%c%c", (char)(b + 32), (char)(std::min<I64>(cell.x, 223) + 32),
             (char)(std::min<I64>(cell.y, 223) + 32));
  }
  Write({(U8 *)buf, strlen(buf)});
}
