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

StatusBar::~StatusBar()
{
  ui.End();
}
