/* the rows of a CSV buffer, kept in step with its edits */
#pragma once

#include "TextEngine/Buffer.hpp"
#include "TextEngine/Csv.hpp"
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

struct CsvIndexRow
{
  std::string text;  // the row's lines joined with \n
  CsvRow parsed;
};

// A row always starts at the beginning of a buffer line, so the index is the
// first line and the cell count of each row. Cells are parsed only for rows
// asked for.
struct CsvIndex
{
  char delimiter = ',';
  I32 malformed_from_line = -1;  // first line of a last row whose quote never closes

  // Re-scans what changed since the last Sync (all of it the first time).
  auto Sync(Buffer &buffer) -> void;

  auto RowCount() const -> I32 { return (I32)this->row_lines.size(); }
  auto ColCount() const -> I32 { return this->col_count; }
  auto RowFirstLine(I32 row) const -> I32 { return this->row_lines[row]; }
  auto RowLastLine(I32 row) const -> I32;
  auto CellCount(I32 row) const -> I32 { return this->row_cells[row]; }
  // The line after the last row; a final empty line (after a final line
  // break) isn't a row.
  auto RowsEndLine() const -> I32 { return this->rows_end; }

  auto Row(const Buffer &buffer, I32 row) -> const CsvIndexRow &;
  auto Cell(const Buffer &buffer, I32 row, I32 col) -> std::string;
  auto CellRange(const Buffer &buffer, I32 row, I32 col) -> std::optional<BufferRange>;
  auto RowRange(const Buffer &buffer, I32 row) const -> BufferRange;

private:
  bool synced = false;
  U64 revision = 0;
  I32 line_count = 0;  // the buffer's lines at the last Sync
  I32 rows_end = 0;
  I32 col_count = 0;
  bool last_open = false;  // the last row's quote never closes
  std::vector<I32> row_lines;
  std::vector<I32> row_cells;
  std::unordered_map<I32, CsvIndexRow> cache;
};
