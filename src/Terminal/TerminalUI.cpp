#include "TerminalUI.hpp"
#include "Basics/Defines.hpp"
#include "Doctor/Doctor.hpp"
#include "Terminal/Teletype.hpp"
#include "TextEngine/TextEngine.hpp"
#include <array>

TerminalUI::TerminalUI() : m_vt(m_tty.Size().x, m_tty.Size().y)
{
}

auto TerminalUI::Draw(ResourcePack &res, GfxBuilder &gfx) -> void
{
  Vector2d chr_dims = GetTextSize(res, "font.code"_s, "m"_s);
  Vector2i tty_size = m_tty.Size();
  
  gfx.AddRect(0x000000FF, {0, 0, chr_dims.x*tty_size.x, chr_dims.y*tty_size.y+30});

  for (;;) {
    auto buf = std::array<U8, 32>();
    auto [ok, bytes_read] = m_tty.Read(buf.size(), buf.data());

    if (ok && bytes_read>0) {
      std::span span = buf;
      m_vt.Write(span.subspan(0, bytes_read));
    } else {
      break;
    }
  }

  gfx.AddText("font.code"_s, Str::FromStdString(m_vt.title), 0xFFFFFFFF, {3, 3});

  for (I64 y=0; y<tty_size.y; y++) {
    for (I64 x=0; x<tty_size.x; x++) {
      Rect r = {x*chr_dims.x, y*chr_dims.y+30, chr_dims.x, chr_dims.y};

      char buf[2] = {(char)m_vt.screen[x+y*tty_size.x].rune, 0};
      gfx.AddText("font.code"_s, Str::FromCStr(buf), 0xFFFFFFFF, r);
      gfx.AddRectLine(0xFFFFFF11, r);

      if (m_vt.show_cursor) {
        if (x==m_vt.cursor.x && y==m_vt.cursor.y) {
          gfx.AddRect(0xAAAAFFFF, r);
        }
      }
    }
  }
}

auto TerminalUI::Write(std::span<U8> bytes) -> void
{
  this->m_tty.Write(bytes.size(), bytes.data());
}
