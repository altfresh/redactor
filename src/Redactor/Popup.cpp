#include "Popup.hpp"
#include "Button.hpp"

auto Popup::Display(UiBuilder &ui, ResourcePack &/*res*/, IZ &focused, bool confirm, bool cancel) -> I64
{
  I64 index = -1;
  IZ count = (IZ)options.size();
  if (count > 0) {
    focused = ((focused % count) + count) % count;
  }

  if (confirm) {
    index = focused;
  } else if (cancel) {
    index = count - 1;
  }

  ui.BeginScreen();
    ui.SetID("popup");
    ui.SetDims(ui.DimProp(1), ui.DimProp(1));
    ui.SetColor(0x00000055);
    ui.SetAlign(0.5, 0.5);

    ui.BeginColumn();
      ui.SetBorder(0x555555FF);
      ui.SetColor(0x333333FF);

      ui.SetPadding(1, 1);
      ui.BeginRow();

        ui.BeginRow();
          if (icon != PopupIcon::NONE) {
            switch (icon) { 
            case PopupIcon::NONE:
              break;
            case PopupIcon::ERROR:
              ui.MediaImage("img.icons.error", 25);
              break;
            case PopupIcon::INFO:
              ui.MediaImage("img.icons.info", 25);
              break;
            case PopupIcon::WARNING:
              ui.MediaImage("img.icons.warning", 25);
              break;
            }
          }
          ui.InsertGap(10, 10);
        ui.End();

        ui.SetDims(ui.DimProp(1), ui.DimAuto());
        ui.SetBorder(0, 0x444444FF, 0, 0);
        ui.SetPadding(10, 5);
        ui.MediaText("font.ui", title, 0xFFFFFFFF);
      ui.End();
      ui.BeginRow();
        ui.SetDims(ui.DimProp(1), ui.DimAuto());
        ui.SetPadding(10, 5);
        ui.SetColor(0x222222FF);
        ui.MediaText("font.ui", msg, 0xFFFFFFFF);
      ui.End();
      ui.BeginRow();
        ui.SetColor(0x222222FF);
        ui.SetDims(ui.DimProp(1), ui.DimAuto());
        I64 i=0;
        for (auto &opt : options) {
          ui.BeginRow();
          ui.SetPadding(5, 5);
            if (Button(ui, opt, i == focused)) {
              index = i;
              focused = i;
            }
            i++;
          ui.End();
        }
      ui.End();
    ui.End();
  ui.End();

  return index;
}