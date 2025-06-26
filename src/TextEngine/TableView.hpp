#pragma once

#include "Basics/Defines.hpp"
#include "Gfx/Graphics.hpp"
#include <vector>
#include <string>

struct TableView 
{
  int rows;
  int cols;
  std::vector<std::vector<std::string>> table;

  TableView(const std::string &source);
  auto Draw(Rect viewport, GfxBuilder &gfx, ResourcePack &res) -> void;

  auto GetCellValue(int col, int row) -> std::string;
};