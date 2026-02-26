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

static const std::unordered_map<SDL_Keycode, std::string_view> KEY_MAP {
  {SDLK_RETURN,       "\r"},
  {SDLK_TAB,          "\t"},
  {SDLK_BACKSPACE,    "\b"},
  {SDLK_ESCAPE,       "\x1b"},
  {SDLK_UP,           "\x1b[A"},
  {SDLK_DOWN,         "\x1b[B"},
  {SDLK_RIGHT,        "\x1b[C"},
  {SDLK_LEFT,         "\x1b[D"},
};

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
  Vector2f chr_dims = GetTextSize(res, "font.code", "m");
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
    if (KEY_MAP.contains(event.key.key)) {
      auto val = KEY_MAP.at(event.key.key);
      this->Write({(U8*)val.data(), val.size()});
      return true;
    }
  }

  return false;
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
      char buf[2] = {(char)cell.rune, 0};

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
