#include "Button.hpp"

bool Button(UiBuilder &ui, std::string_view id, bool highlighted, std::string_view font)
{
  return Button(ui, id, id, highlighted, font);
}

bool Button(UiBuilder &ui, std::string_view id, std::string_view label, bool highlighted, std::string_view font)
{
  bool pressed = false;

  ui.BeginRow();
    ui.SetID(id);
    ui.SetColor(0x3A3A3AFF);
    ui.SetBorder(highlighted ? 0x6688CCFF : 0x444444FF);
    if (ui.IsHovered()) {
      ui.SetColor(0x444444FF);
    }
    ui.SetPointerCursor();
    pressed = ui.IsClicked();
    ui.SetPadding(10, 2);
    ui.MediaText(font, label, 0xCCCCCCFF);
  ui.End();

  return pressed;
}