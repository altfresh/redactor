#include "ActionMenu.hpp"

ActionMenu::ActionMenu(UiBuilder &ui) : ui(ui)
{
  ui.BeginScreen();
  ui.SetID("action_menu");
  ui.SetAlign(0.5, 0.5);
  ui.SetDims(ui.DimProp(1), ui.DimProp(1));
  ui.SetColor(0x00000022);

  if (ui.IsClicked()) {
    open = false;
  }

  ui.BeginColumn();
  ui.SetID("action_menu_container");
  ui.SetDims(ui.DimPx(400), ui.DimPx(300));
  ui.SetBorder(0x444444FF);
  ui.SetColor(0x333333FF);

}

auto ActionMenu::PutAction(std::string_view label, std::function<void()> callback) -> void
{
  ui.BeginRow();
  ui.SetID(label);
  ui.SetPadding(10, 10);
  ui.SetBorder(0, 0x444444FF, 0, 0);
  ui.SetAlign(0.5, 0.5);
  ui.SetDims(ui.DimProp(1), ui.DimAuto());
  ui.MediaText("font.ui", label, 0xFFFFFFFF);
  if (ui.IsHovered()) {
    ui.SetColor(0x444444FF);
  }
  if (ui.IsClicked()) {
    callback();
    open = false;
  }
  ui.End();
}

ActionMenu::~ActionMenu()
{
  ui.End();
  ui.End();
}
