#include "CsvIndex.hpp"
#include <algorithm>
#include "Basics/Utf8.hpp"

void CsvIndex::Sync(Buffer &buffer)
{
  if (this->synced && buffer.revision == this->revision) return;
  I32 n = (I32)buffer.lines.size();
  if (!this->synced) {
    this->row_lines.clear();
    this->row_cells.clear();
    this->rows_end = 0;
    this->line_count = n;
    buffer.unchanged_prefix = 0;
    buffer.unchanged_suffix = 0;
  }
  I32 prefix = std::min(buffer.unchanged_prefix, std::min(n, this->line_count));
  I32 suffix = std::min(buffer.unchanged_suffix, std::min(n, this->line_count) - prefix);
  I32 delta = n - this->line_count;
  I32 changed_end = n - suffix;  // new lines [prefix, changed_end) may differ

  // Start at the row holding the first changed line.
  I32 r0 = (I32)(std::upper_bound(this->row_lines.begin(), this->row_lines.end(), prefix) - this->row_lines.begin()) - 1;
  if (r0 < 0) r0 = 0;
  I32 line = r0 < this->RowCount() ? this->row_lines[r0] : (this->RowCount() > 0 ? this->rows_end : 0);
  if (r0 >= this->RowCount()) r0 = this->RowCount();

  std::vector<I32> new_lines, new_cells;
  I32 keep_from = -1;  // old row where the old index is right again
  // Scanning no rows leaves row r0-1 last, and a row with one after it is closed.
  bool open = false;
  for (;;) {
    // Past the edit at a row start the old index has too: the rest is unchanged.
    if (line >= changed_end && !new_lines.empty()) {
      I32 old_line = line - delta;
      auto it = std::lower_bound(this->row_lines.begin() + r0, this->row_lines.end(), old_line);
      if (it != this->row_lines.end() && *it == old_line) {
        keep_from = (I32)(it - this->row_lines.begin());
        break;
      }
    }
    if (line >= n) break;
    if (line == n - 1 && buffer.lines[line].data.empty()) break;  // after a final line break
    I32 first = line;
    bool in_quote = false;
    I32 delimiters = 0;
    do {
      CsvLineScan scan = CsvScanLine(buffer.lines[line].data, this->delimiter, in_quote);
      in_quote = scan.in_quote;
      delimiters += scan.delimiters;
      line++;
    } while (in_quote && line < n);
    new_lines.push_back(first);
    new_cells.push_back(delimiters + 1);
    open = in_quote;
  }

  I32 old_end_row = keep_from >= 0 ? keep_from : this->RowCount();
  for (I32 i = old_end_row; i < this->RowCount(); i++) this->row_lines[i] += delta;
  this->row_lines.erase(this->row_lines.begin() + r0, this->row_lines.begin() + old_end_row);
  this->row_lines.insert(this->row_lines.begin() + r0, new_lines.begin(), new_lines.end());
  this->row_cells.erase(this->row_cells.begin() + r0, this->row_cells.begin() + old_end_row);
  this->row_cells.insert(this->row_cells.begin() + r0, new_cells.begin(), new_cells.end());
  if (keep_from >= 0) {
    this->rows_end += delta;  // the last row is unchanged, open or not
  } else {
    this->rows_end = line;
    this->last_open = open && !this->row_lines.empty();
  }

  this->col_count = 0;
  for (I32 c : this->row_cells) this->col_count = std::max(this->col_count, c);
  this->malformed_from_line = this->last_open ? this->row_lines.back() : -1;
  this->cache.clear();
  this->line_count = n;
  this->revision = buffer.revision;
  this->synced = true;
  buffer.MarkUnchanged();
}

auto CsvIndex::RowLastLine(I32 row) const -> I32
{
  return (row + 1 < this->RowCount() ? this->row_lines[row + 1] : this->rows_end) - 1;
}

auto CsvIndex::Row(const Buffer &buffer, I32 row) -> const CsvIndexRow &
{
  auto it = this->cache.find(row);
  if (it != this->cache.end()) return it->second;
  if (this->cache.size() > 1024) this->cache.clear();  // only the rows on screen matter
  CsvIndexRow entry;
  I32 last = this->RowLastLine(row);
  for (I32 l = this->row_lines[row]; l <= last; l++) {
    if (l > this->row_lines[row]) entry.text += '\n';
    entry.text += buffer.lines[l].data;
  }
  entry.parsed = CsvParseRow(entry.text, this->delimiter);
  return this->cache.emplace(row, std::move(entry)).first->second;
}

auto CsvIndex::Cell(const Buffer &buffer, I32 row, I32 col) -> std::string
{
  if (row < 0 || row >= this->RowCount()) return "";
  const CsvIndexRow &r = this->Row(buffer, row);
  return col >= 0 && col < (I32)r.parsed.cells.size() ? r.parsed.cells[col].value : "";
}

// A byte offset in a row's text, as a buffer position: lines from \n,
// columns in glyphs as the buffer counts them (Utf8::GlyphLengthIn).
static auto _OffsetToCurs(std::string_view text, I32 first_line, U32 offset) -> BufferCurs
{
  BufferCurs at = {first_line, 0};
  U32 i = 0;
  while (i < offset) {
    if (text[i] == '\n') {
      at.line++;
      at.column = 0;
      i++;
    } else {
      at.column++;
      i += (U32)Utf8::GlyphLengthIn(text.data() + i, text.size() - i);
    }
  }
  return at;
}

auto CsvIndex::CellRange(const Buffer &buffer, I32 row, I32 col) -> std::optional<BufferRange>
{
  if (row < 0 || row >= this->RowCount()) return std::nullopt;
  const CsvIndexRow &r = this->Row(buffer, row);
  if (col < 0 || col >= (I32)r.parsed.cells.size()) return std::nullopt;
  const CsvCell &cell = r.parsed.cells[col];
  I32 first = this->row_lines[row];
  return BufferRange{_OffsetToCurs(r.text, first, cell.begin), _OffsetToCurs(r.text, first, cell.end)};
}

auto CsvIndex::RowRange(const Buffer &buffer, I32 row) const -> BufferRange
{
  I32 last = this->RowLastLine(row);
  return {{this->row_lines[row], 0}, {last, buffer.LineLength(last)}};
}
