#pragma once

#include "Basics/Defines.hpp"
#include "Gfx/Graphics.hpp"
#include "UI/Layout.hpp"
#include <vector>
#include <string>
#include "Structures/StringTable.hpp"

struct TableView 
{
  struct Cell 
  {
    std::string value;
    Rect outer_rect;
    Vector2d padding;
  };

  I64 rows=0;
  I64 cols=0;
  Vector2d panning;
  std::vector<Cell> layout;

  auto Draw(Rect viewport, GfxBuilder &gfx, ResourcePack &res) -> void;
  auto Update(const StringTable &table, ResourcePack &res) -> void;
  
  auto Drag(Vector2d delta) -> void;
};

auto ParseCsv(const std::string &source) -> StringTable;