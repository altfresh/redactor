#include "StringTable.hpp"
#include "Basics/Types.hpp"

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
