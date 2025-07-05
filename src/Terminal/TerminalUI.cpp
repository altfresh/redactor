#include "TerminalUI.hpp"
#include "Basics/Defines.hpp"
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

static const Rgba COLORS_A[] = {
  0xFFFFFFFF,
  0x222222FF,
  0xFF0000FF,
  0x00FF00FF,
  0xFFFF00FF,
  0x0000FFFF,
  0xFF00FFFF,
  0x00FFFFFF,
  0xFFFFFFFF,
};

static const Rgba COLORS_B[] = {
  0xFFFFFFFF,
  0x777777FF,
  0xFF7777FF,
  0x77FF77FF,
  0xFFFF00FF,
  0x7777FFFF,
  0xFF77FFFF,
  0x77FFFFFF,
  0xFFFFFFFF,
};

auto _GetColor(TermColor tc) -> Rgba
{
  if (tc.is_bright) {
    return COLORS_B[int(tc.kind)];
  }
  return COLORS_A[int(tc.kind)];
}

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

TerminalUI::TerminalUI() : m_vt(m_tty.Size().x, m_tty.Size().y)
{
}

template <UZ N>
auto _SendKeys(TerminalUI &tui, std::array<U8, N> data) -> void
{
  tui.Write(data);
}

auto TerminalUI::SetViewport(Rect rect, ResourcePack &res) -> void
{
  Vector2d chr_dims = GetTextSize(res, "font.code"_s, "m"_s);
  Vector2i prev_chars = {(I64)floor(m_viewport.w/chr_dims.x), (I64)floor(m_viewport.h/chr_dims.y)};
  Vector2i curr_chars = {(I64)floor(rect.w/chr_dims.x), (I64)floor(rect.h/chr_dims.y)};
  this->m_viewport = rect;
  if (prev_chars == curr_chars) {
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
  Vector2d chr_dims = GetTextSize(res, "font.code"_s, "m"_s);
  Vector2i tty_size = m_tty.Size();

  gfx.AddRect(0x000000FF, m_viewport);

  for (;;) {
    auto buf = std::array<U8, 1024>();
    auto [ok, bytes_read] = m_tty.Read(buf.size(), buf.data());

    if (ok && bytes_read>0) {
      std::span span = buf;
      m_vt.Write(span.subspan(0, bytes_read));
    } else {
      break;
    }
  }

  // gfx.AddText("font.code"_s, Str::FromStdString(m_vt.title), 0xFFFFFFFF, {3, 3});

  for (I64 y=0; y<tty_size.y; y++) {
    for (I64 x=0; x<tty_size.x; x++) {
      VtWindow::Cell cell = m_vt.screen[x+y*tty_size.x];
      Rect r = {x*chr_dims.x+m_viewport.x, y*chr_dims.y+m_viewport.y, chr_dims.x, chr_dims.y};
      char buf[2] = {(char)cell.rune, 0};

      if (cell.bg.kind != TermColor::Kind::TEXT) {
        gfx.AddRect(_GetColor(cell.bg), r);
      }
      if (m_vt.show_cursor && x==m_vt.cursor.x && y==m_vt.cursor.y) {
        gfx.AddRect(0xAAAAFFFF, r);
        gfx.AddText("font.code"_s, Str::FromCStr(buf), 0x000000FF, r);
      } else {
        gfx.AddText("font.code"_s, Str::FromCStr(buf), _GetColor(cell.fg), r);
      }
    }
  }
}

auto TerminalUI::Write(std::span<U8> bytes) -> void
{
  this->m_tty.Write(bytes.size(), bytes.data());
}
