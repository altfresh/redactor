#include "Shortcut.hpp"
#include "ShortcutView.hpp"
#include "UI/Builder.hpp"

void ShortcutView::Register(Shortcut shortcut, std::string_view name)
{
  shortcuts.push_back(shortcut);
  names.push_back(std::string(name));
}

void ShortcutView::Display(UiBuilder &ui)
{
  IZ index = 0;
  ui.BeginColumn();
    ui.SetPadding(10, 10);
    ui.SetDims(ui.DimProp(1), ui.DimProp(1));
    for (auto &shortcut : shortcuts) {
      ui.BeginRow();
      ui.SetDims(ui.DimProp(1), ui.DimAuto());
      ui.MediaText("font.ui", shortcut.ToString(), 0xFFFFFFFF);
      ui.Spring(1);
      ui.MediaText("font.ui", names[index], 0x888888FF);
      ui.End();
      index++;
    }
  ui.End();
}