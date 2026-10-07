#include "TableView.hpp"
#include "UI/Theme.hpp"
#include <algorithm>
#include "Gfx/ResourcePack.hpp"
#include "TextEngine/TextEngine.hpp"
#include "UI/Layout.hpp"
#include <unordered_map>

auto TableView::Update(const StringTable &table, ResourcePack &res) -> void
{
  const F32 padding = 10;

  // Cells are drawn with the render font, so they have to be measured with it. Update
  // is often called while the UI is being built (font phase LAYOUT, base size 20), and
  // measuring there made every column narrower than its text: by the UI scale, so 2.5x
  // too narrow on a 2x display, with neighbouring columns printing over each other.
  ScopedFontPhase render_phase(res, FontPhase::RENDER);

  this->layout = {};
  this->content_size = {};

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

    this->content_size.x = std::max(this->content_size.x, rect.value.x + rect.value.w);
    this->content_size.y = std::max(this->content_size.y, rect.value.y + rect.value.h);
    this->layout.push_back(cell);
  }
}
  
auto TableView::Draw(Rect viewport, GfxBuilder &gfx, ResourcePack &/*res*/) -> void
{
  F32 padding = 10;

  // Keep the table on screen: no panning past its edges, however it was moved.
  this->panning.x = std::clamp(this->panning.x, std::min(0.0f, viewport.w - this->content_size.x), 0.0f);
  this->panning.y = std::clamp(this->panning.y, std::min(0.0f, viewport.h - this->content_size.y), 0.0f);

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

    Rect text_rect = {cell_rect.x+padding, cell_rect.y+padding, 0, 0};

    gfx.AddRectLine(Th(0x888888FF), cell_rect);
    gfx.AddText("font.ui", value, Th(0xEEEEEEFF), text_rect);
  }
  gfx.EndClip();
}

auto TableView::Drag(Vector2f delta) -> void
{
  this->panning.x += delta.x;
  this->panning.y += delta.y;
}
