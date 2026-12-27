// The CSV/TSV parser behind the table view and clipboard paste. Besides not
// crashing: cell offsets stay inside the row, and quoting a parsed value and
// parsing it again gives the value back.
#include "TextEngine/Csv.hpp"
#include "TextEngine/CsvEdits.hpp"
#include <cstddef>
#include <cstdint>
#include <string>

extern "C" int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
  if (size < 1) return 0;
  static const char kDelims[] = {',', '\t', ';', '|'};
  char delim = kDelims[data[0] % 4];
  std::string_view text((const char *)data + 1, size - 1);

  CsvRow row = CsvParseRow(text, delim);
  for (const CsvCell &cell : row.cells) {
    if (cell.begin > cell.end || cell.end > text.size()) __builtin_trap();
    CsvRow again = CsvParseRow(CsvQuote(cell.value, delim), delim);
    if (again.cells.size() != 1 || again.cells[0].value != cell.value || again.open_quote) __builtin_trap();
  }
  (void)CsvScanLine(text, delim, data[0] & 0x80);
  (void)CsvDetectDelimiter(text, (data[0] & 0x40) ? "x.tsv" : "x.csv");
  (void)CsvParseClipboard(text, delim);
  return 0;
}
