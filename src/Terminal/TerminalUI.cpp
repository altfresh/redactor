#include "TerminalUI.hpp"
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

auto TerminalUI::TranslateKey(const SDL_KeyboardEvent &key) -> std::string
{
  return TerminalKey::Translate(key);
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
  m_vt.Write(bytes);
  // Rows count up from the bottom of the scrollback: a row that scrolled up
  // is now that much further back, and the selection goes with its text.
  I64 moved = (I64)(m_vt.rows_scrolled - sel_rows_scrolled);
  sel_rows_scrolled = m_vt.rows_scrolled;
  if (moved > 0) {
    sel_start.y -= (int)moved;
    sel_end.y -= (int)moved;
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

auto TerminalUI::SetViewport(Rect rect, ResourcePack &res) -> void
{
  const char *font_id = _TermFont(res);
  Vector2f chr_dims = this->m_chr_dims = GetTextSize(res, font_id, "m");
  Vector2i prev_chars = remote_client ? m_vt.screen_size : m_tty.Size();
  Vector2i curr_chars = {(I64)floor(rect.w/chr_dims.x), (I64)floor(rect.h/chr_dims.y)};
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
}

auto TerminalUI::GetSelectedText() -> std::string
{
  if (sel_start == sel_end) return "";
  std::string text = "";

  // Normalize selection so s_start is always before s_end
  Vector2i s_start = sel_start, s_end = sel_end;
  if (s_start.y > s_end.y || (s_start.y == s_end.y && s_start.x > s_end.x)) {
    std::swap(s_start, s_end);
  }

  for (int r = s_start.y; r <= s_end.y; r++) {
    int c_min = (r == s_start.y) ? s_start.x : 0;
    int c_max = (r == s_end.y) ? s_end.x : m_vt.screen_size.x - 1;
    std::vector<VtWindow::Cell>* row_ptr = nullptr;
    if (r < 0) {
      int sb_idx = m_vt.scrollback.size() + r;
      if (sb_idx >= 0 && sb_idx < (int)m_vt.scrollback.size()) {
        row_ptr = &m_vt.scrollback[sb_idx];
      }
    } else if (r < m_vt.screen_size.y) {
      row_ptr = &m_vt.screen;
    }
    if (row_ptr) {
      for (int c = c_min; c <= c_max; c++) {
        VtWindow::Cell cell;
        if (r < 0) {
          if (c >= 0 && c < (int)row_ptr->size()) cell = (*row_ptr)[c];
        } else {
          int idx = c + r * m_vt.screen_size.x;
          if (idx >= 0 && idx < (int)row_ptr->size()) cell = (*row_ptr)[idx];
        }
        if (cell.rune) {
          char u[5] = {};
          _EncodeUtf8(cell.rune, u);
          text += u;
        } else {
          text += " ";
        }
      }
    }
    if (r < s_end.y) text += "\n";
  }
  return text;
}

auto TerminalUI::CopyToClipboard() -> void
{
  std::string text = GetSelectedText();
  if (!text.empty()) {
    SDL_SetClipboardText(text.c_str());
  }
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
  sel_start = sel_end = {0, 0};
  sel_rows_scrolled = 0;
  is_process_exited = false;
  exit_code = 0;
  scroll_offset = 0;
  search_open = false;
  search_matches.clear();
  search_selected_match = -1;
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
    {
      std::span<U8> bytes((U8*)event.text.text, strlen(event.text.text));
      Write(bytes);
    }
    return true;
  case SDL_EVENT_KEY_DOWN:
    {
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
      std::string seq = TranslateKey(event.key);
      if (!seq.empty()) {
        this->Write({(U8*)seq.data(), seq.size()});
        return true;
      }
    }
    break;
  case SDL_EVENT_MOUSE_WHEEL:
    if (m_vt.mouse_reporting) {
      float mx = event.wheel.mouse_x;
      float my = event.wheel.mouse_y;
      int col = (int)((mx - m_viewport.x) / m_chr_dims.x) + 1;
      int row = (int)((my - m_viewport.y) / m_chr_dims.y) + 1;
      col = col < 1 ? 1 : col;
      row = row < 1 ? 1 : row;
      // button 64 = scroll up, 65 = scroll down
      int steps = (int)(event.wheel.y < 0 ? -event.wheel.y : event.wheel.y);
      if (steps < 1) steps = 1;
      int button = event.wheel.y > 0 ? 64 : 65;
      for (int i = 0; i < steps; i++) {
        char buf[64];
        if (m_vt.mouse_sgr) {
          snprintf(buf, sizeof(buf), "\x1b[<%d;%d;%dM", button, col, row);
        } else {
          snprintf(buf, sizeof(buf), "\x1b[M%c%c%c",
            (char)(button + 32), (char)(col + 32), (char)(row + 32));
        }
        Write({(U8*)buf, strlen(buf)});
      }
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
    // The release went elsewhere (the window dragged by its title bar, a tab
    // switched, a program turned mouse reporting on): with the button up, the
    // pointer moving on doesn't extend the selection.
    if (selecting && !(event.motion.state & SDL_BUTTON_LMASK)) {
      selecting = false;
    }
    if (!m_vt.mouse_reporting && selecting) {
      float mx = event.motion.x;
      float my = event.motion.y;
      int col = (int)((mx - m_viewport.x) / m_chr_dims.x);
      int row = (int)((my - m_viewport.y) / m_chr_dims.y);
      row -= scroll_offset;
      sel_end = {col, row};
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
    if (m_vt.mouse_reporting) {
      float mx = event.button.x;
      float my = event.button.y;
      int col = (int)((mx - m_viewport.x) / m_chr_dims.x) + 1;
      int row = (int)((my - m_viewport.y) / m_chr_dims.y) + 1;
      col = col < 1 ? 1 : col;
      row = row < 1 ? 1 : row;
      int button = event.button.button - 1; // SDL 1-based → VT 0-based
      bool release = (event.type == SDL_EVENT_MOUSE_BUTTON_UP);
      char buf[64];
      if (m_vt.mouse_sgr) {
        snprintf(buf, sizeof(buf), "\x1b[<%d;%d;%d%c",
          button, col, row, release ? 'm' : 'M');
      } else {
        int b = release ? 3 : button;
        snprintf(buf, sizeof(buf), "\x1b[M%c%c%c",
          (char)(b + 32), (char)(col + 32), (char)(row + 32));
      }
      Write({(U8*)buf, strlen(buf)});
      return true;
    } else {
      if (event.button.button == SDL_BUTTON_MIDDLE) {
        if (event.type == SDL_EVENT_MOUSE_BUTTON_DOWN) {
          PasteFromClipboard();
        }
        return true;
      }
      if (event.button.button == SDL_BUTTON_LEFT) {
        float mx = event.button.x;
        float my = event.button.y;
        int col = (int)((mx - m_viewport.x) / m_chr_dims.x);
        int row = (int)((my - m_viewport.y) / m_chr_dims.y);
        row -= scroll_offset;
        
        if (event.type == SDL_EVENT_MOUSE_BUTTON_DOWN) {
          selecting = true;
          sel_start = {col, row};
          sel_end = {col, row};
        } else if (event.type == SDL_EVENT_MOUSE_BUTTON_UP) {
          if (!selecting) return true;
          selecting = false;
          sel_end = {col, row};
          if (sel_start == sel_end) {
             // single click - check for URLs
             I64 logical_y = row - 1 - scroll_offset; // Wait, row is 1-based, but we subtracted scroll_offset earlier: row -= scroll_offset.
             // Let's reconstruct logical_y
             int raw_row = (int)((my - m_viewport.y) / m_chr_dims.y);
             logical_y = raw_row - scroll_offset;
             int raw_col = (int)((mx - m_viewport.x) / m_chr_dims.x);
             
             std::string line_text;
             for (I64 lx=0; lx<m_tty.Size().x; lx++) {
                VtWindow::Cell cell = {};
                if (logical_y < 0) {
                  int sb_idx = m_vt.scrollback.size() + logical_y;
                  if (sb_idx >= 0 && sb_idx < (int)m_vt.scrollback.size()) {
                    if (lx < (I64)m_vt.scrollback[sb_idx].size()) cell = m_vt.scrollback[sb_idx][lx];
                  }
                } else {
                  I64 idx = lx + logical_y * m_tty.Size().x;
                  if (idx >= 0 && idx < (I64)m_vt.screen.size()) cell = m_vt.screen[idx];
                }
                line_text += cell.rune ? (char)cell.rune : ' ';
             }
             size_t pos = 0;
             while ((pos = line_text.find("http", pos)) != std::string::npos) {
               if (line_text.compare(pos, 7, "http://") == 0 || line_text.compare(pos, 8, "https://") == 0) {
                 size_t end = pos;
                 while (end < line_text.size() && line_text[end] != ' ' && line_text[end] != '\n' && line_text[end] != '\r' && line_text[end] != '"' && line_text[end] != '\'' && line_text[end] != '>' && line_text[end] != '<') {
                   end++;
                 }
                 if (raw_col >= (int)pos && raw_col < (int)end) {
                    SDL_OpenURL(line_text.substr(pos, end - pos).c_str());
                    break;
                 }
                 pos = end;
               } else {
                 pos++;
               }
             }
          } else {
             CopyToClipboard();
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

auto TerminalUI::Draw(ResourcePack &res, GfxBuilder &gfx) -> void
{
  const char *font_id = _TermFont(res);
  Vector2f chr_dims = GetTextSize(res, font_id, "m");
  Vector2i tty_size = remote_client ? m_vt.screen_size : m_tty.Size();

  gfx.AddRect(colorscheme.background, m_viewport);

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
        if (idx >= 0 && idx < (I64)m_vt.screen.size()) cell = m_vt.screen[idx];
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

    std::string run_text;
    I64 run_start_x = -1;
    I64 run_cols = 0;
    Rgba run_color = 0;

    auto FlushRun = [&]() {
      if (run_start_x >= 0 && !run_text.empty()) {
        Rect r_run = {run_start_x * chr_dims.x + m_viewport.x, y * chr_dims.y + m_viewport.y,
                      (F32)run_cols * chr_dims.x, chr_dims.y};
        gfx.AddText(font_id, run_text, run_color, r_run);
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
        if (idx >= 0 && idx < (I64)m_vt.screen.size()) {
          cell = m_vt.screen[idx];
        }
      }

      Rect r = {x*chr_dims.x+m_viewport.x, y*chr_dims.y+m_viewport.y, chr_dims.x, chr_dims.y};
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
          if (next_idx >= 0 && next_idx < (I64)m_vt.screen.size()) next_cell = m_vt.screen[next_idx];
        }
        if (next_cell.rune == 0 && cell.rune != 0 && cell.rune != ' ') {
          is_wide = true;
        }
      }

      bool selected = false;
      if (selecting || sel_start != sel_end) {
        Vector2i a = sel_start;
        Vector2i b = sel_end;
        if (a.y > b.y || (a.y == b.y && a.x > b.x)) {
          std::swap(a, b);
        }
        if (logical_y > a.y && logical_y < b.y) {
          selected = true;
        } else if (logical_y == a.y && logical_y == b.y) {
          if (x >= a.x && x <= b.x) selected = true;
        } else if (logical_y == a.y && x >= a.x) {
          selected = true;
        } else if (logical_y == b.y && x <= b.x) {
          selected = true;
        }
      }

      // The cell's colors; reverse video (SGR 7) swaps them, defaults included,
      // so a reversed cell always has a background.
      bool has_bg = cell.bg.kind != TermColor::Kind::TEXT;
      Rgba fg_color = colorscheme.Get(cell.fg);
      Rgba bg_color = has_bg ? colorscheme.Get(cell.bg) : colorscheme.background;
      if (cell.attrs & VtWindow::ATTR_REVERSE) {
        std::swap(fg_color, bg_color);
        has_bg = true;
      }
      Rgba text_color = fg_color;

      bool is_cursor_cell = (x == m_vt.cursor.x && logical_y == m_vt.cursor.y);
      if (is_cursor_cell && (m_vt.show_cursor || is_focused)) {
        if (m_vt.show_cursor) {
          switch (m_vt.cursor_style) {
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
        if (search_open && !search_matches.empty()) {
          for (size_t mi = 0; mi < search_matches.size(); mi++) {
            const auto &sm = search_matches[mi];
            if (sm.logical_y == logical_y && x >= sm.col_start && x < sm.col_end) {
              in_search_match = true;
              if ((int)mi == search_selected_match) {
                in_selected_search_match = true;
              }
              break;
            }
          }
        }

        bool is_url_hovered = false;
        for (const auto &u : urls) {
          if (x >= u.start && x < u.end) {
            if ((SDL_GetModState() & SDL_KMOD_CTRL) &&
                last_mouse_x >= m_viewport.x + u.start * chr_dims.x &&
                last_mouse_x < m_viewport.x + u.end * chr_dims.x &&
                last_mouse_y >= m_viewport.y + y * chr_dims.y &&
                last_mouse_y < m_viewport.y + (y + 1) * chr_dims.y) {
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
          gfx.AddRect(colorscheme.default_text, r);
          text_color = colorscheme.background;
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

      // Text rendering: batch non-wide, non-space glyphs into runs for HarfBuzz ligature shaping
      if (is_continuation || cell.rune == 0 || cell.rune == ' ') {
        FlushRun();
      } else if (is_wide) {
        FlushRun();
        char buf[5] = {};
        _EncodeUtf8(cell.rune, buf);
        Rect r_wide = {r.x, r.y, chr_dims.x * 2.0f, chr_dims.y};
        gfx.AddText(font_id, buf, text_color, r_wide);
      } else {
        if (run_start_x >= 0 && run_color == text_color && run_start_x + run_cols == x) {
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
    Rect banner_rect = {m_viewport.x + 8, m_viewport.y + m_viewport.h - chr_dims.y * 1.8f - 4, m_viewport.w - 16, chr_dims.y * 1.6f};
    gfx.AddRect(Th(0x331111EE), banner_rect);
    gfx.AddText(font_id, banner_buf, Th(0xFFAAAAFF), banner_rect);
  }

  // Search Bar Overlay
  if (search_open) {
    F32 bar_w = std::min(m_viewport.w - 20.0f, 320.0f);
    F32 bar_h = chr_dims.y + 10;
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
  if (remote_client && !remote_session_id.empty()) {
    std::string data((const char*)bytes.data(), bytes.size());
    remote_client->TermWrite(remote_session_id, data);
    return;
  }
  this->m_tty.Write(bytes.size(), bytes.data());
}
