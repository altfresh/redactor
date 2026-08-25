#include "TerminalUI.hpp"
#include "Basics/Types.hpp"
#include "Doctor/Doctor.hpp"
#include "Gfx/ResourcePack.hpp"
#include "SDL3/SDL_events.h"
#include "SDL3/SDL_keycode.h"
#include "SDL3/SDL_clipboard.h"
#include "Terminal/Teletype.hpp"
#include "Terminal/TermColor.hpp"
#include "Terminal/VtWindow.hpp"
#include "TextEngine/TextEngine.hpp"
#include <array>
#include <string_view>
#include <unordered_map>
#include <cmath>

#include "TerminalKey.hpp"

static int _EncodeUtf8(Rune r, char *buf);

auto TerminalUI::TranslateKey(const SDL_KeyboardEvent &key) -> std::string
{
  return TerminalKey::Translate(key);
}

TerminalUI::TerminalUI(const std::vector<std::string> &cmd, TermColorscheme c) : colorscheme(c), m_tty(cmd, 80, 25), m_vt(m_tty.Size().x, m_tty.Size().y)
{
}

template <UZ N>
auto _SendKeys(TerminalUI &tui, std::array<U8, N> data) -> void
{
  tui.Write(data);
}

auto TerminalUI::SetViewport(Rect rect, ResourcePack &res) -> void
{
  Vector2f chr_dims = this->m_chr_dims = GetTextSize(res, "font.code", "m");
  Vector2i prev_chars = {(I64)floor(m_viewport.w/chr_dims.x), (I64)floor(m_viewport.h/chr_dims.y)};
  Vector2i curr_chars = {(I64)floor(rect.w/chr_dims.x), (I64)floor(rect.h/chr_dims.y)};
  this->m_viewport = rect;
  if (prev_chars == curr_chars || curr_chars.x <= 0 || curr_chars.y <= 0) {
    return;
  }

  this->m_tty.Resize(curr_chars.x, curr_chars.y);
  this->m_vt.Resize(curr_chars.x, curr_chars.y);
}

auto TerminalUI::GetSelectedText() -> std::string
{
  if (sel_start == sel_end) return "";
  std::string text = "";
  int r_min = std::min(sel_start.y, sel_end.y);
  int r_max = std::max(sel_start.y, sel_end.y);
  for (int r = r_min; r <= r_max; r++) {
    int c_min = (r == sel_start.y) ? sel_start.x : 0;
    int c_max = (r == sel_end.y) ? sel_end.x : m_vt.screen_size.x - 1;
    if (sel_start.y > sel_end.y) { // Swap if backward
      c_min = (r == sel_end.y) ? sel_end.x : 0;
      c_max = (r == sel_start.y) ? sel_start.x : m_vt.screen_size.x - 1;
    } else if (sel_start.y == sel_end.y) {
      c_min = std::min(sel_start.x, sel_end.x);
      c_max = std::max(sel_start.x, sel_end.x);
    }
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
    if (r < r_max) text += "\n";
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
  if (SDL_HasClipboardText()) {
    char *text = SDL_GetClipboardText();
    if (text) {
      if (m_vt.bracketed_paste) {
        std::string wrapped = "\x1b[200~" + std::string(text) + "\x1b[201~";
        Write({(U8*)wrapped.data(), wrapped.size()});
      } else {
        Write({(U8*)text, strlen(text)});
      }
      SDL_free(text);
    }
  }
}

auto TerminalUI::Event(SDL_Event &event) -> bool
{
  if (!is_focused) {
    return false;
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
      scroll_offset -= event.wheel.y * 3;
      if (scroll_offset < 0) scroll_offset = 0;
      if (scroll_offset > (I64)m_vt.scrollback.size()) scroll_offset = m_vt.scrollback.size();
      return true;
    }
    break;
  case SDL_EVENT_MOUSE_MOTION:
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
  case SDL_EVENT_MOUSE_BUTTON_UP:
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
          if (!selecting) return true; // Ignore if we didn't start the selection
          selecting = false;
          sel_end = {col, row};
          CopyToClipboard();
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
  Vector2f chr_dims = GetTextSize(res, "font.code", "m");
  Vector2i tty_size = m_tty.Size();

  gfx.AddRect(colorscheme.background, m_viewport);

  for (;;) {
    auto buf = std::array<U8, 1024>();
    auto [ok, bytes_read] = m_tty.Read(buf.size(), buf.data());

    if (ok && bytes_read>0) {
      std::span span = buf;
      m_vt.Write(span.subspan(0, bytes_read));
      auto response = m_vt.Flush();
      m_tty.Write(response.size(), response.data());
    } else {
      break;
    }
  }

  for (I64 y=0; y<tty_size.y; y++) {
    for (I64 x=0; x<tty_size.x; x++) {
      I64 logical_y = y - scroll_offset;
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
      char buf[5] = {};
      _EncodeUtf8(cell.rune ? cell.rune : ' ', buf);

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

      if (m_vt.show_cursor && x==m_vt.cursor.x && logical_y==m_vt.cursor.y) {
        gfx.AddRect(colorscheme.default_text, r);
        gfx.AddText("font.code", buf, colorscheme.background, r);
      } else {
        if (selected) {
          gfx.AddRect(colorscheme.default_text, r);
          gfx.AddText("font.code", buf, colorscheme.background, r);
        } else {
          if (cell.bg.kind != TermColor::Kind::TEXT) {
            gfx.AddRect(colorscheme.Get(cell.bg), r);
          }
          gfx.AddText("font.code", buf, colorscheme.Get(cell.fg), r);
        }
      }
    }
  }

  // Draw scrollbar if there is scrollback
  I64 total_lines = m_vt.scrollback.size() + m_vt.screen_size.y;
  if (total_lines > m_vt.screen_size.y) {
    float scroll_ratio = (float)m_vt.screen_size.y / (float)total_lines;
    float handle_height = m_viewport.h * scroll_ratio;
    if (handle_height < 10.0f) handle_height = 10.0f;
    float max_scroll_offset = m_vt.scrollback.size();
    float scroll_y = 0.0f;
    if (max_scroll_offset > 0) {
      float p = (max_scroll_offset - scroll_offset) / max_scroll_offset;
      scroll_y = p * (m_viewport.h - handle_height);
    }
    Rect scroll_rect = {
      m_viewport.x + m_viewport.w - 6,
      m_viewport.y + scroll_y,
      6,
      handle_height
    };
    gfx.AddRect(0x888888AA, scroll_rect); // Semi-transparent scrollbar handle
  }
}

auto TerminalUI::Write(std::span<U8> bytes) -> void
{
  this->m_tty.Write(bytes.size(), bytes.data());
}
