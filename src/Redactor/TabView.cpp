#include "TabView.hpp"
#include <optional>

TabView::TabView(UiBuilder &ui) : ui(ui)
{
  ui.BeginRow();
  ui.SetID("tab_view");
  ui.SetInteractive(false);
  ui.SetOverflow(UiOverflow::SCROLL, UiOverflow::CLIP);
  ui.SetDims(ui.DimProp(1.0f), ui.DimProp(1.0f));
  ui.SetColor(0x333333FF);
  ui.SetBorder(0, 0, 0x444444FF, 0x444444FF);
}

TabView::~TabView()
{
  ui.End();
}

auto TabView::Put(std::string_view title, bool selected) -> Action
{
  return Put(title, selected, "", 0);
}

auto TabView::Put(std::string_view title, bool selected, std::string_view icon_id, Rgba icon_color) -> Action
{
  Action action = Action::NONE;

  ui.BeginRow();
    ui.SetID(i++);
    bool is_hovered = ui.IsHovered();
    ui.SetDims(ui.DimAuto(), ui.DimProp(1.0f));
    ui.SetAlign(0, 0.5);
    ui.SetPadding(8, 5);

    if (!icon_id.empty()) {
      ui.MediaImage(icon_id, 14, icon_color);
      ui.BeginRow();
        ui.SetDims(ui.DimPx(6), ui.DimAuto());
      ui.End();
    }

    ui.MediaText("font.ui", title, 0xCCCCCCFF);
    ui.MediaText("font.ui", "   ", 0xCCCCCCFF);
    ui.BeginRow();
      ui.SetID("close");
      ui.SetPadding(2, 2);
      if (ui.IsHovered())
        ui.MediaImage("img.icons.close", 12, 0xFFFFFFFF);
      else if (is_hovered)
        ui.MediaImage("img.icons.close", 12, 0xCCCCCCFF);
      else
        ui.MediaImage("img.icons.close", 12, 0x888888FF);

      if (ui.IsClicked()) {
        action = Action::CLOSE;
      }
    ui.End();

    if (selected) {
      ui.SetColor(0x222222FF);
    } else if (is_hovered) {
      ui.SetColor(0x444444FF);
    }

    if (ui.IsClicked()) {
      action = Action::SELECT;
    }
    ui.SetBorder(0, 0, 0x444444FF, 0);
  ui.End();

  return action;
}
