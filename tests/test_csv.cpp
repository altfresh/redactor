#include "test_common.hpp"
#include "TextEngine/Buffer.hpp"
#include "TextEngine/Csv.hpp"
#include <cassert>
#include <string>
#include <vector>

// Edits shrink the unchanged start and end of the buffer to what they touch;
// a new buffer counts as entirely changed.
void test_buffer_unchanged_lines()
{
  Buffer buf;
  buf.Insert({0, 0}, "0\n1\n2\n3\n4\n5\n6\n7\n8\n9");
  assert(buf.unchanged_prefix == 0 && buf.unchanged_suffix == 0);

  buf.MarkUnchanged();
  buf.Insert({3, 1}, "x\ny");          // line 3 becomes "3x", a new line "y" follows
  assert(buf.unchanged_prefix == 3);
  assert(buf.unchanged_suffix == 6);   // "4".."9" keep their text

  buf.Remove({{6, 0}, {8, 0}});        // lines "5" and "6" go; "7" moves up to line 6
  assert(buf.unchanged_prefix == 3);
  assert(buf.unchanged_suffix == 2);   // "8", "9"

  buf.MarkUnchanged();
  assert(buf.unchanged_prefix == INT32_MAX && buf.unchanged_suffix == INT32_MAX);
  buf = Buffer();
  assert(buf.unchanged_prefix == 0 && buf.unchanged_suffix == 0);
}
REGISTER_TEST(test_buffer_unchanged_lines);

static std::vector<std::string> Values(const CsvRow &row)
{
  std::vector<std::string> out;
  for (const CsvCell &c : row.cells) out.push_back(c.value);
  return out;
}

void test_csv_parse_row()
{
  using V = std::vector<std::string>;
  assert(Values(CsvParseRow("a,b,c", ',')) == (V{"a", "b", "c"}));
  assert(Values(CsvParseRow("", ',')) == (V{""}));
  assert(Values(CsvParseRow("a,", ',')) == (V{"a", ""}));
  assert(Values(CsvParseRow(",,", ',')) == (V{"", "", ""}));
  assert(Values(CsvParseRow("\"a, b\",c", ',')) == (V{"a, b", "c"}));
  assert(Values(CsvParseRow("\"say \"\"hi\"\"\",x", ',')) == (V{"say \"hi\"", "x"}));
  assert(Values(CsvParseRow("\"two\nlines\",x", ',')) == (V{"two\nlines", "x"}));
  assert(Values(CsvParseRow("a\"b,c", ',')) == (V{"a\"b", "c"}));      // a quote mid-field is literal
  assert(Values(CsvParseRow("\"a\"b,c", ',')) == (V{"ab", "c"}));      // text after the closing quote is kept
  assert(Values(CsvParseRow("a;b,c", ';')) == (V{"a", "b,c"}));
  assert(Values(CsvParseRow("a\tb", '\t')) == (V{"a", "b"}));

  CsvRow row = CsvParseRow("x,\"y,z\",", ',');
  assert(row.cells[0].begin == 0 && row.cells[0].end == 1);
  assert(row.cells[1].begin == 2 && row.cells[1].end == 7);            // quotes included
  assert(row.cells[2].begin == 8 && row.cells[2].end == 8);
  assert(!row.open_quote);
  assert(CsvParseRow("a,\"open", ',').open_quote);
}
REGISTER_TEST(test_csv_parse_row);

void test_csv_scan_line()
{
  CsvLineScan s = CsvScanLine("a,b,c", ',', false);
  assert(!s.in_quote && s.delimiters == 2);
  s = CsvScanLine("a,\"b,c", ',', false);                              // opens a quote
  assert(s.in_quote && s.delimiters == 1);
  s = CsvScanLine("still, inside\",d", ',', true);                     // closes it, then one more cell
  assert(!s.in_quote && s.delimiters == 1);
  s = CsvScanLine("\"\"\"\",x", ',', false);                           // a field holding one quote
  assert(!s.in_quote && s.delimiters == 1);
  s = CsvScanLine("a\"b,c", ',', false);                               // quote mid-field: literal
  assert(!s.in_quote && s.delimiters == 1);
}
REGISTER_TEST(test_csv_scan_line);

void test_csv_quote()
{
  assert(CsvQuote("plain", ',') == "plain");
  assert(CsvQuote("", ',') == "");
  assert(CsvQuote("a,b", ',') == "\"a,b\"");
  assert(CsvQuote("a;b", ',') == "a;b");
  assert(CsvQuote("a;b", ';') == "\"a;b\"");
  assert(CsvQuote("say \"hi\"", ',') == "\"say \"\"hi\"\"\"");
  assert(CsvQuote("two\nlines", ',') == "\"two\nlines\"");
  // Parsing a quoted value gives it back.
  for (const char *v : {"a,b", "say \"hi\"", "two\nlines", "\"", ""}) {
    assert(CsvParseRow(CsvQuote(v, ','), ',').cells[0].value == v);
  }
}
REGISTER_TEST(test_csv_quote);

void test_csv_detect_delimiter()
{
  assert(CsvDetectDelimiter("a,b,c\n1,2,3\n", "data.csv") == ',');
  assert(CsvDetectDelimiter("a\tb\tc\n", "data.csv") == '\t');
  assert(CsvDetectDelimiter("a;b;c\n1,5;2,5;3\n", "data.csv") == ';');   // decimal commas below don't count
  assert(CsvDetectDelimiter("a,b\n", "data.tsv") == '\t');
  assert(CsvDetectDelimiter("\"x;y\",b\n", "data.csv") == ',');         // inside quotes doesn't count
  assert(CsvDetectDelimiter("single\n", "data.csv") == ',');
  assert(CsvDetectDelimiter("", "") == ',');
}
REGISTER_TEST(test_csv_detect_delimiter);
