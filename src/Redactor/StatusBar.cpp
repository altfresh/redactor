#include "StatusBar.hpp"

StatusBar::StatusBar(UiBuilder &builder) : ui(builder)
{
  ui.BeginRow();
  ui.SetID("statusbar");
  ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
  ui.SetColor(0x333333FF);
  ui.SetBorder(0x444444FF, 0, 0, 0);
}

auto StatusBar::Add(std::string_view view) -> void
{
  ui.BeginRow();
    ui.SetPadding(20, 3);
    ui.SetBorder(0, 0, 0, 0x444444FF);
    ui.MediaText("font.ui", view, 0xCCCCCCFF);
  ui.End();
}

auto StatusBar::AddButton(std::string_view id, std::string_view view) -> bool
{
  ui.BeginRow();
    ui.SetID(id);
    ui.SetPointerCursor();
    ui.SetPadding(20, 3);
    ui.SetBorder(0, 0, 0, 0x444444FF);
    if (ui.IsHovered()) {
      ui.SetColor(0x444444FF);
    }
    bool clicked = ui.IsClicked();
    ui.MediaText("font.ui", view, ui.IsHovered() ? 0xFFFFFFFF : 0xCCCCCCFF);
  ui.End();
  return clicked;
}

StatusBar::~StatusBar()
{
  ui.End();
}
