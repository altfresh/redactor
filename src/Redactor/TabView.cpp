#include "TabView.hpp"
#include <optional>

TabView::TabView(UiBuilder &builder, const HighlightScopes *highlights) : ui(builder), hl(highlights)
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

  Rgba text_c = 0xCCCCCCFF;
  // The selected tab is the color of the editor below it.
  ExactColor selected_bg{hl ? hl->GetOr(hl->Map("editor.background"), {0x222222FF}).color : Th(0x222222FF)};
  Rgba hover_bg = 0x333333FF;

  ui.BeginRow();
    ui.SetID(i++);
    last_hash = ui.current->hash;
    ui.SetPointerCursor();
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

    ui.MediaText("font.ui", title, text_c);
    ui.MediaText("font.ui", "   ", text_c);
    ui.BeginRow();
      ui.SetID("close");
      ui.SetPointerCursor();
      ui.SetPadding(2, 2);
      if (ui.IsHovered())
        ui.MediaImage("img.icons.close", 12, text_c);
      else if (is_hovered)
        ui.MediaImage("img.icons.close", 12, text_c);
      else
        ui.MediaImage("img.icons.close", 12, (text_c & 0xFFFFFF00) | 0x88);

      if (ui.IsClicked()) {
        action = Action::CLOSE;
      }
    ui.End();

    if (selected) {
      ui.SetColor(selected_bg);
    } else if (is_hovered) {
      ui.SetColor(hover_bg);
    }

    if (ui.IsClicked() && action == Action::NONE) {
      action = Action::SELECT;
    }
    if (ui.IsPressed() && action == Action::NONE) {
      action = Action::DRAG_BEGIN;
    }
    ui.SetBorder(0, 0, 0x444444FF, 0);
  ui.End();

  return action;
}
