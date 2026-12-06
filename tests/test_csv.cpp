#include "test_common.hpp"
#include "TextEngine/Buffer.hpp"
#include "TextEngine/Csv.hpp"
#include "TextEngine/CsvIndex.hpp"
#include "TextEngine/CsvEdits.hpp"
#include "TextEngine/Editor.hpp"
#include "Services/LspService.hpp"
#include "Ext/HighlightScopes.hpp"
#include "Ext/ExtensionRegistry.hpp"
#include "Gfx/ResourcePack.hpp"
#include <algorithm>
#include <functional>
#include <random>
#include <chrono>
#include <cstdio>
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

static std::string BufText(const Buffer &b) { return b.GetRange(b.GetWholeRange()); }

static void SetText(Buffer &b, std::string_view text)
{
  b.Remove(b.GetWholeRange());
  b.Insert({0, 0}, text);
}

void test_csv_index_rows()
{
  Buffer buf;
  SetText(buf, "a,b,c\n\"two\nlines\",x\n\nlast,1");
  CsvIndex index;
  index.Sync(buf);
  assert(index.RowCount() == 4);                 // the empty line is a row with one empty cell
  assert(index.RowFirstLine(0) == 0 && index.RowFirstLine(1) == 1);
  assert(index.RowLastLine(1) == 2);             // "two\nlines" spans lines 1-2
  assert(index.RowFirstLine(2) == 3 && index.RowFirstLine(3) == 4);
  assert(index.ColCount() == 3);
  assert(index.CellCount(1) == 2 && index.CellCount(2) == 1);
  assert(index.Cell(buf, 1, 0) == "two\nlines");
  assert(index.Cell(buf, 3, 1) == "1");
  assert(index.Cell(buf, 3, 2) == "");           // past the row's end
  assert(!index.CellRange(buf, 3, 2));
  assert(index.malformed_from_line == -1);

  // A final line break doesn't make an extra row.
  SetText(buf, "a,b\n1,2\n");
  index.Sync(buf);
  assert(index.RowCount() == 2 && index.RowsEndLine() == 2);

  // An unclosed quote takes the rest of the file.
  SetText(buf, "a,b\n\"open,1\n2,3\n");
  index.Sync(buf);
  assert(index.RowCount() == 2);
  assert(index.malformed_from_line == 1);
  assert(index.Cell(buf, 1, 0) == "open,1\n2,3\n");
}
REGISTER_TEST(test_csv_index_rows);

void test_csv_index_cell_range()
{
  Buffer buf;
  SetText(buf, "\xC3\xA9,\"q,1\",z\n\"m\nn\",tail");
  CsvIndex index;
  index.Sync(buf);
  BufferRange r = *index.CellRange(buf, 0, 1);
  assert(r.from.line == 0 && r.from.column == 2);   // after "é," : 2 characters, 3 bytes
  assert(r.to.line == 0 && r.to.column == 7);
  r = *index.CellRange(buf, 1, 1);
  assert(r.from.line == 2 && r.from.column == 3);   // "n\"," on the row's second line
  assert(r.to.line == 2 && r.to.column == 7);
  BufferRange row = index.RowRange(buf, 1);
  assert(row.from.line == 1 && row.from.column == 0 && row.to.line == 2 && row.to.column == 7);
}
REGISTER_TEST(test_csv_index_cell_range);

// The incrementally synced index always equals a fresh scan of the same text.
void test_csv_index_incremental_matches_full()
{
  std::mt19937 rng(1234);
  const char *pieces[] = {"a", ",", "\"", "\n", "\"\"", "x,y\n", "\"p\nq\"", ""};
  Buffer buf;
  SetText(buf, "h1,h2,h3\n1,2,3\n\"m\nl\",5,6\n7,8,9\n");
  CsvIndex index;
  index.Sync(buf);
  for (int step = 0; step < 3000; step++) {
    I32 line = (I32)(rng() % buf.lines.size());
    I32 col = (I32)(rng() % (buf.LineLength(line) + 1));
    if (rng() % 3 == 0 && buf.lines.size() > 1) {
      I32 line2 = std::min<I32>(line + (I32)(rng() % 3), (I32)buf.lines.size() - 1);
      I32 col2 = (I32)(rng() % (buf.LineLength(line2) + 1));
      if (line2 == line && col2 < col) std::swap(col, col2);
      if (!(line2 == line && col2 == col)) buf.Remove({{line, col}, {line2, col2}});
    } else {
      buf.Insert({line, col}, pieces[rng() % (sizeof(pieces) / sizeof(pieces[0]))]);
    }
    if (rng() % 4 == 0) continue;               // several edits between syncs, too
    index.Sync(buf);

    Buffer fresh_buf;
    SetText(fresh_buf, BufText(buf));
    CsvIndex fresh;
    fresh.Sync(fresh_buf);
    assert(index.RowCount() == fresh.RowCount());
    assert(index.ColCount() == fresh.ColCount());
    assert(index.RowsEndLine() == fresh.RowsEndLine());
    assert(index.malformed_from_line == fresh.malformed_from_line);
    for (I32 r = 0; r < fresh.RowCount(); r++) {
      assert(index.RowFirstLine(r) == fresh.RowFirstLine(r));
      assert(index.CellCount(r) == fresh.CellCount(r));
    }
  }
}
REGISTER_TEST(test_csv_index_incremental_matches_full);


// 1M rows: the first scan, and a re-sync after one edit near the top.
void test_csv_index_large_file_speed()
{
  std::string text;
  text.reserve(40 * 1000000);
  for (int i = 0; i < 1000000; i++) {
    text += std::to_string(i);
    text += ",name ";
    text += std::to_string(i % 977);
    text += ",\"note, with comma\",12.5\n";
  }
  auto tl = std::chrono::steady_clock::now();
  Buffer buf;
  buf.Insert({0, 0}, text);
  CsvIndex index;
  auto t0 = std::chrono::steady_clock::now();
  printf("  1M rows: loading the buffer %.0f ms\n", std::chrono::duration<double, std::milli>(t0 - tl).count());
  index.Sync(buf);
  auto t1 = std::chrono::steady_clock::now();
  buf.Insert({10, 0}, "x");
  index.Sync(buf);
  auto t2 = std::chrono::steady_clock::now();
  double scan_ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
  double sync_ms = std::chrono::duration<double, std::milli>(t2 - t1).count();
  printf("  1M rows: scan %.0f ms, re-sync after an edit %.2f ms\n", scan_ms, sync_ms);
  assert(index.RowCount() == 1000000 && index.ColCount() == 4);
#if defined(__OPTIMIZE__) && !defined(__SANITIZE_ADDRESS__)
  assert(scan_ms < 3000);
  assert(sync_ms < 50);
#endif
}
REGISTER_TEST(test_csv_index_large_file_speed);

// Applies edits the way Editor::ApplyEditsAsOneStep does (last first).
static void Apply(Buffer &buf, std::vector<LspTextEdit> edits)
{
  std::sort(edits.begin(), edits.end(), [](const LspTextEdit &a, const LspTextEdit &b) {
    return a.start_line != b.start_line ? a.start_line > b.start_line : a.start_col > b.start_col;
  });
  for (const LspTextEdit &e : edits) {
    BufferCurs from = {(int)e.start_line, (int)e.start_col}, to = {(int)e.end_line, (int)e.end_col};
    if (!Buffer::CursorsEqual(from, to)) buf.Remove({from, to});
    if (!e.new_text.empty()) buf.Insert(from, e.new_text);
  }
}

static std::string Edited(std::string_view text, std::function<std::vector<LspTextEdit>(CsvIndex &, Buffer &)> action)
{
  Buffer buf;
  SetText(buf, text);
  CsvIndex index;
  index.Sync(buf);
  Apply(buf, action(index, buf));
  return BufText(buf);
}

void test_csv_edits_set_cell()
{
  auto set = [](I32 r, I32 c, std::string v) {
    return [=](CsvIndex &i, Buffer &b) { return CsvSetCell(i, b, r, c, v); };
  };
  assert(Edited("a,b\n1,2\n", set(1, 1, "x")) == "a,b\n1,x\n");
  assert(Edited("a,b\n1,2\n", set(1, 0, "x,y")) == "a,b\n\"x,y\",2\n");        // quoted only when needed
  assert(Edited("a,\"b\"\n1,2\n", set(1, 0, "z")) == "a,\"b\"\nz,2\n");          // other quoting untouched
  assert(Edited("a,b\n1\n", set(1, 2, "x")) == "a,b\n1,,x\n");                 // past a short row's end
  assert(Edited("a,\"q\nr\",c\n", set(0, 2, "Z")) == "a,\"q\nr\",Z\n");         // after a multi-line cell
  assert(Edited("a,b", set(0, 1, "")) == "a,");
}
REGISTER_TEST(test_csv_edits_set_cell);

void test_csv_edits_set_cell_after_multibyte()
{
  auto set = [](CsvIndex &i, Buffer &b) { return CsvSetCell(i, b, 0, 2, "new"); };
  assert(Edited("\xC3\xA9\xF0\x9F\x98\x80,\"\xC3\xA9,x\",old\n", set) == "\xC3\xA9\xF0\x9F\x98\x80,\"\xC3\xA9,x\",new\n");
}
REGISTER_TEST(test_csv_edits_set_cell_after_multibyte);

void test_csv_edits_clear_and_paste()
{
  auto clear = [](CsvIndex &i, Buffer &b) { return CsvClearCells(i, b, {0, 1, 1, 2}); };
  assert(Edited("a,b,c\n1,2,3\n4,5,6\n", clear) == "a,,\n1,,\n4,5,6\n");
  auto paste = [](CsvIndex &i, Buffer &b) {
    return CsvPasteBlock(i, b, 1, 1, {{"x", "y"}, {"z,w", ""}, {"new"}});
  };
  assert(Edited("a,b,c\n1,2,3\n", paste) == "a,b,c\n1,x,y\n,\"z,w\",\n,new\n");  // grows the table
  assert(Edited("a,b\n1,2", paste) == "a,b\n1,x,y\n,\"z,w\",\n,new");            // no final line break

  using Rows = std::vector<std::vector<std::string>>;
  assert(CsvParseClipboard("a\tb\nc\td\n", ',') == (Rows{{"a", "b"}, {"c", "d"}}));
  assert(CsvParseClipboard("a,b\nc", ',') == (Rows{{"a", "b"}, {"c"}}));
  assert(CsvParseClipboard("\"x\ty\"\tz", ',') == (Rows{{"x\ty", "z"}}));
  assert(CsvParseClipboard("single", ',') == (Rows{{"single"}}));
}
REGISTER_TEST(test_csv_edits_clear_and_paste);

void test_csv_edits_rows_and_columns()
{
  auto ins_rows = [](I32 at, I32 n) { return [=](CsvIndex &i, Buffer &b) { return CsvInsertRows(i, b, at, n); }; };
  auto del_rows = [](I32 at, I32 n) { return [=](CsvIndex &i, Buffer &b) { return CsvDeleteRows(i, b, at, n); }; };
  auto ins_cols = [](I32 at, I32 n) { return [=](CsvIndex &i, Buffer &b) { return CsvInsertColumns(i, b, at, n); }; };
  auto del_cols = [](I32 at, I32 n) { return [=](CsvIndex &i, Buffer &b) { return CsvDeleteColumns(i, b, at, n); }; };
  const char *t = "a,b,c\n1,2,3\n4,5,6\n";
  assert(Edited(t, ins_rows(1, 1)) == "a,b,c\n,,\n1,2,3\n4,5,6\n");
  assert(Edited(t, ins_rows(3, 2)) == "a,b,c\n1,2,3\n4,5,6\n,,\n,,\n");
  assert(Edited(t, del_rows(1, 1)) == "a,b,c\n4,5,6\n");
  assert(Edited(t, del_rows(0, 3)) == "");                                // every row: nothing left
  assert(Edited(t, ins_cols(1, 1)) == "a,,b,c\n1,,2,3\n4,,5,6\n");
  assert(Edited(t, ins_cols(3, 1)) == "a,b,c,\n1,2,3,\n4,5,6,\n");
  assert(Edited(t, del_cols(1, 1)) == "a,c\n1,3\n4,6\n");
  assert(Edited(t, del_cols(0, 3)) == "\n\n\n");
  assert(Edited("a,\"x,y\",c\n1\n", del_cols(1, 1)) == "a,c\n1\n");           // short rows untouched
  assert(Edited("a,\"x,y\",c\n", del_cols(0, 1)) == "\"x,y\",c\n");            // quoting kept as written
  {
    LspService lsp(std::vector<LspLaunch>{});
    HighlightScopes hl;
    ResourcePack res;
    ExtensionRegistry registry;
    Editor ed(lsp, hl, res, registry);
    ed.buffer.Insert({0, 0}, t);
    CsvIndex index;
    index.Sync(ed.buffer);
    ed.ApplyEditsAsOneStep(CsvDeleteColumns(index, ed.buffer, 1, 1));
    assert(BufText(ed.buffer) == "a,c\n1,3\n4,6\n");
    ed.Undo();
    assert(BufText(ed.buffer) == t);                 // one step, back exactly
  }
}
REGISTER_TEST(test_csv_edits_rows_and_columns);

void test_csv_edits_rows_at_end_of_file()
{
  auto ins_end = [](CsvIndex &i, Buffer &b) { return CsvInsertRows(i, b, i.RowCount(), 1); };
  auto del_last = [](CsvIndex &i, Buffer &b) { return CsvDeleteRows(i, b, i.RowCount() - 1, 1); };
  assert(Edited("a,b\n1,2", ins_end) == "a,b\n1,2\n,");
  assert(Edited("a,b\n1,2\n", ins_end) == "a,b\n1,2\n,\n");
  assert(Edited("a,b\n1,2", del_last) == "a,b");
  assert(Edited("a,b\n1,2\n", del_last) == "a,b\n");
  assert(Edited("", ins_end) == "");
  auto del_all = [](CsvIndex &i, Buffer &b) { return CsvDeleteRows(i, b, 0, i.RowCount()); };
  assert(Edited("1,2\n3,4\n", del_all) == "");                              // no stray line break left
  assert(Edited("1,2\n3,4", del_all) == "");                                          // nothing to shape a row on: no columns
}
REGISTER_TEST(test_csv_edits_rows_at_end_of_file);

// Past CSV_BULK_ROWS the single replacement gives the same text.
void test_csv_edits_bulk_matches_per_row()
{
  std::string text;
  for (int i = 0; i < CSV_BULK_ROWS + 5; i++) text += std::to_string(i) + ",\"q,\"\"" + std::to_string(i) + "\"\"\",z\n";
  std::string per_row;
  for (int i = 0; i < CSV_BULK_ROWS + 5; i++) per_row += std::to_string(i) + ",z\n";
  assert(Edited(text, [](CsvIndex &i, Buffer &b) { return CsvDeleteColumns(i, b, 1, 1); }) == per_row);
  auto edits_count = [&](std::string_view t) {
    Buffer buf;
    SetText(buf, t);
    CsvIndex index;
    index.Sync(buf);
    return CsvDeleteColumns(index, buf, 1, 1).size();
  };
  assert(edits_count(text) == 1);
  assert(edits_count("a,b\nc,d\n") == 2);
}
REGISTER_TEST(test_csv_edits_bulk_matches_per_row);

void test_csv_edits_multiline_rows()
{
  const char *t = "a,\"one\ntwo\",c\n1,2,3\n";
  assert(Edited(t, [](CsvIndex &i, Buffer &b) { return CsvSetCell(i, b, 0, 1, "x"); }) == "a,x,c\n1,2,3\n");
  assert(Edited(t, [](CsvIndex &i, Buffer &b) { return CsvSetCell(i, b, 1, 0, "p\nq"); }) == "a,\"one\ntwo\",c\n\"p\nq\",2,3\n");
  assert(Edited(t, [](CsvIndex &i, Buffer &b) { return CsvDeleteRows(i, b, 0, 1); }) == "1,2,3\n");
  assert(Edited(t, [](CsvIndex &i, Buffer &b) { return CsvDeleteColumns(i, b, 0, 1); }) == "\"one\ntwo\",c\n2,3\n");
  assert(Edited(t, [](CsvIndex &i, Buffer &b) { return CsvInsertRows(i, b, 1, 1); }) == "a,\"one\ntwo\",c\n,,\n1,2,3\n");
  assert(Edited(t, [](CsvIndex &i, Buffer &b) { return CsvClearCells(i, b, {0, 1, 0, 1}); }) == "a,,c\n1,2,3\n");
}
REGISTER_TEST(test_csv_edits_multiline_rows);

void test_csv_edits_move_rows()
{
  auto move = [](I32 first, I32 count, I32 before) {
    return [=](CsvIndex &i, Buffer &b) { return CsvMoveRows(i, b, first, count, before); };
  };
  const char *t = "h\n1\n2\n3\n4\n";
  assert(Edited(t, move(1, 1, 4)) == "h\n2\n3\n1\n4\n");
  assert(Edited(t, move(3, 2, 1)) == "h\n3\n4\n1\n2\n");
  assert(Edited(t, move(1, 1, 5)) == "h\n2\n3\n4\n1\n");      // to the end
  assert(Edited("h\n1\n2", move(1, 1, 3)) == "h\n2\n1");       // no final line break: rows stay apart
  assert(Edited("h\n1\n2", move(2, 1, 1)) == "h\n2\n1");
  assert(Edited("h\n\"a\nb\"\n2\n", move(1, 1, 3)) == "h\n2\n\"a\nb\"\n");  // a multi-line row arrives whole
  assert(Edited(t, move(1, 2, 2)) == t);                       // into itself: nothing
}
REGISTER_TEST(test_csv_edits_move_rows);

// A Latin-1 byte the buffer counts with the next one as a single column
// (0xE9 then ","): cell edits still land on the right bytes.
void test_csv_edits_non_utf8_bytes()
{
  assert(Edited("Caf\xE9,old,z\n", [](CsvIndex &i, Buffer &b) { return CsvSetCell(i, b, 0, 1, "new"); }) == "Caf\xE9,new,z\n");
  assert(Edited("Caf\xE9,old,z\n", [](CsvIndex &i, Buffer &b) { return CsvClearCells(i, b, {0, 1, 0, 1}); }) == "Caf\xE9,,z\n");
}
REGISTER_TEST(test_csv_edits_non_utf8_bytes);

// Cell positions count a byte that isn't UTF-8 as one column, as the buffer does.
void test_csv_index_cell_range_non_utf8()
{
  Buffer buf;
  SetText(buf, "x\xA9,old,z\n");
  CsvIndex index;
  index.Sync(buf);
  BufferRange r = *index.CellRange(buf, 0, 1);
  assert(r.from.line == 0 && r.from.column == 3 && r.to.column == 6);
  assert(buf.GetRange(r) == "old");
}
REGISTER_TEST(test_csv_index_cell_range_non_utf8);

// Big table actions on a 200k-row file through the editor, as the table runs
// them: clearing a block, undoing it, moving a row far.
void test_csv_edits_large_file_actions_speed()
{
  std::string text;
  for (int i = 0; i < 200000; i++) text += std::to_string(i) + ",name " + std::to_string(i) + ",x\n";
  LspService lsp(std::vector<LspLaunch>{});
  HighlightScopes hl;
  ResourcePack res;
  ExtensionRegistry registry;
  Editor ed(lsp, hl, res, registry);
  ed.buffer.Insert({0, 0}, text);
  ed.SetCanShowTable(true);
  ed.ToggleTableView(res);
  CsvIndex &index = ed.Table()->index;
  auto time = [](auto f) {
    auto t0 = std::chrono::steady_clock::now();
    f();
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
  };
  double clear_ms = time([&] { index.Sync(ed.buffer); ed.ApplyEditsAsOneStep(CsvClearCells(index, ed.buffer, {10, 0, 2009, 2})); });
  double undo_ms = time([&] { ed.Undo(); });
  assert(BufText(ed.buffer) == text);
  double move_ms = time([&] { index.Sync(ed.buffer); ed.ApplyEditsAsOneStep(CsvMoveRows(index, ed.buffer, 1, 1, 100000)); });
  double bulk_ms = time([&] { index.Sync(ed.buffer); ed.ApplyEditsAsOneStep(CsvClearCells(index, ed.buffer, {0, 1, CSV_BULK_ROWS + 10, 1})); });
  printf("  200k rows: clear 2000x3 %.0f ms, undo %.0f ms, far move %.0f ms, bulk clear %.0f ms\n", clear_ms, undo_ms, move_ms, bulk_ms);
#if defined(__OPTIMIZE__) && !defined(__SANITIZE_ADDRESS__)
  assert(clear_ms < 1000 && undo_ms < 1000 && move_ms < 1000 && bulk_ms < 1000);
#endif
}
REGISTER_TEST(test_csv_edits_large_file_actions_speed);
