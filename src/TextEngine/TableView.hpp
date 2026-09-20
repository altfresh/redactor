#pragma once

#include "Basics/Math.hpp"
#include "Gfx/Graphics.hpp"
#include <vector>
#include <string>
#include "Structures/StringTable.hpp"

struct TableView
{
  struct Cell 
  {
    std::string value;
    Rect outer_rect;
    Vector2f padding;
  };

  I64 rows=0;
  I64 cols=0;
  Vector2f panning;
  Vector2f content_size;   // extent of all cells, set by Update
  std::vector<Cell> layout;

  auto Draw(Rect viewport, GfxBuilder &gfx, ResourcePack &res) -> void;
  auto Update(const StringTable &table, ResourcePack &res) -> void;
  
  auto Drag(Vector2f delta) -> void;
};

auto ParseCsv(const std::string &source) -> StringTable;