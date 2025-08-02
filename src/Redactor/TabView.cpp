#include "TabView.hpp"
#include <cstdlib>
#include <optional>

void TabView::Open(std::string_view title, std::string_view resource)
{
  IZ i=0;
  for (auto &tab : tabs) {
    if (tab.resource == resource) {
      tab.title = title;
      selection = i;
      break;
    }
    i++;
  }

  this->tabs.push_back(Tab{std::string(title), std::string(resource)});
  selection = this->tabs.size()-1;
}

auto TabView::Display(UiBuilder &ui) -> std::optional<std::string>
{
  ui.BeginRow();
    ui.SetID("tab_view");
    ui.SetOverflow(UiOverflow::SCROLL, UiOverflow::CLIP);
    ui.SetDims(ui.DimProp(1.0f), ui.DimProp(1.0f));
    ui.SetColor(0x333333FF);
    ui.SetBorder(0, 0, 0x444444FF, 0x444444FF);
    IZ i = 0;
    IZ close_tab = -1;
    for (auto tab : tabs) {
      ui.BeginRow();
        ui.SetID("tab"+tab.resource);
        bool is_hovered = ui.IsHovered();
        ui.SetDims(ui.DimAuto(), ui.DimProp(1.0f));
        ui.SetAlign(0, 0.5);
        ui.SetPadding(10, 5);
        
        ui.MediaText("font.ui", tab.title, 0xCCCCCCFF);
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
            close_tab = i;
          }
        ui.End();
        
        if (i == selection) {
          ui.SetColor(0x222222FF);
        } else if (is_hovered) {
          ui.SetColor(0x444444FF);
        }

        if (ui.IsClicked()) {
          selection = i;
        }
        ui.SetBorder(0, 0, 0x444444FF, 0);
      ui.End();
      i++;
    }
  ui.End();

  if (close_tab >= 0) {
    if (selection == close_tab) {
      selection--;
      if (selection < 0) {
        selection = 0;
      }
    }
    
    std::string tab_resource = (this->tabs.begin()+close_tab)->resource;
    this->tabs.erase(this->tabs.begin()+close_tab);
    return tab_resource;
  }

  return std::nullopt;
}

auto TabView::GetSelection() -> std::optional<std::string>
{
  if (selection >= tabs.size() || selection < 0) {
    return std::nullopt;
  }

  return this->tabs[selection].resource;
}
