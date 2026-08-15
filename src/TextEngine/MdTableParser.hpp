#pragma once

#include "TextEngine/Buffer.hpp"
#include "Structures/StringTable.hpp"
#include <vector>
#include <string>

// Represents a GFM pipe-table block embedded in a Markdown buffer.
// Lines [start_line, end_line] inclusive are consumed by this table.
// The separator row (---) is excluded from the StringTable data.
struct MdTableBlock
{
  int start_line; // First line of the table (header row)
  int end_line;   // Last line of the table (last data row)
  StringTable table;
};

// Parse a Buffer for GFM pipe-table blocks.
// A pipe-table is:
//   | col1 | col2 |      <- header
//   |------|------|      <- separator (at least --- per cell)
//   | val1 | val2 |     <- zero or more data rows
// Returns all found table blocks in document order.
auto ParseMdTables(const Buffer &buf) -> std::vector<MdTableBlock>;
