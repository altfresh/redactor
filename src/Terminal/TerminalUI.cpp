#include "TerminalUI.hpp"
#include "Basics/Types.hpp"
#include "Doctor/Doctor.hpp"
#include "Gfx/ResourcePack.hpp"
#include "SDL3/SDL_events.h"
#include "SDL3/SDL_keycode.h"
#include "Terminal/Teletype.hpp"
#include "Terminal/TermColor.hpp"
#include "Terminal/VtWindow.hpp"
#include "TextEngine/TextEngine.hpp"
#include <array>
#include <string_view>
#include <unordered_map>
#include <cmath>

#include "TerminalKey.hpp"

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
      I64 idx = x+y*tty_size.x;
      if (idx < 0 || idx >= (I64)m_vt.screen.size()) continue;
      VtWindow::Cell cell = m_vt.screen[idx];
      Rect r = {x*chr_dims.x+m_viewport.x, y*chr_dims.y+m_viewport.y, chr_dims.x, chr_dims.y};
      char buf[5] = {};
      _EncodeUtf8(cell.rune, buf);

      if (m_vt.show_cursor && x==m_vt.cursor.x && y==m_vt.cursor.y) {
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

auto TerminalUI::Write(std::span<U8> bytes) -> void
{
  this->m_tty.Write(bytes.size(), bytes.data());
}
