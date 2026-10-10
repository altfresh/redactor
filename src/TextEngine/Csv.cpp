#include "Csv.hpp"

auto CsvScanLine(std::string_view line, char delimiter, bool in_quote) -> CsvLineScan
{
  CsvLineScan scan;
  bool field_start = !in_quote;
  for (size_t i = 0; i < line.size(); i++) {
    char c = line[i];
    if (in_quote) {
      if (c == '"') {
        if (i + 1 < line.size() && line[i + 1] == '"') i++;
        else in_quote = false;
      }
    } else if (c == delimiter) {
      scan.delimiters++;
      field_start = true;
      continue;
    } else if (c == '"' && field_start) {
      in_quote = true;
    }
    field_start = false;
  }
  scan.in_quote = in_quote;
  return scan;
}

auto CsvParseRow(std::string_view text, char delimiter) -> CsvRow
{
  CsvRow row;
  size_t i = 0;
  for (;;) {
    CsvCell cell;
    cell.begin = (U32)i;
    if (i < text.size() && text[i] == '"') {
      i++;
      bool closed = false;
      while (i < text.size()) {
        if (text[i] == '"') {
          if (i + 1 < text.size() && text[i + 1] == '"') {
            cell.value += '"';
            i += 2;
            continue;
          }
          i++;
          closed = true;
          break;
        }
        cell.value += text[i++];
      }
      if (!closed) row.open_quote = true;
    }
    // Unquoted text, or anything between a closing quote and the delimiter.
    while (i < text.size() && text[i] != delimiter) cell.value += text[i++];
    cell.end = (U32)i;
    row.cells.push_back(std::move(cell));
    if (i >= text.size()) break;
    i++;  // the delimiter
  }
  return row;
}

auto CsvQuote(std::string_view value, char delimiter) -> std::string
{
  const char special[] = {delimiter, '"', '\n', '\r'};
  if (value.find_first_of(std::string_view(special, sizeof(special))) == std::string_view::npos) {
    return std::string(value);
  }
  std::string out = "\"";
  for (char c : value) {
    if (c == '"') out += '"';
    out += c;
  }
  out += '"';
  return out;
}

auto CsvDetectDelimiter(std::string_view sample, std::string_view filename) -> char
{
  if (filename.ends_with(".tsv") || filename.ends_with(".TSV")) return '\t';
  std::string_view first = sample.substr(0, sample.find('\n'));
  char best = ',';
  I32 best_count = 0;
  for (char candidate : {',', '\t', ';'}) {
    I32 count = CsvScanLine(first, candidate, false).delimiters;
    if (count > best_count) {
      best = candidate;
      best_count = count;
    }
  }
  return best;
}
