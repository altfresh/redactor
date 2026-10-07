#include "TabView.hpp"
#include <optional>

TabView::TabView(UiBuilder &builder, const HighlightScopes *highlights) : ui(builder), hl(highlights)
{
  ui.BeginRow();
  ui.SetID("tab_view");
  ui.SetInteractive(false);
  ui.SetOverflow(UiOverflow::SCROLL, UiOverflow::CLIP);
  ui.SetDims(ui.DimProp(1.0f), ui.DimProp(1.0f));

  Rgba bar_bg = hl ? hl->GetOr(hl->Map("ui.background"), {0x333333FF}).color : 0x333333FF;
  Rgba border_c = hl ? hl->GetOr(hl->Map("editor.gutter.border"), {0x444444FF}).color : 0x444444FF;

  ui.SetColor(bar_bg);
  ui.SetBorder(0, 0, border_c, border_c);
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

  Rgba text_c = hl ? hl->GetOr(hl->Map("ui.text"), {0xCCCCCCFF}).color : 0xCCCCCCFF;
  Rgba selected_bg = hl ? hl->GetOr(hl->Map("editor.background"), {0x222222FF}).color : 0x222222FF;
  Rgba hover_bg = hl ? hl->GetOr(hl->Map("editor.current_line"), {0x444444FF}).color : 0x444444FF;
  Rgba border_c = hl ? hl->GetOr(hl->Map("editor.gutter.border"), {0x444444FF}).color : 0x444444FF;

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
    ui.SetBorder(0, 0, border_c, 0);
  ui.End();

  return action;
}
