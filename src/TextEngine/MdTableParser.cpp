#include "MdTableParser.hpp"
#include <sstream>
#include <algorithm>

// Trim leading/trailing whitespace from a string
static auto TrimStr(const std::string &s) -> std::string
{
  size_t start = s.find_first_not_of(" \t\r\n");
  if (start == std::string::npos) return "";
  size_t end = s.find_last_not_of(" \t\r\n");
  return s.substr(start, end - start + 1);
}

// Split a pipe-table row string into cell values.
// "| foo | bar |" -> ["foo", "bar"]
// "foo | bar"     -> ["foo", "bar"]
static auto SplitPipeRow(const std::string &line) -> std::vector<std::string>
{
  std::vector<std::string> cells;
  std::string trimmed = TrimStr(line);

  // Strip leading/trailing pipe
  if (!trimmed.empty() && trimmed.front() == '|')
    trimmed = trimmed.substr(1);
  if (!trimmed.empty() && trimmed.back() == '|')
    trimmed = trimmed.substr(0, trimmed.size() - 1);

  std::stringstream ss(trimmed);
  std::string cell;
  while (std::getline(ss, cell, '|')) {
    cells.push_back(TrimStr(cell));
  }

  return cells;
}

// Check whether a row is a GFM separator row (every cell is only dashes/colons/spaces)
static auto IsSeparatorRow(const std::vector<std::string> &cells) -> bool
{
  if (cells.empty()) return false;
  for (const auto &cell : cells) {
    if (cell.empty()) return false;
    for (char c : cell) {
      if (c != '-' && c != ':' && c != ' ') return false;
    }
    // Must have at least one dash
    if (cell.find('-') == std::string::npos) return false;
  }
  return true;
}

// Check whether a buffer line looks like a pipe-table row (contains '|')
static auto IsPipeLine(const Buffer &buf, int line) -> bool
{
  int len = buf.LineLength(line);
  for (int col = 0; col < len; col++) {
    if (buf.GetChar({line, col}) == '|') return true;
  }
  return false;
}

// Get the raw content of a buffer line as a std::string
static auto GetLine(const Buffer &buf, int line) -> std::string
{
  int len = buf.LineLength(line);
  if (len == 0) return "";
  return buf.GetRange({BufferCurs{line, 0}, BufferCurs{line, len}});
}

auto ParseMdTables(const Buffer &buf) -> std::vector<MdTableBlock>
{
  std::vector<MdTableBlock> result;
  int num_lines = (int)buf.lines.size();

  int l = 0;
  while (l < num_lines) {
    // Look for a header row: a pipe line followed by a separator row
    if (!IsPipeLine(buf, l)) {
      l++;
      continue;
    }

    // Potential header row
    if (l + 1 >= num_lines || !IsPipeLine(buf, l + 1)) {
      l++;
      continue;
    }

    auto header_cells = SplitPipeRow(GetLine(buf, l));
    auto sep_cells    = SplitPipeRow(GetLine(buf, l + 1));

    if (header_cells.empty() || !IsSeparatorRow(sep_cells)) {
      l++;
      continue;
    }

    // Valid table start — collect data rows
    int start_line = l;
    int sep_line   = l + 1;
    int data_start = l + 2;
    int data_end   = data_start;

    while (data_end < num_lines && IsPipeLine(buf, data_end)) {
      data_end++;
    }
    // data_end is exclusive; last data row is data_end-1
    int end_line = data_end - 1;

    // Build StringTable (header + data rows; skip separator)
    int cols = (int)header_cells.size();
    // Pad / truncate to same column count
    std::vector<std::vector<std::string>> rows;
    auto pad_row = [&](std::vector<std::string> r) {
      r.resize(cols);
      return r;
    };
    rows.push_back(pad_row(header_cells));
    for (int dl = data_start; dl < data_end; dl++) {
      rows.push_back(pad_row(SplitPipeRow(GetLine(buf, dl))));
    }

    int num_rows = (int)rows.size();

    MdTableBlock block;
    block.start_line = start_line;
    block.end_line   = end_line;
    block.table.rows = num_rows;
    block.table.cols = cols;
    block.table.table = rows;

    result.push_back(std::move(block));

    // Skip past the whole table
    l = data_end;
  }

  return result;
}
