#include "ContextMenu.hpp"

ContextMenu::ContextMenu(UiBuilder& builder) : ui(builder)
{
  ui.BeginColumn();
  ui.SetID("context_menu");
  hash = ui.current->hash;
  // A one-item menu is exactly as big as its item, and the hover tie could go
  // to the menu, so the item never got the click.
  ui.SetInteractive(false);
  ui.SetDims(ui.DimAuto(), ui.DimAuto());
  ui.SetColor(0x333333FF);
  ui.SetBorder(0, 0x444444FF, 0x444444FF, 0x444444FF);
}

ContextMenu::~ContextMenu()
{
  ui.End();
}

auto ContextMenu::AddButton(std::string_view label, bool enabled) -> bool
{
  bool result = false;

  ui.BeginRow();
    ui.SetID(label);
    ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
    ui.SetBorder(0x444444FF, 0, 0, 0);
    ui.SetPadding(10, 2);
    ui.SetAlign(0, 0.5);
    ui.MediaText("font.ui", label, enabled ? 0xCCCCCCFF : 0x777777FF);
    if (enabled) {
      ui.SetPointerCursor();
      if (ui.IsHovered())
        ui.SetColor(0x444444FF);
      result = ui.IsClicked();
    }
  ui.End();

  return result;
}