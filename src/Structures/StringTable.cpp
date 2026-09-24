#include "StringTable.hpp"
#include "Basics/Types.hpp"
#include "Basics/Math.hpp"

auto StringTable::Get(int col, int row) const -> std::string
{
  if (row < 0 || row >= (int)this->table.size()) {
    return "";
  }

  if (col < 0 || col >= (int)this->table[row].size()) {
    return "";
  }

  return this->table[row][col];
}

auto ParseCsv(const std::string &source) -> StringTable
{
  int rows = 1;
  int cols = 0;
  int last_i = 0;

  std::vector<std::vector<std::string>> table;
  table.push_back({});

  int col = 0;
  for (int i=0; i<(int)source.size(); i++) {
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

  return StringTable{rows, cols, table};
}