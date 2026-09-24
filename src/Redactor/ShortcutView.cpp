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
    ui.SetID("shortcut_view");
    ui.SetOverflow(UiOverflow::CLIP, UiOverflow::SCROLL);
    for (auto &shortcut : shortcuts) {
      ui.BeginRow();
      ui.SetDims(ui.DimProp(1), ui.DimAuto());
      ui.SetAlign(0, 0.5);
      ui.SetPadding(0, 5);

      I64 i=0;
      for (auto &token : shortcut.ToTokens()) {
        ui.BeginRow();
        ui.SetColor(0x444444FF);
        ui.SetBorder(0x555555FF);
        ui.SetPadding(5, 2);
        ui.MediaText("font.ui", token, 0xFFFFFFFF);
        ui.End();
        if (i < (I64)shortcut.ToTokens().size() - 1) {
          ui.MediaImage("img.icons.expand", 20, 0x888888FF);
        }
        i++;
      }

      ui.Spring(1);
      ui.MediaText("font.ui", names[index], 0x888888FF);
      ui.End();
      index++;
    }
  ui.End();
}