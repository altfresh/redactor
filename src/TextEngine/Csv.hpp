/* CSV text: one row or line at a time, no buffer or UI */
#pragma once

#include "Basics/Types.hpp"
#include <string>
#include <string_view>
#include <vector>

struct CsvCell
{
  std::string value;  // unquoted, "" turned into "
  U32 begin = 0;      // the cell's raw bytes in the row text, quotes included
  U32 end = 0;
};

struct CsvRow
{
  std::vector<CsvCell> cells;
  bool open_quote = false;  // the text ended inside a quoted field
};

struct CsvLineScan
{
  bool in_quote = false;  // the line ends inside a quoted field
  I32 delimiters = 0;     // outside quotes
};

// One buffer line, starting inside a quoted field or not.
auto CsvScanLine(std::string_view line, char delimiter, bool in_quote) -> CsvLineScan;
// One row's text without its final line break; it may hold line breaks
// inside quotes. A field is quoted only if it starts with a quote.
auto CsvParseRow(std::string_view text, char delimiter) -> CsvRow;
// The value as a field: quoted only if it has to be.
auto CsvQuote(std::string_view value, char delimiter) -> std::string;
// \t for .tsv; otherwise whichever of , \t ; the first line has most of
// outside quotes, and , when it has none.
auto CsvDetectDelimiter(std::string_view sample, std::string_view filename) -> char;
