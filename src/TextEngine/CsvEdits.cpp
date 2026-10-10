#include "CsvEdits.hpp"

static auto _Edit(BufferRange range, std::string text) -> LspTextEdit
{
  return {range.from.line, range.from.column, range.to.line, range.to.column, std::move(text)};
}

// Each cell's text exactly as written, quotes included.
static auto _Raw(CsvIndex &index, const Buffer &buffer, I32 row) -> std::vector<std::string>
{
  const CsvIndexRow &r = index.Row(buffer, row);
  std::vector<std::string> raw;
  for (const CsvCell &c : r.parsed.cells) raw.push_back(r.text.substr(c.begin, c.end - c.begin));
  return raw;
}

static auto _Join(const std::vector<std::string> &parts, std::string_view sep) -> std::string
{
  std::string out;
  for (size_t i = 0; i < parts.size(); i++) {
    if (i) out += sep;
    out += parts[i];
  }
  return out;
}

// Rows first.. replaced by `texts` (one per row): an edit per changed row, or
// one for all of them past CSV_BULK_ROWS.
static auto _ReplaceRows(CsvIndex &index, const Buffer &buffer, I32 first, const std::vector<std::string> &texts) -> std::vector<LspTextEdit>
{
  std::vector<LspTextEdit> edits;
  if (texts.empty()) return edits;
  I32 last = first + (I32)texts.size() - 1;
  if ((I32)texts.size() > CSV_BULK_ROWS) {
    BufferRange span = {index.RowRange(buffer, first).from, index.RowRange(buffer, last).to};
    edits.push_back(_Edit(span, _Join(texts, "\n")));
    return edits;
  }
  for (I32 r = first; r <= last; r++) {
    if (texts[r - first] != index.Row(buffer, r).text) edits.push_back(_Edit(index.RowRange(buffer, r), texts[r - first]));
  }
  return edits;
}

// New rows after the last one, keeping whether the file ends with a line break.
static auto _AppendRows(CsvIndex &index, const Buffer &buffer, const std::vector<std::string> &texts) -> std::vector<LspTextEdit>
{
  if (texts.empty()) return {};
  BufferCurs end = buffer.GetEndCursor();
  I32 n = (I32)buffer.lines.size();
  if (index.RowCount() == 0) return {_Edit({end, end}, _Join(texts, "\n"))};
  if (index.RowsEndLine() == n - 1 && buffer.lines[n - 1].data.empty()) {
    BufferCurs at = {n - 1, 0};
    return {_Edit({at, at}, _Join(texts, "\n") + "\n")};
  }
  return {_Edit({end, end}, "\n" + _Join(texts, "\n"))};
}

auto CsvSetCell(CsvIndex &index, const Buffer &buffer, I32 row, I32 col, std::string_view value) -> std::vector<LspTextEdit>
{
  if (row >= index.RowCount()) return CsvPasteBlock(index, buffer, row, col, {{std::string(value)}});
  std::string quoted = CsvQuote(value, index.delimiter);
  if (auto range = index.CellRange(buffer, row, col)) return {_Edit(*range, quoted)};
  std::vector<std::string> raw = _Raw(index, buffer, row);
  raw.resize(col + 1);
  raw[col] = quoted;
  return _ReplaceRows(index, buffer, row, {_Join(raw, std::string(1, index.delimiter))});
}

auto CsvClearCells(CsvIndex &index, const Buffer &buffer, CsvBlock block) -> std::vector<LspTextEdit>
{
  I32 last = std::min(block.row1, index.RowCount() - 1);
  std::vector<LspTextEdit> edits;
  if (last - block.row0 + 1 > CSV_BULK_ROWS) {
    std::vector<std::string> texts;
    for (I32 r = block.row0; r <= last; r++) {
      std::vector<std::string> raw = _Raw(index, buffer, r);
      for (I32 c = block.col0; c <= block.col1 && c < (I32)raw.size(); c++) raw[c].clear();
      texts.push_back(_Join(raw, std::string(1, index.delimiter)));
    }
    return _ReplaceRows(index, buffer, block.row0, texts);
  }
  for (I32 r = block.row0; r <= last; r++) {
    for (I32 c = block.col0; c <= block.col1; c++) {
      auto range = index.CellRange(buffer, r, c);
      if (range && !Buffer::RangeEmpty(*range)) edits.push_back(_Edit(*range, ""));
    }
  }
  return edits;
}

auto CsvPasteBlock(CsvIndex &index, const Buffer &buffer, I32 row, I32 col,
                   const std::vector<std::vector<std::string>> &values) -> std::vector<LspTextEdit>
{
  std::string delim(1, index.delimiter);
  I32 rows = index.RowCount();
  std::vector<std::string> changed, appended;
  for (I32 r = rows; r < row; r++) appended.push_back("");  // pasting below the end
  for (I32 i = 0; i < (I32)values.size(); i++) {
    I32 r = row + i;
    std::vector<std::string> raw = r < rows ? _Raw(index, buffer, r) : std::vector<std::string>();
    if ((I32)raw.size() < col + (I32)values[i].size()) raw.resize(col + values[i].size());
    for (I32 j = 0; j < (I32)values[i].size(); j++) raw[col + j] = CsvQuote(values[i][j], index.delimiter);
    (r < rows ? changed : appended).push_back(_Join(raw, delim));
  }
  std::vector<LspTextEdit> edits = _ReplaceRows(index, buffer, row, changed);
  std::vector<LspTextEdit> more = _AppendRows(index, buffer, appended);
  edits.insert(edits.end(), more.begin(), more.end());
  return edits;
}


auto CsvParseClipboard(std::string_view text, char file_delimiter) -> std::vector<std::vector<std::string>>
{
  char delim = text.find('\t') != std::string_view::npos ? '\t' : file_delimiter;
  if (text.ends_with('\n')) text.remove_suffix(1);
  std::vector<std::vector<std::string>> rows;
  std::string row_text;
  bool in_quote = false;
  size_t start = 0;
  while (start <= text.size()) {
    size_t nl = text.find('\n', start);
    std::string_view line = text.substr(start, nl == std::string_view::npos ? std::string_view::npos : nl - start);
    if (line.ends_with('\r')) line.remove_suffix(1);
    if (in_quote) row_text += '\n';
    row_text += line;
    in_quote = CsvScanLine(line, delim, in_quote).in_quote;
    if (!in_quote || nl == std::string_view::npos) {
      std::vector<std::string> values;
      for (const CsvCell &c : CsvParseRow(row_text, delim).cells) values.push_back(c.value);
      rows.push_back(std::move(values));
      row_text.clear();
    }
    if (nl == std::string_view::npos) break;
    start = nl + 1;
  }
  return rows;
}

auto CsvInsertRows(CsvIndex &index, const Buffer &buffer, I32 at, I32 count) -> std::vector<LspTextEdit>
{
  if (index.ColCount() == 0 || count <= 0) return {};
  std::vector<std::string> rows(count, std::string(index.ColCount() - 1, index.delimiter));
  if (at >= index.RowCount()) return _AppendRows(index, buffer, rows);
  BufferCurs pos = {index.RowFirstLine(at), 0};
  return {_Edit({pos, pos}, _Join(rows, "\n") + "\n")};
}

auto CsvDeleteRows(CsvIndex &index, const Buffer &buffer, I32 first, I32 count) -> std::vector<LspTextEdit>
{
  I32 last = std::min(first + count, index.RowCount()) - 1;
  if (first < 0 || last < first) return {};
  BufferRange range;
  if (last + 1 < index.RowCount()) {
    range = {{index.RowFirstLine(first), 0}, {index.RowFirstLine(last + 1), 0}};
  } else if (first > 0) {
    // Through the last row: take the line break before them, keep the one after.
    range = {index.RowRange(buffer, first - 1).to, index.RowRange(buffer, last).to};
  } else {
    range = {{0, 0}, index.RowRange(buffer, last).to};
  }
  return {_Edit(range, "")};
}

auto CsvInsertColumns(CsvIndex &index, const Buffer &buffer, I32 at, I32 count) -> std::vector<LspTextEdit>
{
  std::vector<std::string> texts;
  for (I32 r = 0; r < index.RowCount(); r++) {
    std::vector<std::string> raw = _Raw(index, buffer, r);
    if ((I32)raw.size() >= at) raw.insert(raw.begin() + at, count, "");
    texts.push_back(_Join(raw, std::string(1, index.delimiter)));
  }
  return _ReplaceRows(index, buffer, 0, texts);
}

auto CsvDeleteColumns(CsvIndex &index, const Buffer &buffer, I32 first, I32 count) -> std::vector<LspTextEdit>
{
  std::vector<std::string> texts;
  for (I32 r = 0; r < index.RowCount(); r++) {
    std::vector<std::string> raw = _Raw(index, buffer, r);
    if ((I32)raw.size() > first) raw.erase(raw.begin() + first, raw.begin() + std::min<I32>(first + count, (I32)raw.size()));
    texts.push_back(_Join(raw, std::string(1, index.delimiter)));
  }
  return _ReplaceRows(index, buffer, 0, texts);
}

auto CsvMoveRows(CsvIndex &index, const Buffer &buffer, I32 first, I32 count, I32 before) -> std::vector<LspTextEdit>
{
  I32 end = first + count;
  if (count <= 0 || first < 0 || end > index.RowCount() || before < 0 || before > index.RowCount()) return {};
  if (before >= first && before <= end) return {};
  I32 lo = std::min(first, before), hi = std::max(end, before);
  std::vector<std::string> moved, others, order;
  for (I32 r = first; r < end; r++) moved.push_back(index.Row(buffer, r).text);
  for (I32 r = lo; r < hi; r++) if (r < first || r >= end) others.push_back(index.Row(buffer, r).text);
  if (before < first) { order = moved; order.insert(order.end(), others.begin(), others.end()); }
  else { order = others; order.insert(order.end(), moved.begin(), moved.end()); }
  BufferRange span = {index.RowRange(buffer, lo).from, index.RowRange(buffer, hi - 1).to};
  return {_Edit(span, _Join(order, "\n"))};
}
