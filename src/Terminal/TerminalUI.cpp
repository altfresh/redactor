#include "TerminalUI.hpp"
#include "Basics/Defines.hpp"
#include "TextEngine/TextEngine.hpp"

TerminalUI::TerminalUI()
{

}

auto TerminalUI::Draw(ResourcePack &res, GfxBuilder &gfx) -> void
{
  Vector2d chr_dims = GetTextSize(res, "font.code"_s, "m"_s);
  Vector2i tty_size = tty.Size();
  
  gfx.AddRect(0x000000FF, {0, 0, chr_dims.x*tty_size.x, chr_dims.y*tty_size.y});

  for (I64 y=0; y<tty_size.y; y++) {
    for (I64 x=0; x<tty_size.x; x++) {
      Rect r = {x*chr_dims.x, y*chr_dims.y, chr_dims.x, chr_dims.y};

      gfx.AddRectLine(0xFFFFFF33, r);
    }
  }
}