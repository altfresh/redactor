#include "TableView.hpp"
#include "TextEngine/TextEngine.hpp"
#include "UI/Layout.hpp"
#include "Doctor/Doctor.hpp"
#include <unordered_map>

auto TableView::GetCellValue(int col, int row) -> std::string
{
  if (row < 0 || row >= table.size()) {
    return "";
  }

  if (col < 0 || col >= table.at(row).size()) {
    return "";
  }

  return table.at(row).at(col);
}

TableView::TableView(const std::string &source)
{
  int rows = 1;
  int cols = 0;
  int last_i = 0;

  std::vector<std::vector<std::string>> table;
  table.push_back({});

  int col = 0;
  for (int i=0; i<source.size(); i++) {
    if (source[i] == ',') {
      table.back().push_back(source.substr(last_i, i-last_i));
      last_i = i+1;
      col++;
    } else if (source[i] == '\n') {
      col++;
      table.back().push_back(source.substr(last_i, i-last_i));
      table.push_back({});
      last_i = i+1;
      cols = Math::Max(col, cols);
      col = 0;
      rows++;
    }
  }
  table.back().push_back(source.substr(last_i, source.size()-last_i));

  this->rows = rows;
  this->cols = cols;
  this->table = table;
}
  
auto TableView::Draw(Rect viewport, GfxBuilder &gfx, ResourcePack &res) -> void
{
  F32 padding = 10;

  TTF_Font *font = res.GetFont("font.ui"_s);
  Doctor::LogInfo("Drawing a table of %d:%d", this->rows, this->cols);
  LayoutTable table_layout(this->cols, this->rows);
  std::unordered_map<U64, std::string> values;

  for (int row = 0; row < this->rows; row++) {
    for (int col = 0; col < this->cols; col++) {
      U64 id = row*this->cols+col;
      std::string value = this->GetCellValue(col, row);
      if (value.size() > 30) {
        value = value.substr(0, 30);
      }
      values[id] = value;
      Vector2d size = GetTextSize(res, "font.ui"_s, Str::FromStdString(value));
      size.x += padding*2;
      size.y += padding*2;

      table_layout.Put({id, size});
    }
  }

  auto rects = table_layout.GetRects();

  gfx.BeginClip(viewport);
  for (const auto &rect : rects) {
    int row = rect.id/cols;
    int col = rect.id%cols;
    auto value = values[rect.id];

    Rect cell_rect = rect.value;
    cell_rect.x += viewport.x;
    cell_rect.y += viewport.y;
    Rect text_rect = {viewport.x+rect.value.x+padding, viewport.y+rect.value.y+padding};

    gfx.AddRectLine(0x888888FF, cell_rect);
    gfx.AddText("font.ui"_s, Str::FromStdString(value), 0xEEEEEEFF, text_rect);
  }
  gfx.EndClip();
}
