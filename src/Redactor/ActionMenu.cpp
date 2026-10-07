#include "ActionMenu.hpp"

ActionMenu::ActionMenu(UiBuilder &builder, F32 width, F32 height) : ui(builder)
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
  ui.SetDims(ui.DimPx(width), ui.DimPx(height));
  ui.SetOverflow(UiOverflow::CLIP, UiOverflow::SCROLL);
  ui.SetInteractive(false); // scroll container must not steal hover from child rows
  ui.SetBorder(0x444444FF);
  ui.SetColor(0x333333FF);
}

auto ActionMenu::PutAction(std::string_view label, std::function<void()> callback, bool is_selected, bool execute) -> bool
{
  ui.BeginRow();
  ui.SetID(label);
  ui.SetPadding(10, 10);
  ui.SetBorder(0, 0x444444FF, 0, 0);
  ui.SetAlign(0.5, 0.5);
  ui.SetDims(ui.DimProp(1), ui.DimAuto());
  bool hovered = ui.IsHovered();
  ui.SetPointerCursor();
  if (is_selected || hovered) {
    ui.SetColor(0x555555FF);
  } else {
    ui.SetColor(0x333333FF);
  }
  ui.MediaText("font.ui", label, 0xFFFFFFFF);
  if (ui.IsClicked() || (is_selected && execute)) {
    callback();
    open = false;
  }
  ui.End();
  return hovered;
}

ActionMenu::~ActionMenu()
{
  ui.End();
  ui.End();
}
