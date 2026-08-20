#include "TableView.hpp"
#include "Gfx/ResourcePack.hpp"
#include "TextEngine/TextEngine.hpp"
#include "UI/Layout.hpp"
#include <unordered_map>

auto TableView::Update(const StringTable &table, ResourcePack &res) -> void
{
  const F32 padding = 10;

  this->layout = {};

  LayoutTable table_layout(table.cols, table.rows);
  std::unordered_map<U64, std::string> values;

  for (I64 row=0; row<table.rows; row++) {
    for (I64 col=0; col<table.cols; col++) {
      U64 id = col+row*table.cols;
      std::string value = table.Get(col, row);
      values[id] = value;

      Vector2f size = GetTextSize(res, "font.ui", value);
      size.x += padding*2;
      size.y += padding*2;
      table_layout.Put(Tracked<Vector2f>(id, size));
    }
  }
  
  auto rects = table_layout.GetRects();

  for (const auto &rect : rects) {
    Cell cell;
    cell.value = values.at(rect.id);
    cell.padding = {padding, padding};
    cell.outer_rect = rect.value;

    this->layout.push_back(cell);
  }
}
  
auto TableView::Draw(Rect viewport, GfxBuilder &gfx, ResourcePack &res) -> void
{
  F32 padding = 10;

  gfx.BeginClip(viewport);
  for (const auto &cell : this->layout) {
    auto value = cell.value;
    Rect cell_rect = cell.outer_rect;
    cell_rect.x += viewport.x+this->panning.x;
    cell_rect.y += viewport.y+this->panning.y;

    if (cell_rect.x + cell_rect.w < viewport.x ||
        cell_rect.x > viewport.x + viewport.w ||
        cell_rect.y + cell_rect.h < viewport.y ||
        cell_rect.y > viewport.y + viewport.h) {
      continue;
    }

    Rect text_rect = {cell_rect.x+padding, cell_rect.y+padding};

    gfx.AddRectLine(0x888888FF, cell_rect);
    gfx.AddText("font.ui", value, 0xEEEEEEFF, text_rect);
  }
  gfx.EndClip();
}

auto TableView::Drag(Vector2f delta) -> void
{
  this->panning.x += delta.x;
  this->panning.y += delta.y;
}
