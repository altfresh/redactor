#pragma once

#include <vector>
#include <string>

struct StringTable {
  int rows=0;
  int cols=0;
  std::vector<std::vector<std::string>> table;

  auto Get(int col, int row) const -> std::string;
};

auto ParseCsv(const std::string &source) -> StringTable;
