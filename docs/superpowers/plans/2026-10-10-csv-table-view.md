# CSV Table View Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Turn the read-only CSV table view into one that edits the file (cells, rows, columns, row moves) and stays fast on 1M-row files, with header, hiding, selection, resizing and per-file settings.

**Architecture:** The editor's `Buffer` stays the source of truth. A `CsvIndex` over the buffer (row start lines plus cell counts, re-synced incrementally from changed-line tracking in `Buffer`) feeds a virtualized `TableView` that draws only visible rows. Table actions are pure functions (`CsvEdits`) that return ranged text edits, applied by the editor as one undo step.

**Tech Stack:** C++20, SDL3 (events, clipboard, cursors), the project's `GfxBuilder` drawing, cJSON (settings), the custom test runner (`tests/test_common.hpp`, `REGISTER_TEST`, `assert`).

**Spec:** `docs/superpowers/specs/2026-10-10-csv-table-view-design.md`

## Global Constraints

- The buffer is the source of truth; every table action is a text edit applied as one undo step (`Editor::ApplyEditsAsOneStep`).
- Untouched text is preserved byte for byte; a value is quoted only if it contains the delimiter, `"`, `\r` or `\n`.
- Buffer lines hold `\n`-separated text only (`DocConv` converts `\r\n` on load/save); new rows are joined with `\n`.
- Buffer columns (`BufferCurs::column`) count UTF-8 characters, not bytes.
- Delimiter: `\t` for `.tsv`, else the most frequent of `,` `\t` `;` in the first line outside quotes, `,` if none.
- Bulk threshold: actions touching more than `CSV_BULK_ROWS = 10000` rows emit one replacement edit.
- Performance: 1M rows / ~100 MB opens in about 1 s in an optimized build; drawing touches only visible rows.
- Settings key `table:<file_target.filename>` in `CrashRecovery::Get/SetSessionState`; value `{"header":bool,"hidden":[int...],"widths":{"<col>":px...}}`.
- Read-only tables (`editor.read_only`, set for SQL results) allow every viewing action and no editing.
- No `std::shared_ptr`/`std::unique_ptr`, no `malloc`/`free` (AGENTS.md, issue #112); use `Box<T>` and value types.
- Match the code style around you: `auto F() -> T` signatures, `this->` member access, comments that say why, `I32`/`F32`/`U64` from `Basics/Types.hpp`.
- New source files go in `src/TextEngine/_amalgam.cpp` **and** in the `unit_tests` source list in `CMakeLists.txt`; new test files go in that list too.
- Build: `cmake --build build`; tests: `./build/RelWithDebInfo/unit_tests` (filter: `--test=<substring>`); ASan: `cmake --build build-asan --target unit_tests && build-asan/Debug/unit_tests`.

## Review Focus

1. **A cell containing a line break, edited or moved:** row ranges must span several buffer lines; a moved multi-line row must arrive intact. → Task 11 `test_csv_edits_multiline_rows`.
2. **A file without a final line break**, then appending, deleting the last rows, or moving a row to the end: no row may merge with another, and no stray empty line may appear. → Task 10 `test_csv_edits_rows_at_end_of_file`.
3. **Undo while the cell editor is open** (the edited cell's row disappears underneath): commit must not write into a different cell. → Task 12 `test_table_edit_commit_after_rows_vanish`.
4. **Non-ASCII text before an edited cell** (`é`, emoji): byte ranges must become character columns, or the edit lands in the wrong place. → Task 9 `test_csv_edits_set_cell_after_multibyte`.
5. **Hidden columns and keyboard navigation/copy:** arrows and Tab must skip hidden columns; copy must leave them out. → Task 7 `test_table_hidden_columns_skipped`.

---

## File Structure

| File | Responsibility |
|---|---|
| `src/TextEngine/Buffer.{hpp,cpp}` (modify) | Track lines unchanged at the start/end since `MarkUnchanged()` |
| `src/TextEngine/Csv.{hpp,cpp}` (create) | Pure CSV text functions: detect delimiter, scan a line, parse a row, quote a value |
| `src/TextEngine/CsvIndex.{hpp,cpp}` (create) | Row index over a `Buffer`, incremental sync, cell access, cell/row buffer ranges |
| `src/TextEngine/CsvEdits.{hpp,cpp}` (create, PR 3) | Table actions → `std::vector<LspTextEdit>` |
| `src/TextEngine/TableView.{hpp,cpp}` (rewrite) | Virtualized drawing, hit testing, selection, settings, cell editor, row dragging |
| `src/TextEngine/Editor.{hpp,cpp}` (modify) | Route events/drawing to the table, `ApplyEditsAsOneStep`, `.tsv`, cursor on toggle-off |
| `src/Structures/StringTable.{hpp,cpp}` (modify) | Remove `ParseCsv` (keep `StringTable` for `MdTableParser`) |
| `src/Redactor/EditorController.{hpp,cpp}` (modify, PR 2) | Load/save table settings in the session store |
| `src/Redactor/Redactor_Views.cpp` (modify) | Table right-click menu; load settings after toggling |
| `src/Redactor/RedactorWindow.cpp` (modify) | Menu targeting for tables, resize cursor, save settings each frame |
| `src/Redactor/SqliteView.cpp` (modify) | Quote with `CsvQuote`; mark results read-only; load settings |
| `tests/test_csv.cpp` (create) | `Csv`, `CsvIndex`, `CsvEdits`, `Buffer` tracking tests |
| `tests/test_table_view.cpp` (create) | `TableView` behaviour through `Editor` events |

Delivery: four stacked PRs. PR 1 = Tasks 1–5, PR 2 = Tasks 6–8, PR 3 = Tasks 9–12, PR 4 = Tasks 13–14. Each PR ends with an in-app check and a PR step.

---

## PR 1: Correct parsing, fast read-only view

### Task 1: Buffer change tracking

**Files:**
- Modify: `src/TextEngine/Buffer.hpp` (struct `Buffer`, after `U64 revision;`)
- Modify: `src/TextEngine/Buffer.cpp` (`Buffer::Remove`, `Buffer::Insert`)
- Create: `tests/test_csv.cpp`
- Modify: `CMakeLists.txt` (`unit_tests` sources: add `tests/test_csv.cpp` after `tests/test_editor.cpp`)

**Interfaces:**
- Produces: `I32 Buffer::unchanged_prefix`, `I32 Buffer::unchanged_suffix` (both 0 for a new buffer), `auto Buffer::MarkUnchanged() -> void` (sets both to `INT32_MAX`).

- [ ] **Step 1: Write the failing test** — create `tests/test_csv.cpp`:

```cpp
#include "test_common.hpp"
#include "TextEngine/Buffer.hpp"
#include <cassert>
#include <string>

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
```

Add `tests/test_csv.cpp` to the `unit_tests` list in `CMakeLists.txt` (after `tests/test_editor.cpp`).

- [ ] **Step 2: Run it to verify it fails**

Run: `cmake --build build --target unit_tests 2>&1 | grep -E "error" | head`
Expected: compile error, `'struct Buffer' has no member named 'unchanged_prefix'`.

- [ ] **Step 3: Implement** — in `Buffer.hpp`, after `U64 revision;`:

```cpp
  // Lines at the start and at the end that no Insert or Remove has touched
  // since MarkUnchanged(); whatever changed lies between them. A new buffer
  // counts as entirely changed. CsvIndex uses it to re-scan only edits.
  I32 unchanged_prefix = 0;
  I32 unchanged_suffix = 0;
  auto MarkUnchanged() -> void;
```

In `Buffer.cpp`, add `#include <algorithm>` and `#include <climits>` to the includes, then after `_BufInsertLine`:

```cpp
// An edit from first_line to last_line (in the lines before it): lines after
// last_line keep their text, however many lines the edit adds or removes.
static
void _BufNoteEdit(Buffer &buffer, I32 first_line, I32 last_line)
{
  I32 after = (I32)buffer.lines.size() - 1 - last_line;
  buffer.unchanged_prefix = std::min(buffer.unchanged_prefix, first_line);
  buffer.unchanged_suffix = std::min(buffer.unchanged_suffix, std::max(after, 0));
}
```

In `Buffer::Remove`, right after `BufferRange return_range = SanitizeRange(range);`:

```cpp
  _BufNoteEdit(*this, std::min(return_range.from.line, return_range.to.line),
               std::max(return_range.from.line, return_range.to.line));
```

In `Buffer::Insert`, replace `if (str.empty()) return cursor;` with:

```cpp
  if (str.empty()) return cursor;
  BufferCurs at = SanitizeCursor(cursor);
  _BufNoteEdit(*this, at.line, at.line);
```

And add, next to `Buffer::~Buffer() {}`:

```cpp
auto Buffer::MarkUnchanged() -> void
{
  this->unchanged_prefix = INT32_MAX;
  this->unchanged_suffix = INT32_MAX;
}
```

- [ ] **Step 4: Run tests**

Run: `cmake --build build --target unit_tests && ./build/RelWithDebInfo/unit_tests --test=buffer_unchanged`
Expected: `[ PASS ] test_buffer_unchanged_lines`. Then the full suite: `./build/RelWithDebInfo/unit_tests 2>&1 | grep -aE "Test Summary|\[ FAIL"` → 0 failed.

- [ ] **Step 5: Commit**

```bash
git add src/TextEngine/Buffer.hpp src/TextEngine/Buffer.cpp tests/test_csv.cpp CMakeLists.txt
git commit -m "buffer: track the lines edits leave unchanged

Co-Authored-By: Claude Opus 5.5 <noreply@anthropic.com>"
```

### Task 2: `Csv` text functions

**Files:**
- Create: `src/TextEngine/Csv.hpp`, `src/TextEngine/Csv.cpp`
- Modify: `src/TextEngine/_amalgam.cpp` (add `#include "Csv.cpp"` after `#include "TableView.cpp"`), `CMakeLists.txt` (`unit_tests`: add `src/TextEngine/Csv.cpp` after `src/TextEngine/TableView.cpp`)
- Test: `tests/test_csv.cpp`

**Interfaces:**
- Produces:
  - `struct CsvCell { std::string value; U32 begin = 0; U32 end = 0; };` (raw byte range `[begin, end)` in the row text, quotes included)
  - `struct CsvRow { std::vector<CsvCell> cells; bool open_quote = false; };`
  - `struct CsvLineScan { bool in_quote = false; I32 delimiters = 0; };`
  - `auto CsvScanLine(std::string_view line, char delimiter, bool in_quote) -> CsvLineScan;`
  - `auto CsvParseRow(std::string_view text, char delimiter) -> CsvRow;`
  - `auto CsvQuote(std::string_view value, char delimiter) -> std::string;`
  - `auto CsvDetectDelimiter(std::string_view sample, std::string_view filename) -> char;`

- [ ] **Step 1: Write the failing tests** — append to `tests/test_csv.cpp` (add `#include "TextEngine/Csv.hpp"` at the top):

```cpp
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
```

Also add `#include <vector>` to the test file's includes.

- [ ] **Step 2: Run to verify failure**

Run: `cmake --build build --target unit_tests 2>&1 | grep -E "error" | head -3`
Expected: `TextEngine/Csv.hpp: No such file or directory`.

- [ ] **Step 3: Implement** — `src/TextEngine/Csv.hpp`:

```cpp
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
```

`src/TextEngine/Csv.cpp`:

```cpp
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
```

Add `#include "Csv.cpp"` to `src/TextEngine/_amalgam.cpp` after `#include "TableView.cpp"`, and `src/TextEngine/Csv.cpp` to `unit_tests` in `CMakeLists.txt` after `src/TextEngine/TableView.cpp`.

- [ ] **Step 4: Run tests**

Run: `cmake --build build --target unit_tests && ./build/RelWithDebInfo/unit_tests --test=test_csv`
Expected: `test_csv_parse_row`, `test_csv_scan_line`, `test_csv_quote`, `test_csv_detect_delimiter` PASS.

- [ ] **Step 5: Commit**

```bash
git add src/TextEngine/Csv.hpp src/TextEngine/Csv.cpp src/TextEngine/_amalgam.cpp CMakeLists.txt tests/test_csv.cpp
git commit -m "csv: parse rows, scan lines, quote values, detect the delimiter

Co-Authored-By: Claude Opus 5.5 <noreply@anthropic.com>"
```

### Task 3: `CsvIndex` with incremental sync

**Files:**
- Create: `src/TextEngine/CsvIndex.hpp`, `src/TextEngine/CsvIndex.cpp`
- Modify: `src/TextEngine/_amalgam.cpp` (`#include "CsvIndex.cpp"` after `Csv.cpp`), `CMakeLists.txt` (`unit_tests`: `src/TextEngine/CsvIndex.cpp` after `Csv.cpp`)
- Test: `tests/test_csv.cpp`

**Interfaces:**
- Consumes: `Buffer::unchanged_prefix/suffix`, `Buffer::MarkUnchanged()` (Task 1); `CsvScanLine`, `CsvParseRow`, `CsvRow` (Task 2).
- Produces:
  - `struct CsvIndexRow { std::string text; CsvRow parsed; };`
  - `struct CsvIndex` with `char delimiter = ','`, `I32 malformed_from_line = -1`, and:
    - `auto Sync(Buffer &buffer) -> void`
    - `auto RowCount() const -> I32`, `auto ColCount() const -> I32`
    - `auto RowFirstLine(I32 row) const -> I32`, `auto RowLastLine(I32 row) const -> I32`, `auto CellCount(I32 row) const -> I32`
    - `auto RowsEndLine() const -> I32` (line after the last row's last line)
    - `auto Row(const Buffer &buffer, I32 row) -> const CsvIndexRow &`
    - `auto Cell(const Buffer &buffer, I32 row, I32 col) -> std::string` (`""` past the row's end)
    - `auto CellRange(const Buffer &buffer, I32 row, I32 col) -> std::optional<BufferRange>` (`nullopt` past the row's end)
    - `auto RowRange(const Buffer &buffer, I32 row) const -> BufferRange` (the row's text, without the line break after it)

- [ ] **Step 1: Write the failing tests** — append to `tests/test_csv.cpp` (add `#include "TextEngine/CsvIndex.hpp"` and `#include <random>`):

```cpp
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
```

- [ ] **Step 2: Run to verify failure**

Run: `cmake --build build --target unit_tests 2>&1 | grep -E "error" | head -3`
Expected: `TextEngine/CsvIndex.hpp: No such file or directory`.

- [ ] **Step 3: Implement** — `src/TextEngine/CsvIndex.hpp`:

```cpp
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
```

`src/TextEngine/CsvIndex.cpp`:

```cpp
#include "CsvIndex.hpp"
#include <algorithm>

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
  bool open = this->last_open;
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
// columns in characters.
static auto _OffsetToCurs(std::string_view text, I32 first_line, U32 offset) -> BufferCurs
{
  BufferCurs at = {first_line, 0};
  for (U32 i = 0; i < offset; i++) {
    if (text[i] == '\n') {
      at.line++;
      at.column = 0;
    } else if (((unsigned char)text[i] & 0xC0) != 0x80) {
      at.column++;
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
```

Register `CsvIndex.cpp` in `_amalgam.cpp` (after `Csv.cpp`) and in `unit_tests` (after `src/TextEngine/Csv.cpp`).

- [ ] **Step 4: Run tests**

Run: `cmake --build build --target unit_tests && ./build/RelWithDebInfo/unit_tests --test=csv_index`
Expected: all three `test_csv_index_*` PASS. If `test_csv_index_incremental_matches_full` fails, print `step`, the buffer text and both indexes before the failing assert to find the case; the full-scan path (`!synced`) must never be wrong, so a failure is in the prefix/suffix/resync logic.

- [ ] **Step 5: Commit**

```bash
git add src/TextEngine/CsvIndex.hpp src/TextEngine/CsvIndex.cpp src/TextEngine/_amalgam.cpp CMakeLists.txt tests/test_csv.cpp
git commit -m "csv: an index of a buffer's rows, re-synced from its edits

Co-Authored-By: Claude Opus 5.5 <noreply@anthropic.com>"
```

### Task 4: Virtualized read-only `TableView`

**Files:**
- Rewrite: `src/TextEngine/TableView.hpp`, `src/TextEngine/TableView.cpp`
- Modify: `src/TextEngine/Editor.cpp` (`Editor::Event` start; remove table code in the mouse-motion and wheel cases near lines 1297–1312; `DrawContent`; `ToggleTableView`; `.tsv` next to `.csv` near line 642)
- Modify: `src/Structures/StringTable.hpp/.cpp` (remove `ParseCsv`)
- Modify: `src/Redactor/SqliteView.cpp` (quote with `CsvQuote`, lines ~354–380)
- Modify: `tests/test_basics_and_structures.cpp` (drop the `ParseCsv` part of `test_structures_and_fold_detection` and the `StringTable.hpp` include; rewrite `test_table_view_measures_with_the_render_font`)
- Create: `tests/test_table_view.cpp`; add it to `unit_tests` in `CMakeLists.txt`

**Interfaces:**
- Consumes: `CsvIndex` (Task 3), `CsvDetectDelimiter` (Task 2).
- Produces (`TableView.hpp`):
  - `struct TableHit { enum class Kind { NONE, CORNER, CELL, COLUMN, ROW, COLUMN_BORDER, HIDDEN_MARKER }; Kind kind = Kind::NONE; I32 row = -1; I32 col = -1; };`
  - `struct TableView` with public members `CsvIndex index; Vector2f scroll; Rect viewport; F32 row_h; F32 gutter_w; std::vector<F32> col_w; std::vector<F32> col_x;` and constants `PAD = 6`, `PAD_Y = 4`, `MIN_COL_W = 40`, `MAX_AUTO_W = 400`, `BORDER_GRAB = 4`
  - `auto Open(Editor &editor, ResourcePack &res) -> void`
  - `auto Draw(Editor &editor, Rect viewport, GfxBuilder &gfx, ResourcePack &res) -> void`
  - `auto Event(Editor &editor, SDL_Event &event, ResourcePack &res) -> bool`
  - `auto HitTest(Vector2f point) const -> TableHit`
  - `auto CellRect(I32 row, I32 col) const -> Rect` (screen rect, valid after `Draw`)
  - `auto FirstDataRow() const -> I32` (0 until Task 7 adds the header)
  - `auto ColWidth(I32 col) const -> F32` (Task 7 adds hidden/manual widths)

- [ ] **Step 1: Write the failing tests** — create `tests/test_table_view.cpp`:

```cpp
#include "test_common.hpp"
#include "TextEngine/Editor.hpp"
#include "TextEngine/TableView.hpp"
#include "Ext/ExtensionRegistry.hpp"
#include "Ext/HighlightScopes.hpp"
#include "Gfx/ResourcePack.hpp"
#include "LSP/LspService.hpp"
#include <cassert>
#include <string>

// An editor showing `text` as a table in an 800x600 pane, with no fonts
// loaded (text measures 8 px per byte, 16 px high).
struct TableFixture
{
  LspService lsp{std::vector<LspLaunch>{}};
  HighlightScopes hl;
  ResourcePack res;
  ExtensionRegistry registry;
  Editor ed{lsp, hl, res, registry};
  GfxBuffer gfx_buf = {};

  explicit TableFixture(std::string_view text)
  {
    ed.buffer.Insert({0, 0}, text);
    ed.is_table = true;
    ed.is_focused = true;
    ed.rect = {0, 0, 800, 600};
    ed.ToggleTableView(res);
    Draw();
  }
  TableView &tv() { return *ed.table_view; }
  void Draw()
  {
    GfxBuilder gfx = GfxBuilder::Begin(&gfx_buf);
    tv().Draw(ed, ed.rect, gfx, res);
  }
  std::string Text() { return ed.buffer.GetRange(ed.buffer.GetWholeRange()); }
  void Key(SDL_Keycode key, SDL_Keymod mod = 0)
  {
    SDL_Event e{};
    e.type = SDL_EVENT_KEY_DOWN;
    e.key.key = key;
    e.key.mod = mod;
    ed.Event(e, res);
    Draw();
  }
  void Type(const char *text)
  {
    SDL_Event e{};
    e.type = SDL_EVENT_TEXT_INPUT;
    e.text.text = text;
    ed.Event(e, res);
    Draw();
  }
  void Mouse(Uint32 type, Uint8 button, Vector2f at, Uint8 clicks = 1, SDL_Keymod mod = 0)
  {
    SDL_Event e{};
    e.type = type;
    if (type == SDL_EVENT_MOUSE_MOTION) {
      e.motion.x = at.x;
      e.motion.y = at.y;
      e.motion.state = button ? SDL_BUTTON_MASK(button) : 0;
    } else {
      e.button.button = button;
      e.button.x = at.x;
      e.button.y = at.y;
      e.button.clicks = clicks;
    }
    SDL_SetModState(mod);
    ed.Event(e, res);
    SDL_SetModState(SDL_KMOD_NONE);
    Draw();
  }
  void Click(Vector2f at, SDL_Keymod mod = 0, Uint8 clicks = 1)
  {
    Mouse(SDL_EVENT_MOUSE_BUTTON_DOWN, SDL_BUTTON_LEFT, at, clicks, mod);
    Mouse(SDL_EVENT_MOUSE_BUTTON_UP, SDL_BUTTON_LEFT, at, clicks, mod);
  }
  Vector2f CellCenter(I32 row, I32 col)
  {
    Rect r = tv().CellRect(row, col);
    return {r.x + r.w / 2, r.y + r.h / 2};
  }
};

void test_table_view_reads_csv()
{
  TableFixture f("name,note\nann,\"a, b\"\nbob,\"two\nlines\"\n");
  assert(f.tv().index.RowCount() == 3);
  assert(f.tv().index.ColCount() == 2);
  assert(f.tv().index.Cell(f.ed.buffer, 1, 1) == "a, b");
  // The view follows edits made to the text.
  f.ed.buffer.Insert({0, 0}, "x,y\n");
  f.Draw();
  assert(f.tv().index.RowCount() == 4);
}
REGISTER_TEST(test_table_view_reads_csv);

void test_table_view_hit_test()
{
  TableFixture f("a,b\n1,2\n3,4\n");
  TableView &tv = f.tv();
  Rect cell = tv.CellRect(1, 1);
  assert(cell.x >= f.ed.rect.x + tv.gutter_w && cell.y >= f.ed.rect.y + tv.row_h);
  TableHit hit = tv.HitTest(f.CellCenter(1, 1));
  assert(hit.kind == TableHit::Kind::CELL && hit.row == 1 && hit.col == 1);
  hit = tv.HitTest({f.ed.rect.x + 2, cell.y + 2});
  assert(hit.kind == TableHit::Kind::ROW && hit.row == 1);
  hit = tv.HitTest({cell.x + 2, f.ed.rect.y + 2});
  assert(hit.kind == TableHit::Kind::COLUMN && hit.col == 1);
  hit = tv.HitTest({cell.x + cell.w, f.ed.rect.y + tv.row_h * 0.75f});
  assert(hit.kind == TableHit::Kind::COLUMN_BORDER && hit.col == 1);
  hit = tv.HitTest({f.ed.rect.x + 2, f.ed.rect.y + 2});
  assert(hit.kind == TableHit::Kind::CORNER);
  hit = tv.HitTest({f.ed.rect.x + 700, f.ed.rect.y + 500});
  assert(hit.kind == TableHit::Kind::NONE);
}
REGISTER_TEST(test_table_view_hit_test);

void test_table_view_scrolls_within_the_table()
{
  std::string text;
  for (int i = 0; i < 1000; i++) text += std::to_string(i) + ",x\n";
  TableFixture f(text);
  SDL_Event wheel{};
  wheel.type = SDL_EVENT_MOUSE_WHEEL;
  wheel.wheel.y = -5;  // down
  wheel.wheel.mouse_x = 100;
  wheel.wheel.mouse_y = 100;
  f.ed.Event(wheel, f.res);
  f.Draw();
  assert(f.tv().scroll.y > 0);
  f.tv().scroll.y = 1e9f;  // far past the end: pulled back
  f.Draw();
  F32 max_y = 1000 * f.tv().row_h - (f.ed.rect.h - f.tv().row_h);
  assert(f.tv().scroll.y <= max_y + 0.5f && f.tv().scroll.y >= max_y - 0.5f);
  wheel.wheel.y = 1000;
  f.ed.Event(wheel, f.res);
  f.Draw();
  assert(f.tv().scroll.y == 0);
}
REGISTER_TEST(test_table_view_scrolls_within_the_table);
```

Add `tests/test_table_view.cpp` to `unit_tests` in `CMakeLists.txt` after `tests/test_csv.cpp`.

- [ ] **Step 2: Run to verify failure**

Run: `cmake --build build --target unit_tests 2>&1 | grep -E "error" | head -3`
Expected: errors such as `'struct TableView' has no member named 'index'` / `CellRect`.

- [ ] **Step 3: Rewrite `TableView.hpp`**

```cpp
#pragma once

#include "Basics/Math.hpp"
#include "Gfx/Graphics.hpp"
#include "TextEngine/CsvIndex.hpp"
#include <SDL3/SDL.h>
#include <string>
#include <vector>

struct Editor;
struct ResourcePack;

// What a point in the table view is over.
struct TableHit
{
  enum class Kind { NONE, CORNER, CELL, COLUMN, ROW, COLUMN_BORDER, HIDDEN_MARKER };
  Kind kind = Kind::NONE;
  I32 row = -1;  // CELL, ROW: the file's row
  I32 col = -1;  // CELL, COLUMN, COLUMN_BORDER: the column; HIDDEN_MARKER: the first hidden one
};

// A CSV buffer shown as a table. The buffer stays the document: the view
// reads it through `index` and draws only the rows on screen.
struct TableView
{
  static constexpr F32 PAD = 6;            // text inset, left and right
  static constexpr F32 PAD_Y = 4;          // text inset, top and bottom
  static constexpr F32 MIN_COL_W = 40;
  static constexpr F32 MAX_AUTO_W = 400;   // measured widths stop here; resizing doesn't
  static constexpr F32 BORDER_GRAB = 4;    // px either side of a column border

  CsvIndex index;
  Vector2f scroll = {};        // pixels scrolled into the cells, never negative
  Rect viewport = {};          // the editor's rect at the last Draw
  F32 row_h = 24;
  F32 gutter_w = 40;           // the row-number column
  std::vector<F32> col_w;      // measured widths, grow only
  std::vector<F32> col_x;      // left edge of each column in the cells, plus the end
  std::vector<bool> row_measured;
  bool panning = false;

  // Reads the editor's buffer: delimiter, index, first column widths.
  auto Open(Editor &editor, ResourcePack &res) -> void;
  auto Draw(Editor &editor, Rect viewport, GfxBuilder &gfx, ResourcePack &res) -> void;
  // Input while the editor shows the table; true if it was used.
  auto Event(Editor &editor, SDL_Event &event, ResourcePack &res) -> bool;
  auto HitTest(Vector2f point) const -> TableHit;
  // Where a cell is on screen (as of the last Draw).
  auto CellRect(I32 row, I32 col) const -> Rect;

  auto FirstDataRow() const -> I32 { return 0; }
  auto ColWidth(I32 col) const -> F32;

private:
  auto Measure(Editor &editor, ResourcePack &res, I32 row) -> void;
  auto Layout() -> void;
  auto ColAt(F32 x) const -> I32;  // x within the cells, scrolled; -1 past the last column
  auto CellsOrigin() const -> Vector2f { return {this->viewport.x + this->gutter_w, this->viewport.y + this->row_h}; }
};
```

- [ ] **Step 4: Rewrite `TableView.cpp`**

```cpp
#include "TableView.hpp"
#include "TextEngine/Editor.hpp"
#include "TextEngine/TextEngine.hpp"
#include "Gfx/ResourcePack.hpp"
#include "UI/Theme.hpp"
#include <algorithm>
#include <cmath>

// A cell's text as one line: what's after a line break shows as "...".
static auto _OneLine(const std::string &value) -> std::string
{
  size_t nl = value.find('\n');
  return nl == std::string::npos ? value : value.substr(0, nl) + " ...";
}

auto TableView::ColWidth(I32 col) const -> F32
{
  return col >= 0 && col < (I32)this->col_w.size() ? this->col_w[col] : MIN_COL_W;
}

auto TableView::Open(Editor &editor, ResourcePack &res) -> void
{
  std::string sample;
  for (I32 l = 0; l < (I32)editor.buffer.lines.size() && sample.size() < 65536; l++) {
    sample += editor.buffer.lines[l].data;
    sample += '\n';
  }
  this->index.delimiter = CsvDetectDelimiter(sample, editor.file_target.filename);
  this->index.Sync(editor.buffer);

  // Widths from a sample: the first 100 rows and 100 spread over the rest.
  I32 rows = this->index.RowCount();
  for (I32 r = 0; r < std::min(rows, 100); r++) this->Measure(editor, res, r);
  if (rows > 100) {
    for (I32 i = 0; i < 100; i++) this->Measure(editor, res, 100 + (I32)((I64)(rows - 100) * i / 100));
  }
}

// Widens columns to fit a row's cells, once per row. Measured with the render
// font: Draw draws with it, and the layout phase's base size differs (522f43d).
auto TableView::Measure(Editor &editor, ResourcePack &res, I32 row) -> void
{
  if (row < 0 || row >= this->index.RowCount()) return;
  if ((I32)this->row_measured.size() < this->index.RowCount()) this->row_measured.resize(this->index.RowCount(), false);
  if (this->row_measured[row]) return;
  this->row_measured[row] = true;
  ScopedFontPhase render_phase(res, FontPhase::RENDER);
  const CsvIndexRow &r = this->index.Row(editor.buffer, row);
  if ((I32)this->col_w.size() < this->index.ColCount()) this->col_w.resize(this->index.ColCount(), MIN_COL_W);
  for (I32 c = 0; c < (I32)r.parsed.cells.size(); c++) {
    F32 w = GetTextSize(res, "font.ui", _OneLine(r.parsed.cells[c].value)).x + PAD * 2;
    this->col_w[c] = std::max(this->col_w[c], std::min(w, MAX_AUTO_W));
  }
}

auto TableView::Layout() -> void
{
  I32 cols = this->index.ColCount();
  if ((I32)this->col_w.size() < cols) this->col_w.resize(cols, MIN_COL_W);
  this->col_x.assign(cols + 1, 0);
  for (I32 c = 0; c < cols; c++) this->col_x[c + 1] = this->col_x[c] + this->ColWidth(c);
}

auto TableView::ColAt(F32 x) const -> I32
{
  if (x < 0 || this->col_x.size() < 2 || x >= this->col_x.back()) return -1;
  I32 c = (I32)(std::upper_bound(this->col_x.begin(), this->col_x.end(), x) - this->col_x.begin()) - 1;
  // Hidden columns are 0 wide: the visible one starting here is the last with this x.
  while (c + 1 < (I32)this->col_x.size() - 1 && this->col_x[c + 1] == this->col_x[c]) c++;
  return c;
}

auto TableView::CellRect(I32 row, I32 col) const -> Rect
{
  Vector2f o = this->CellsOrigin();
  F32 x = col < (I32)this->col_x.size() ? this->col_x[col] : 0;
  return {o.x + x - this->scroll.x, o.y + (row - this->FirstDataRow()) * this->row_h - this->scroll.y,
          this->ColWidth(col), this->row_h};
}

auto TableView::HitTest(Vector2f p) const -> TableHit
{
  const Rect &v = this->viewport;
  if (p.x < v.x || p.y < v.y || p.x >= v.x + v.w || p.y >= v.y + v.h) return {};
  Vector2f o = this->CellsOrigin();
  F32 cx = p.x - o.x + this->scroll.x;
  if (p.y < o.y) {
    if (p.x < o.x) return {.kind = TableHit::Kind::CORNER};
    for (I32 c = 0; c + 1 < (I32)this->col_x.size(); c++) {
      if (this->ColWidth(c) > 0 && std::fabs(cx - this->col_x[c + 1]) <= BORDER_GRAB) {
        return {.kind = TableHit::Kind::COLUMN_BORDER, .col = c};
      }
    }
    I32 col = this->ColAt(cx);
    return col < 0 ? TableHit{} : TableHit{.kind = TableHit::Kind::COLUMN, .col = col};
  }
  I32 row = this->FirstDataRow() + (I32)std::floor((p.y - o.y + this->scroll.y) / this->row_h);
  if (row >= this->index.RowCount()) return {};
  if (p.x < o.x) return {.kind = TableHit::Kind::ROW, .row = row};
  I32 col = this->ColAt(cx);
  return col < 0 ? TableHit{} : TableHit{.kind = TableHit::Kind::CELL, .row = row, .col = col};
}

auto TableView::Draw(Editor &editor, Rect view, GfxBuilder &gfx, ResourcePack &res) -> void
{
  this->index.Sync(editor.buffer);
  if ((I32)this->row_measured.size() != this->index.RowCount()) this->row_measured.assign(this->index.RowCount(), false);
  this->viewport = view;
  {
    ScopedFontPhase render_phase(res, FontPhase::RENDER);
    this->row_h = GetTextSize(res, "font.ui", "Ag").y + PAD_Y * 2;
    std::string digits(std::to_string(std::max(this->index.RowCount(), 1)).size(), '9');
    this->gutter_w = GetTextSize(res, "font.ui", digits).x + PAD * 2;
  }

  I32 first_data = this->FirstDataRow();
  I32 data_rows = std::max(this->index.RowCount() - first_data, 0);
  Vector2f o = this->CellsOrigin();
  F32 cells_w = view.x + view.w - o.x, cells_h = view.y + view.h - o.y;
  I32 first = first_data + (I32)std::floor(this->scroll.y / this->row_h);
  I32 last = std::min(this->index.RowCount() - 1, first + (I32)std::ceil(cells_h / this->row_h));
  for (I32 r = first; r <= last; r++) this->Measure(editor, res, r);
  this->Layout();

  // Keep the table on screen: no scrolling past its edges.
  F32 content_w = this->col_x.empty() ? 0 : this->col_x.back();
  this->scroll.x = std::clamp(this->scroll.x, 0.0f, std::max(0.0f, content_w - cells_w));
  this->scroll.y = std::clamp(this->scroll.y, 0.0f, std::max(0.0f, data_rows * this->row_h - cells_h));
  first = first_data + (I32)std::floor(this->scroll.y / this->row_h);
  last = std::min(this->index.RowCount() - 1, first + (I32)std::ceil(cells_h / this->row_h));

  const Rgba grid = Th(0x555555FF), text = Th(0xEEEEEEFF), dim = Th(0x999999FF), strip = Th(0x2A2A2AFF);
  gfx.BeginClip(view);
  gfx.AddRect(strip, {view.x, view.y, view.w, this->row_h});
  gfx.AddRect(strip, {view.x, view.y, this->gutter_w, view.h});
  gfx.EndClip();

  // Cells and the column strip, one clip per column (clips don't nest).
  for (I32 c = 0; c < this->index.ColCount(); c++) {
    F32 w = this->ColWidth(c);
    if (w <= 0) continue;
    F32 x = o.x + this->col_x[c] - this->scroll.x;
    if (x + w < o.x || x > view.x + view.w) continue;
    F32 clip_x = std::max(x, o.x), clip_r = std::min(x + w, view.x + view.w);
    gfx.BeginClip({clip_x, view.y, clip_r - clip_x, this->row_h});
    gfx.AddRectLine(grid, {x, view.y, w, this->row_h});
    gfx.AddText("font.ui", std::to_string(c + 1), dim, {x + PAD, view.y + PAD_Y, 0, 0});
    gfx.EndClip();
    gfx.BeginClip({clip_x, o.y, clip_r - clip_x, cells_h});
    for (I32 r = first; r <= last; r++) {
      Rect cell = this->CellRect(r, c);
      gfx.AddRectLine(grid, cell);
      if (c < this->index.CellCount(r)) {
        gfx.AddText("font.ui", _OneLine(this->index.Cell(editor.buffer, r, c)), text, {cell.x + PAD, cell.y + PAD_Y, 0, 0});
      } else {
        gfx.AddRect(Th(0x00000040), cell);  // past a short row's end
      }
    }
    gfx.EndClip();
  }

  // Row numbers.
  gfx.BeginClip({view.x, o.y, this->gutter_w, cells_h});
  for (I32 r = first; r <= last; r++) {
    Rect cell = this->CellRect(r, 0);
    gfx.AddText("font.ui", std::to_string(r + 1), dim, {view.x + PAD, cell.y + PAD_Y, 0, 0});
  }
  gfx.EndClip();

  // An unclosed quote swallows the rest of the file into one cell: say where.
  if (this->index.malformed_from_line >= 0) {
    Rect bar = {view.x, view.y + view.h - this->row_h, view.w, this->row_h};
    gfx.BeginClip(view);
    gfx.AddRect(Th(0x7A3B1EFF), bar);
    gfx.AddText("font.ui", "Unclosed quote at line " + std::to_string(this->index.malformed_from_line + 1),
                Th(0xFFFFFFFF), {bar.x + PAD, bar.y + PAD_Y, 0, 0});
    gfx.EndClip();
  }
}

auto TableView::Event(Editor &editor, SDL_Event &event, ResourcePack &/*res*/) -> bool
{
  (void)editor;
  switch (event.type) {
  case SDL_EVENT_MOUSE_WHEEL: {
    F32 wx = event.wheel.x, wy = event.wheel.y;
    if (event.wheel.direction == SDL_MOUSEWHEEL_FLIPPED) { wx = -wx; wy = -wy; }
    if (SDL_GetModState() & SDL_KMOD_SHIFT) std::swap(wx, wy);
    this->scroll.x += wx * this->row_h * 3;
    this->scroll.y -= wy * this->row_h * 3;
    return true;
  }
  case SDL_EVENT_MOUSE_BUTTON_DOWN:
    if (event.button.button == SDL_BUTTON_MIDDLE) {
      this->panning = true;
      return true;
    }
    return false;
  case SDL_EVENT_MOUSE_BUTTON_UP:
    if (event.button.button == SDL_BUTTON_MIDDLE) {
      this->panning = false;
      return true;
    }
    return false;
  case SDL_EVENT_MOUSE_MOTION:
    if (this->panning) {
      this->scroll.x -= event.motion.xrel;
      this->scroll.y -= event.motion.yrel;
      return true;
    }
    return false;
  default:
    return false;
  }
}
```

Note: `GfxBuilder::AddRect`, `AddRectLine`, `AddText`, `BeginClip`, `EndClip` are declared in `src/Gfx/Graphics.hpp:45-50`; `Rgba` and `Th()` in `src/UI/Theme.hpp`. Check the wheel's sign against the text view: the old code passed `{dx, dy}` to `Drag`, which *added* to panning, so wheel up moved content down; the test above fixes the direction (wheel `y < 0` scrolls down).

- [ ] **Step 5: Wire it into `Editor`** (`src/TextEngine/Editor.cpp`)

At the top of `Editor::Event`, after the `merge_view` block and before the vim block:

```cpp
  // The table handles its own input; keys mustn't edit the hidden text.
  if (this->table_view) {
    return this->table_view->Event(*this, event, resources);
  }
```

Delete the now-unreachable table branches: in the `SDL_EVENT_MOUSE_MOTION` case the `if (event.motion.state & SDL_BUTTON_LMASK && this->table_view) { ... Drag ... }` block (~line 1297), and in the `SDL_EVENT_MOUSE_WHEEL` case the `if (this->table_view) { ... Drag({dx, dy}); ... }` block (~line 1305).

In `DrawContent`: `this->table_view->Draw(*this, this->rect, gfx, resources);`

`ToggleTableView`:

```cpp
void Editor::ToggleTableView(ResourcePack &resources)
{
  if (!this->is_table) {
    return;
  }

  if (this->table_view) {
    this->table_view = Box<TableView>();
  } else {
    this->table_view = Box<TableView>::Make();
    this->table_view->Open(*this, resources);
  }
}
```

Near line 642 (`if (ext == ".csv")`): `if (ext == ".csv" || ext == ".tsv") {`.

- [ ] **Step 6: Remove `ParseCsv`; use `CsvQuote` in SQL results**

In `src/Structures/StringTable.hpp` delete the `auto ParseCsv(...)` declaration; in `StringTable.cpp` delete its definition and the now-unused `#include "Basics/Math.hpp"` if nothing else uses it.

In `tests/test_basics_and_structures.cpp`: remove `#include "Structures/StringTable.hpp"`; in `test_structures_and_fold_detection` delete the "1. Test CSV Parsing" block down to (not including) `// 2. Test Fold Detection`. Replace `test_table_view_measures_with_the_render_font`'s body after the `needed`/`layout_measure` lambdas and the `assert(needed(widest) > ...)` line with:

```cpp
  // Opened during the layout phase, as the SQL and Table View buttons do.
  pack.SetFontPhase(FontPhase::LAYOUT);
  LspService lsp(std::vector<LspLaunch>{});
  HighlightScopes hl;
  ExtensionRegistry registry;
  Editor ed(lsp, hl, pack, registry);
  ed.buffer.Insert({0, 0}, "id,email\n1,someone@example.com\n2,x\n");
  ed.is_table = true;
  ed.ToggleTableView(pack);
  assert(pack.font_phase == FontPhase::LAYOUT);              // the caller's phase is put back
  assert(ed.table_view->ColWidth(1) >= needed(widest) - 0.5f); // wide enough for the drawn text
  loader.Destroy();
```

(and drop the old `StringTable table = ParseCsv(...)` line and the panning asserts; scrolling is covered by `test_table_view_scrolls_within_the_table`). Add includes it needs: `"TextEngine/Editor.hpp"`, `"LSP/LspService.hpp"`, `"Ext/HighlightScopes.hpp"`, `"Ext/ExtensionRegistry.hpp"` if not already there.

In `src/Redactor/SqliteView.cpp` (~lines 354–380), add `#include "TextEngine/Csv.hpp"` and replace the header and value quoting:

```cpp
        csv_result += CsvQuote(col_names.back(), ',');
```

```cpp
          csv_result += CsvQuote(val, ',');
```

(deleting the `needs_quotes` block).

- [ ] **Step 7: Run tests**

Run: `cmake --build build && ./build/RelWithDebInfo/unit_tests 2>&1 | grep -aE "table_view|Test Summary|\[ FAIL"`
Expected: the three `test_table_view_*` and `test_table_view_measures_with_the_render_font` PASS; 0 failed.

- [ ] **Step 8: Commit**

```bash
git add -A src/TextEngine src/Structures src/Redactor/SqliteView.cpp tests CMakeLists.txt
git commit -m "table view: read the buffer through CsvIndex, draw only visible rows

Proper CSV parsing (quotes, line breaks in quotes), .tsv, a pinned column
strip and row numbers, wheel and middle-drag scrolling, and the view
follows edits to the text. ParseCsv is gone; SQL results quote with
CsvQuote.

Co-Authored-By: Claude Opus 5.5 <noreply@anthropic.com>"
```

### Task 5: Large-file check, in-app check, PR 1

**Files:**
- Test: `tests/test_csv.cpp`

- [ ] **Step 1: Add the performance test**

```cpp
#include <chrono>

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
  Buffer buf;
  buf.Insert({0, 0}, text);
  CsvIndex index;
  auto t0 = std::chrono::steady_clock::now();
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
```

- [ ] **Step 2: Run it**

Run: `cmake --build build --target unit_tests && ./build/RelWithDebInfo/unit_tests --test=large_file_speed`
Expected: PASS, with the printed times (target: scan ~1 s or less). If `sync_ms` is large, the resync isn't stopping early — debug Task 3's resync condition. Also note how long `buf.Insert` of the 40 MB string takes (time it the same way, print, don't assert); report it in the PR if it dominates, per the spec's Performance section.

- [ ] **Step 3: Full suite and ASan**

Run: `./build/RelWithDebInfo/unit_tests 2>&1 | grep -aE "Test Summary|\[ FAIL"` and `cmake --build build-asan --target unit_tests && build-asan/Debug/unit_tests 2>&1 | grep -aE "Test Summary|\[ FAIL|AddressSanitizer|LeakSanitizer"`
Expected: 0 failed; no sanitizer reports.

- [ ] **Step 4: In-app check** (Xvfb recipe in memory `screenshot-mode-editor-zero-rect`; scratch HOME under `build/`, never `pkill -x redactor`)

Create `build/scratch-table/proj/data.csv` with a quoted comma, a multi-line cell and 50,000 generated rows. Open the folder, open `data.csv`, press "Table View", screenshot: quoted values show whole, the multi-line cell shows its first line + " ...", the column strip shows 1..N, row numbers on the left. Wheel-scroll far down and screenshot. Type in the text view, toggle the table again, and confirm the change shows.

- [ ] **Step 5: Commit the test and open PR 1**

```bash
git add tests/test_csv.cpp
git commit -m "csv: time the index on a 1M-row file

Co-Authored-By: Claude Opus 5.5 <noreply@anthropic.com>"
git push -u origin feature/csv-table-view
gh pr create --base main --title "table view 1/4: proper CSV parsing, fast read-only view" --body "<Problem / Change / Testing, as in #226 and #232; end with the Claude Code line>"
```

(Push and PR only when the user asks or at end of day — memory `commit-push-issue-workflow`.)

---

## PR 2: Selection, header, hiding, resizing, settings

Branch `feature/csv-table-view-2` from `feature/csv-table-view`.

### Task 6: Selection, keyboard navigation, copy

**Files:**
- Modify: `src/TextEngine/TableView.hpp/.cpp`, `src/TextEngine/Editor.cpp` (`ToggleTableView` turning off)
- Test: `tests/test_table_view.cpp`

**Interfaces:**
- Produces (`TableView`):
  - `enum class SelMode { CELLS, ROWS, COLUMNS }; SelMode sel_mode = SelMode::CELLS;`
  - `I32 active_row = 0, active_col = 0, anchor_row = 0, anchor_col = 0;`
  - `struct Sel { I32 row0, col0, row1, col1; };` (inclusive) and `auto Selection() const -> Sel`
  - `auto Select(I32 row, I32 col, bool extend) -> void`, `auto SelectRows(I32 row, bool extend) -> void`, `auto SelectColumns(I32 col, bool extend) -> void`, `auto SelectAll() -> void`
  - `auto MoveActive(I32 drow, I32 dcol, bool extend) -> void` (skips hidden columns; clamps)
  - `auto EnsureVisible(I32 row, I32 col) -> void`
  - `auto CopyText(Editor &editor) -> std::string`
  - `auto ActiveCellCursor(Editor &editor) -> BufferCurs`
  - `auto IsHidden(I32 col) const -> bool` (false until Task 7)
  - `enum class Drag { NONE, PAN, SELECT, RESIZE, MOVE_ROWS }; Drag drag = Drag::NONE;` replacing `bool panning`

- [ ] **Step 1: Write the failing tests** (append to `tests/test_table_view.cpp`):

```cpp
void test_table_selection_mouse_and_keys()
{
  TableFixture f("a,b,c\n1,2,3\n4,5,6\n7,8,9\n");
  TableView &tv = f.tv();
  f.Click(f.CellCenter(1, 1));
  assert(tv.active_row == 1 && tv.active_col == 1 && tv.sel_mode == TableView::SelMode::CELLS);
  f.Click(f.CellCenter(2, 2), SDL_KMOD_SHIFT);
  TableView::Sel s = tv.Selection();
  assert(s.row0 == 1 && s.col0 == 1 && s.row1 == 2 && s.col1 == 2);

  f.Key(SDLK_DOWN);
  assert(tv.active_row == 3 && tv.active_col == 2);
  s = tv.Selection();
  assert(s.row0 == 3 && s.row1 == 3);                // moving collapses the selection
  f.Key(SDLK_DOWN);
  assert(tv.active_row == 3);                         // stays on the last row
  f.Key(SDLK_LEFT, SDL_KMOD_SHIFT);
  s = tv.Selection();
  assert(s.col0 == 1 && s.col1 == 2);
  f.Key(SDLK_TAB);
  assert(tv.active_col == 2);
  f.Key(SDLK_TAB, SDL_KMOD_SHIFT);
  assert(tv.active_col == 1);
  f.Key(SDLK_HOME, SDL_KMOD_CTRL);
  assert(tv.active_row == 0 && tv.active_col == 0);

  // Rows and columns from the strips.
  f.Click({f.ed.rect.x + 2, f.CellCenter(2, 0).y});
  assert(tv.sel_mode == TableView::SelMode::ROWS);
  s = tv.Selection();
  assert(s.row0 == 2 && s.row1 == 2 && s.col0 == 0 && s.col1 == 2);
  f.Click({f.CellCenter(0, 1).x, f.ed.rect.y + 2});
  assert(tv.sel_mode == TableView::SelMode::COLUMNS);
  s = tv.Selection();
  assert(s.col0 == 1 && s.col1 == 1 && s.row0 == 0 && s.row1 == 3);

  // Dragging across cells selects a block.
  f.Mouse(SDL_EVENT_MOUSE_BUTTON_DOWN, SDL_BUTTON_LEFT, f.CellCenter(0, 0));
  f.Mouse(SDL_EVENT_MOUSE_MOTION, SDL_BUTTON_LEFT, f.CellCenter(2, 1));
  f.Mouse(SDL_EVENT_MOUSE_BUTTON_UP, SDL_BUTTON_LEFT, f.CellCenter(2, 1));
  s = tv.Selection();
  assert(s.row0 == 0 && s.col0 == 0 && s.row1 == 2 && s.col1 == 1);

  f.Key(SDLK_A, SDL_KMOD_CTRL);
  s = tv.Selection();
  assert(s.row0 == 0 && s.col0 == 0 && s.row1 == 3 && s.col1 == 2);
}
REGISTER_TEST(test_table_selection_mouse_and_keys);

void test_table_copy()
{
  TableFixture f("a,b,c\n1,\"x\ty\",3\n4,5,6\n");
  TableView &tv = f.tv();
  tv.Select(1, 0, false);
  tv.Select(2, 1, true);
  assert(tv.CopyText(f.ed) == "1\t\"x\ty\"\n4\t5");
  tv.SelectRows(2, false);
  assert(tv.CopyText(f.ed) == "4\t5\t6");
  tv.SelectColumns(2, false);
  assert(tv.CopyText(f.ed) == "c\n3\n6");
}
REGISTER_TEST(test_table_copy);

void test_table_toggle_off_puts_cursor_on_active_cell()
{
  TableFixture f("a,b\n1,\xC3\xA9x\n");
  f.tv().Select(1, 1, false);
  f.ed.ToggleTableView(f.res);
  assert(!f.ed.table_view);
  assert(f.ed.cursor_a.line == 1 && f.ed.cursor_a.column == 2);
}
REGISTER_TEST(test_table_toggle_off_puts_cursor_on_active_cell);
```

Note: `test_table_hidden_columns_skipped` (Review Focus 5) is added in Task 7, which introduces hiding.

- [ ] **Step 2: Run to verify failure**

Run: `cmake --build build --target unit_tests 2>&1 | grep -E "error" | head -3`
Expected: `'struct TableView' has no member named 'active_row'`.

- [ ] **Step 3: Implement selection and copy** — add to `TableView.hpp` (public):

```cpp
  enum class SelMode { CELLS, ROWS, COLUMNS };
  enum class Drag { NONE, PAN, SELECT, RESIZE, MOVE_ROWS };
  struct Sel { I32 row0, col0, row1, col1; };  // inclusive

  SelMode sel_mode = SelMode::CELLS;
  I32 active_row = 0, active_col = 0;  // where keys act; one end of the selection
  I32 anchor_row = 0, anchor_col = 0;  // the other end
  Drag drag = Drag::NONE;

  auto Selection() const -> Sel;
  auto Select(I32 row, I32 col, bool extend) -> void;
  auto SelectRows(I32 row, bool extend) -> void;
  auto SelectColumns(I32 col, bool extend) -> void;
  auto SelectAll() -> void;
  auto MoveActive(I32 drow, I32 dcol, bool extend) -> void;
  auto EnsureVisible(I32 row, I32 col) -> void;
  auto CopyText(Editor &editor) -> std::string;
  // The text position of the active cell, for switching back to the text.
  auto ActiveCellCursor(Editor &editor) -> BufferCurs;
  auto IsHidden(I32 /*col*/) const -> bool { return false; }
  auto LastRow() const -> I32 { return std::max(this->index.RowCount() - 1, 0); }
  auto LastCol() const -> I32 { return std::max(this->index.ColCount() - 1, 0); }
```

Remove `bool panning`. In `TableView.cpp`:

```cpp
auto TableView::Selection() const -> Sel
{
  Sel s = {std::min(this->active_row, this->anchor_row), std::min(this->active_col, this->anchor_col),
           std::max(this->active_row, this->anchor_row), std::max(this->active_col, this->anchor_col)};
  if (this->sel_mode == SelMode::ROWS) { s.col0 = 0; s.col1 = this->LastCol(); }
  if (this->sel_mode == SelMode::COLUMNS) { s.row0 = 0; s.row1 = this->LastRow(); }
  return s;
}

auto TableView::Select(I32 row, I32 col, bool extend) -> void
{
  this->active_row = std::clamp(row, this->FirstDataRow(), this->LastRow());
  this->active_col = std::clamp(col, 0, this->LastCol());
  if (!extend || this->sel_mode != SelMode::CELLS) {
    this->anchor_row = this->active_row;
    this->anchor_col = this->active_col;
  }
  this->sel_mode = SelMode::CELLS;
}

auto TableView::SelectRows(I32 row, bool extend) -> void
{
  this->active_row = std::clamp(row, this->FirstDataRow(), this->LastRow());
  if (!extend || this->sel_mode != SelMode::ROWS) this->anchor_row = this->active_row;
  this->sel_mode = SelMode::ROWS;
}

auto TableView::SelectColumns(I32 col, bool extend) -> void
{
  this->active_col = std::clamp(col, 0, this->LastCol());
  if (!extend || this->sel_mode != SelMode::COLUMNS) this->anchor_col = this->active_col;
  this->sel_mode = SelMode::COLUMNS;
}

auto TableView::SelectAll() -> void
{
  this->sel_mode = SelMode::CELLS;
  this->anchor_row = this->FirstDataRow();
  this->anchor_col = 0;
  this->active_row = this->LastRow();
  this->active_col = this->LastCol();
}

auto TableView::MoveActive(I32 drow, I32 dcol, bool extend) -> void
{
  I32 col = this->active_col;
  for (I32 step = dcol > 0 ? 1 : -1, left = std::abs(dcol); left > 0;) {
    I32 next = col + step;
    while (next >= 0 && next <= this->LastCol() && this->IsHidden(next)) next += step;
    if (next < 0 || next > this->LastCol()) break;
    col = next;
    left--;
  }
  if (extend) {
    SelMode mode = this->sel_mode;
    this->active_row = std::clamp(this->active_row + drow, this->FirstDataRow(), this->LastRow());
    this->active_col = col;
    this->sel_mode = mode;
  } else {
    this->Select(this->active_row + drow, col, false);
  }
  this->EnsureVisible(this->active_row, this->active_col);
}

auto TableView::EnsureVisible(I32 row, I32 col) -> void
{
  Vector2f o = this->CellsOrigin();
  F32 cells_w = this->viewport.x + this->viewport.w - o.x, cells_h = this->viewport.y + this->viewport.h - o.y;
  F32 y = (row - this->FirstDataRow()) * this->row_h;
  if (y < this->scroll.y) this->scroll.y = y;
  if (y + this->row_h > this->scroll.y + cells_h) this->scroll.y = y + this->row_h - cells_h;
  if (col < (I32)this->col_x.size() - 1) {
    F32 x = this->col_x[col], w = this->ColWidth(col);
    if (x < this->scroll.x) this->scroll.x = x;
    if (x + w > this->scroll.x + cells_w) this->scroll.x = x + w - cells_w;
  }
}

auto TableView::CopyText(Editor &editor) -> std::string
{
  this->index.Sync(editor.buffer);
  Sel s = this->Selection();
  std::string out;
  for (I32 r = s.row0; r <= s.row1 && r < this->index.RowCount(); r++) {
    if (r > s.row0) out += '\n';
    bool first = true;
    for (I32 c = s.col0; c <= s.col1; c++) {
      if (this->IsHidden(c)) continue;
      if (!first) out += '\t';
      first = false;
      out += CsvQuote(this->index.Cell(editor.buffer, r, c), '\t');
    }
  }
  return out;
}

auto TableView::ActiveCellCursor(Editor &editor) -> BufferCurs
{
  this->index.Sync(editor.buffer);
  if (this->index.RowCount() == 0) return {0, 0};
  I32 row = std::min(this->active_row, this->LastRow());
  if (auto range = this->index.CellRange(editor.buffer, row, this->active_col)) return range->from;
  BufferRange whole = this->index.RowRange(editor.buffer, row);
  return whole.to;
}
```

- [ ] **Step 4: Keys and mouse** — replace `TableView::Event` with:

```cpp
auto TableView::Event(Editor &editor, SDL_Event &event, ResourcePack &/*res*/) -> bool
{
  this->index.Sync(editor.buffer);
  switch (event.type) {
  case SDL_EVENT_MOUSE_WHEEL: {
    F32 wx = event.wheel.x, wy = event.wheel.y;
    if (event.wheel.direction == SDL_MOUSEWHEEL_FLIPPED) { wx = -wx; wy = -wy; }
    if (SDL_GetModState() & SDL_KMOD_SHIFT) std::swap(wx, wy);
    this->scroll.x += wx * this->row_h * 3;
    this->scroll.y -= wy * this->row_h * 3;
    return true;
  }
  case SDL_EVENT_MOUSE_BUTTON_DOWN: {
    Vector2f at = {event.button.x, event.button.y};
    if (event.button.button == SDL_BUTTON_MIDDLE) {
      this->drag = Drag::PAN;
      return true;
    }
    TableHit hit = this->HitTest(at);
    bool shift = SDL_GetModState() & SDL_KMOD_SHIFT;
    if (event.button.button == SDL_BUTTON_RIGHT) {
      // The menu acts on the selection: a click outside it selects what was clicked.
      Sel s = this->Selection();
      bool inside = hit.kind == TableHit::Kind::CELL && hit.row >= s.row0 && hit.row <= s.row1 && hit.col >= s.col0 && hit.col <= s.col1;
      if (!inside && hit.kind == TableHit::Kind::CELL) this->Select(hit.row, hit.col, false);
      if (hit.kind == TableHit::Kind::ROW && !(this->sel_mode == SelMode::ROWS && hit.row >= s.row0 && hit.row <= s.row1)) this->SelectRows(hit.row, false);
      if (hit.kind == TableHit::Kind::COLUMN && !(this->sel_mode == SelMode::COLUMNS && hit.col >= s.col0 && hit.col <= s.col1)) this->SelectColumns(hit.col, false);
      return false;  // the window opens the menu
    }
    if (event.button.button != SDL_BUTTON_LEFT) return false;
    switch (hit.kind) {
    case TableHit::Kind::CELL: this->Select(hit.row, hit.col, shift); this->drag = Drag::SELECT; break;
    case TableHit::Kind::ROW: this->SelectRows(hit.row, shift); this->drag = Drag::SELECT; break;
    case TableHit::Kind::COLUMN: this->SelectColumns(hit.col, shift); this->drag = Drag::SELECT; break;
    case TableHit::Kind::CORNER: this->SelectAll(); break;
    default: break;
    }
    return hit.kind != TableHit::Kind::NONE;
  }
  case SDL_EVENT_MOUSE_BUTTON_UP:
    if (this->drag != Drag::NONE) {
      this->drag = Drag::NONE;
      return true;
    }
    return false;
  case SDL_EVENT_MOUSE_MOTION: {
    if (this->drag == Drag::PAN) {
      this->scroll.x -= event.motion.xrel;
      this->scroll.y -= event.motion.yrel;
      return true;
    }
    if (this->drag == Drag::SELECT) {
      TableHit hit = this->HitTest({event.motion.x, event.motion.y});
      if (this->sel_mode == SelMode::CELLS && hit.kind == TableHit::Kind::CELL) this->Select(hit.row, hit.col, true);
      if (this->sel_mode == SelMode::ROWS && (hit.kind == TableHit::Kind::ROW || hit.kind == TableHit::Kind::CELL)) this->SelectRows(hit.row, true);
      if (this->sel_mode == SelMode::COLUMNS && (hit.kind == TableHit::Kind::COLUMN || hit.kind == TableHit::Kind::CELL)) this->SelectColumns(hit.col, true);
      return true;
    }
    return false;
  }
  case SDL_EVENT_KEY_DOWN: {
    if (!editor.is_focused) return false;
    bool shift = event.key.mod & SDL_KMOD_SHIFT, ctrl = event.key.mod & (SDL_KMOD_CTRL | SDL_KMOD_GUI);
    I32 page = std::max(1, (I32)((this->viewport.h - this->row_h) / this->row_h) - 1);
    switch (event.key.key) {
    case SDLK_UP: this->MoveActive(-1, 0, shift); return true;
    case SDLK_DOWN: this->MoveActive(1, 0, shift); return true;
    case SDLK_LEFT: this->MoveActive(0, -1, shift); return true;
    case SDLK_RIGHT: this->MoveActive(0, 1, shift); return true;
    case SDLK_TAB: this->MoveActive(0, shift ? -1 : 1, false); return true;
    case SDLK_PAGEUP: this->MoveActive(-page, 0, shift); return true;
    case SDLK_PAGEDOWN: this->MoveActive(page, 0, shift); return true;
    case SDLK_HOME:
      if (ctrl) this->MoveActive(this->FirstDataRow() - this->active_row, -this->active_col, shift);
      else this->MoveActive(0, -this->active_col, shift);
      return true;
    case SDLK_END:
      if (ctrl) this->MoveActive(this->LastRow() - this->active_row, this->LastCol() - this->active_col, shift);
      else this->MoveActive(0, this->LastCol() - this->active_col, shift);
      return true;
    case SDLK_A:
      if (ctrl) { this->SelectAll(); return true; }
      return false;
    case SDLK_C:
      if (ctrl) { SDL_SetClipboardText(this->CopyText(editor).c_str()); return true; }
      return false;
    default:
      return false;
    }
  }
  default:
    return false;
  }
}
```

Note `MoveActive(0, -active_col, ...)` with hidden columns: the loop stops at the first visible column, which is what Home means.

Draw the selection in `TableView::Draw`, inside the per-column cell loop before drawing a cell's text:

```cpp
      Sel sel = this->Selection();
      bool selected = r >= sel.row0 && r <= sel.row1 && c >= sel.col0 && c <= sel.col1;
      if (selected) gfx.AddRect(Th(0x2B4E7E88), cell);
      if (r == this->active_row && c == this->active_col) gfx.AddRectLine(Th(0x5E9BFFFF), cell);
```

(compute `Sel sel = this->Selection();` once before the column loop instead of per cell). Highlight the column strip cell when `sel_mode == COLUMNS` and the column is selected, and the row number when `sel_mode == ROWS`, with the same fill.

- [ ] **Step 5: Toggle off to the active cell** — in `Editor::ToggleTableView`:

```cpp
  if (this->table_view) {
    // Back in the text where the table's active cell is.
    BufferCurs at = this->table_view->ActiveCellCursor(*this);
    this->table_view = Box<TableView>();
    this->cursor_a = this->cursor_b = at;
  } else {
```

- [ ] **Step 6: Run tests** — `cmake --build build --target unit_tests && ./build/RelWithDebInfo/unit_tests --test=table_` → all PASS.

- [ ] **Step 7: Commit**

```bash
git add src/TextEngine/TableView.hpp src/TextEngine/TableView.cpp src/TextEngine/Editor.cpp tests/test_table_view.cpp
git commit -m "table view: select cells, rows and columns; copy; keyboard navigation

Co-Authored-By: Claude Opus 5.5 <noreply@anthropic.com>"
```

### Task 7: Header, hidden columns, resizing

**Files:**
- Modify: `src/TextEngine/TableView.hpp/.cpp`
- Test: `tests/test_table_view.cpp`

**Interfaces:**
- Produces (`TableView`):
  - `bool header = false; std::vector<I32> hidden; std::vector<std::pair<I32, F32>> manual_w; bool settings_changed = false;` — kept sorted by column
  - `auto FirstDataRow() const -> I32` now `header ? 1 : 0`
  - `auto IsHidden(I32 col) const -> bool`, `auto ColWidth(I32 col) const -> F32` (0 if hidden, manual if set, else measured)
  - `auto SetHeader(bool on) -> void`, `auto HideColumns(I32 first, I32 last) -> void`, `auto ShowAllColumns() -> void`, `auto ShowHiddenAt(I32 col) -> void`
  - `auto SetColumnWidth(I32 col, F32 w) -> void`, `auto FitColumn(Editor &editor, ResourcePack &res, I32 col) -> void`
  - `static auto GuessHeader(CsvIndex &index, const Buffer &buffer) -> bool`
  - `I32 resize_col = -1; F32 resize_start_x = 0, resize_start_w = 0;`

- [ ] **Step 1: Write the failing tests**

```cpp
void test_table_header()
{
  TableFixture numbers("name,age\nann,31\nbob,42\n");
  assert(numbers.tv().header);                        // labels over a numeric column
  assert(numbers.tv().FirstDataRow() == 1);
  TableHit hit = numbers.tv().HitTest(numbers.CellCenter(1, 0));
  assert(hit.kind == TableHit::Kind::CELL && hit.row == 1);   // row 0 is in the strip
  TableFixture text("a,b\nc,d\n");
  assert(!text.tv().header);                          // nothing numeric: no guess
  text.tv().SetHeader(true);
  assert(text.tv().settings_changed && text.tv().FirstDataRow() == 1);
  assert(text.tv().active_row >= 1);
  TableFixture blank("x,y\n1,2\n");
  assert(TableView::GuessHeader(blank.tv().index, blank.ed.buffer));
  TableFixture first_numeric("1,2\n3,4\n");
  assert(!TableView::GuessHeader(first_numeric.tv().index, first_numeric.ed.buffer));
}
REGISTER_TEST(test_table_header);

void test_table_hidden_columns_skipped()
{
  TableFixture f("a,b,c,d\n1,2,3,4\n");
  TableView &tv = f.tv();
  tv.SetHeader(false);
  tv.HideColumns(1, 2);
  f.Draw();
  assert(tv.IsHidden(1) && tv.IsHidden(2) && tv.ColWidth(1) == 0);
  tv.Select(0, 0, false);
  f.Key(SDLK_RIGHT);
  assert(tv.active_col == 3);                          // skips b and c
  f.Key(SDLK_LEFT);
  assert(tv.active_col == 0);
  tv.Select(0, 0, false);
  tv.Select(1, 3, true);
  assert(tv.CopyText(f.ed) == "a\td\n1\t4");
  // The marker where they were shows them again.
  Rect d = tv.CellRect(0, 3);
  TableHit hit = tv.HitTest({d.x, f.ed.rect.y + 2});
  assert(hit.kind == TableHit::Kind::HIDDEN_MARKER && hit.col == 1);
  f.Click({d.x, f.ed.rect.y + 2});
  assert(!tv.IsHidden(1) && !tv.IsHidden(2));
  // At least one column stays visible.
  tv.HideColumns(0, 3);
  assert(!tv.IsHidden(0) || !tv.IsHidden(3));
}
REGISTER_TEST(test_table_hidden_columns_skipped);

void test_table_resize_columns()
{
  TableFixture f("a,b\n1,2\n");
  TableView &tv = f.tv();
  tv.SetHeader(false);
  f.Draw();
  F32 before = tv.ColWidth(0);
  Rect a = tv.CellRect(0, 0);
  Vector2f border = {a.x + a.w, f.ed.rect.y + tv.row_h * 0.75f};
  f.Mouse(SDL_EVENT_MOUSE_BUTTON_DOWN, SDL_BUTTON_LEFT, border);
  f.Mouse(SDL_EVENT_MOUSE_MOTION, SDL_BUTTON_LEFT, {border.x + 50, border.y});
  f.Mouse(SDL_EVENT_MOUSE_BUTTON_UP, SDL_BUTTON_LEFT, {border.x + 50, border.y});
  assert(tv.ColWidth(0) == before + 50 && tv.settings_changed);
  f.Mouse(SDL_EVENT_MOUSE_BUTTON_DOWN, SDL_BUTTON_LEFT, {border.x + 50, border.y});
  f.Mouse(SDL_EVENT_MOUSE_MOTION, SDL_BUTTON_LEFT, {border.x - 500, border.y});
  f.Mouse(SDL_EVENT_MOUSE_BUTTON_UP, SDL_BUTTON_LEFT, {border.x - 500, border.y});
  assert(tv.ColWidth(0) == TableView::MIN_COL_W);
  // Double-click fits the widest cell (8 px per byte without fonts, plus padding).
  f.ed.buffer.Insert({1, 1}, "23456789");
  f.Draw();
  Rect a2 = tv.CellRect(0, 0);
  f.Click({a2.x + a2.w, f.ed.rect.y + tv.row_h * 0.75f}, SDL_KMOD_NONE, 2);
  assert(tv.ColWidth(0) == 9 * 8 + TableView::PAD * 2);
}
REGISTER_TEST(test_table_resize_columns);
```

- [ ] **Step 2: Run to verify failure** — expected: `'struct TableView' has no member named 'header'`.

- [ ] **Step 3: Implement** — replace `FirstDataRow`/`ColWidth`/`IsHidden` in `TableView.hpp` and add (public):

```cpp
  // View settings, remembered per file (see EditorController::LoadTableSettings).
  bool header = false;                         // row 0 shows in the column strip
  std::vector<I32> hidden;                     // sorted column numbers
  std::vector<std::pair<I32, F32>> manual_w;   // widths set by hand, sorted by column
  bool settings_changed = false;               // for the controller to save
  I32 resize_col = -1;
  F32 resize_start_x = 0, resize_start_w = 0;

  auto FirstDataRow() const -> I32 { return this->header ? 1 : 0; }
  auto IsHidden(I32 col) const -> bool { return std::binary_search(this->hidden.begin(), this->hidden.end(), col); }
  auto ColWidth(I32 col) const -> F32;
  auto SetHeader(bool on) -> void;
  auto HideColumns(I32 first, I32 last) -> void;
  auto ShowAllColumns() -> void;
  auto ShowHiddenAt(I32 col) -> void;   // the hidden run starting at col
  auto SetColumnWidth(I32 col, F32 w) -> void;
  auto FitColumn(Editor &editor, ResourcePack &res, I32 col) -> void;
  // A header is likely: row 0 has no numbers, and some column is at least
  // 80% numbers below it (in a sample of up to 200 rows).
  static auto GuessHeader(CsvIndex &index, const Buffer &buffer) -> bool;
```

`#include <algorithm>` and `<utility>` in the header. In `TableView.cpp`:

```cpp
static auto _IsNumber(const std::string &s) -> bool
{
  size_t b = s.find_first_not_of(" \t"), e = s.find_last_not_of(" \t");
  if (b == std::string::npos) return false;
  std::string t = s.substr(b, e - b + 1);
  char *end = nullptr;
  std::strtod(t.c_str(), &end);
  return end && *end == '\0';
}

auto TableView::GuessHeader(CsvIndex &index, const Buffer &buffer) -> bool
{
  if (index.RowCount() < 2) return false;
  for (const CsvCell &cell : index.Row(buffer, 0).parsed.cells) {
    if (_IsNumber(cell.value)) return false;
  }
  I32 last = std::min(index.RowCount() - 1, 200);
  for (I32 c = 0; c < index.ColCount(); c++) {
    I32 filled = 0, numeric = 0;
    for (I32 r = 1; r <= last; r++) {
      std::string v = index.Cell(buffer, r, c);
      if (v.empty()) continue;
      filled++;
      if (_IsNumber(v)) numeric++;
    }
    if (filled > 0 && numeric * 5 >= filled * 4) return true;
  }
  return false;
}

auto TableView::ColWidth(I32 col) const -> F32
{
  if (this->IsHidden(col)) return 0;
  auto it = std::lower_bound(this->manual_w.begin(), this->manual_w.end(), std::make_pair(col, 0.0f),
                             [](const auto &a, const auto &b) { return a.first < b.first; });
  if (it != this->manual_w.end() && it->first == col) return it->second;
  return col >= 0 && col < (I32)this->col_w.size() ? this->col_w[col] : MIN_COL_W;
}

auto TableView::SetHeader(bool on) -> void
{
  this->header = on;
  this->settings_changed = true;
  if (this->active_row < this->FirstDataRow()) this->Select(this->FirstDataRow(), this->active_col, false);
}

auto TableView::HideColumns(I32 first, I32 last) -> void
{
  for (I32 c = first; c <= last; c++) {
    if (!this->IsHidden(c)) this->hidden.insert(std::upper_bound(this->hidden.begin(), this->hidden.end(), c), c);
  }
  // Never all of them: keep the last one asked for.
  if ((I32)this->hidden.size() >= this->index.ColCount()) {
    this->hidden.erase(std::find(this->hidden.begin(), this->hidden.end(), last));
  }
  if (this->IsHidden(this->active_col)) this->MoveActive(0, 1, false);
  if (this->IsHidden(this->active_col)) this->MoveActive(0, -1, false);
  this->settings_changed = true;
}

auto TableView::ShowAllColumns() -> void
{
  this->hidden.clear();
  this->settings_changed = true;
}

auto TableView::ShowHiddenAt(I32 col) -> void
{
  while (this->IsHidden(col)) {
    this->hidden.erase(std::find(this->hidden.begin(), this->hidden.end(), col));
    col++;
  }
  this->settings_changed = true;
}

auto TableView::SetColumnWidth(I32 col, F32 w) -> void
{
  w = std::max(w, MIN_COL_W);
  auto it = std::lower_bound(this->manual_w.begin(), this->manual_w.end(), std::make_pair(col, 0.0f),
                             [](const auto &a, const auto &b) { return a.first < b.first; });
  if (it != this->manual_w.end() && it->first == col) it->second = w;
  else this->manual_w.insert(it, {col, w});
}

auto TableView::FitColumn(Editor &editor, ResourcePack &res, I32 col) -> void
{
  this->index.Sync(editor.buffer);
  ScopedFontPhase render_phase(res, FontPhase::RENDER);
  F32 w = MIN_COL_W;
  auto fit = [&](I32 r) { w = std::max(w, GetTextSize(res, "font.ui", _OneLine(this->index.Cell(editor.buffer, r, col))).x + PAD * 2); };
  I32 rows = this->index.RowCount();
  for (I32 r = 0; r < std::min(rows, 100); r++) fit(r);
  for (I32 i = 0; rows > 100 && i < 100; i++) fit(100 + (I32)((I64)(rows - 100) * i / 100));
  Vector2f o = this->CellsOrigin();
  I32 first = this->FirstDataRow() + (I32)(this->scroll.y / this->row_h);
  for (I32 r = first; r < rows && (r - first) * this->row_h < this->viewport.y + this->viewport.h - o.y; r++) fit(r);
  this->SetColumnWidth(col, w);
  this->settings_changed = true;
}
```

Add `#include <cstdlib>` for `strtod`. Move `_OneLine` above its first use if needed.

In `Open`, after measuring: `this->header = GuessHeader(this->index, editor.buffer); this->Select(this->FirstDataRow(), 0, false);` (setting `header` directly here, not through `SetHeader`, so a guess isn't saved as a setting).

`HitTest` additions — in the strip branch, before the border loop:

```cpp
    // A run of hidden columns leaves a marker at its place (upper half of the strip).
    if (p.y < v.y + this->row_h / 2) {
      for (I32 c = 0; c < this->index.ColCount(); c++) {
        if (!this->IsHidden(c) || (c > 0 && this->IsHidden(c - 1))) continue;
        if (std::fabs(cx - this->col_x[c]) <= BORDER_GRAB) return {.kind = TableHit::Kind::HIDDEN_MARKER, .col = c};
      }
    }
```

`Event` additions — in the left-button switch:

```cpp
    case TableHit::Kind::COLUMN_BORDER:
      if (event.button.clicks >= 2) {
        this->FitColumn(editor, res, hit.col);
      } else {
        this->drag = Drag::RESIZE;
        this->resize_col = hit.col;
        this->resize_start_x = at.x;
        this->resize_start_w = this->ColWidth(hit.col);
      }
      break;
    case TableHit::Kind::HIDDEN_MARKER: this->ShowHiddenAt(hit.col); break;
```

(rename the unused `ResourcePack &/*res*/` parameter to `res`). In motion: `if (this->drag == Drag::RESIZE) { this->SetColumnWidth(this->resize_col, this->resize_start_w + event.motion.x - this->resize_start_x); return true; }`. In button-up: `if (this->drag == Drag::RESIZE) this->settings_changed = true;` before resetting `drag`.

`Draw` additions — the strip shows row 0's values when `header` is on:

```cpp
    std::string label = this->header ? _OneLine(this->index.Cell(editor.buffer, 0, c)) : std::to_string(c + 1);
    gfx.AddText("font.ui", label, this->header ? text : dim, {x + PAD, view.y + PAD_Y, 0, 0});
```

and after the column loop, draw markers for hidden runs:

```cpp
  for (I32 c = 0; c < this->index.ColCount(); c++) {
    if (!this->IsHidden(c) || (c > 0 && this->IsHidden(c - 1))) continue;
    F32 x = o.x + this->col_x[c] - this->scroll.x;
    if (x < o.x - BORDER_GRAB || x > view.x + view.w) continue;
    gfx.AddRect(Th(0x5E9BFFFF), {x - 2, view.y + 2, 4, this->row_h / 2 - 2});
  }
```

- [ ] **Step 4: Run tests** — `./build/RelWithDebInfo/unit_tests --test=table_` → all PASS (including Task 6's, now with the header guessed: `TableFixture("a,b,c\n1,2,3...")` guesses a header, so in `test_table_selection_mouse_and_keys` and `test_table_copy` add `f.tv().SetHeader(false); f.Draw();` right after constructing the fixture).

- [ ] **Step 5: Commit**

```bash
git add src/TextEngine/TableView.hpp src/TextEngine/TableView.cpp tests/test_table_view.cpp
git commit -m "table view: header row, hidden columns, resizing

Co-Authored-By: Claude Opus 5.5 <noreply@anthropic.com>"
```

### Task 8: Settings per file, right-click menu, resize cursor, PR 2

**Files:**
- Modify: `src/TextEngine/TableView.hpp/.cpp` (`SettingsJson`, `LoadSettingsJson`)
- Modify: `src/Redactor/EditorController.hpp/.cpp` (`LoadTableSettings`, `SaveTableSettings`)
- Modify: `src/Redactor/Redactor_Views.cpp` (Table View button; `PutEditorContextMenu`)
- Modify: `src/Redactor/SqliteView.cpp` (load settings after `ToggleTableView`, both places)
- Modify: `src/Redactor/RedactorWindow.cpp` (`TargetEditorAt`, hover cursor, `Frame` saves settings)
- Test: `tests/test_table_view.cpp`

**Interfaces:**
- Produces: `auto TableView::SettingsJson() const -> std::string`, `auto TableView::LoadSettingsJson(std::string_view json) -> void`; `void EditorController::LoadTableSettings(Editor &editor)`, `void EditorController::SaveTableSettings()`.

- [ ] **Step 1: Write the failing test**

```cpp
#include "Redactor/CrashRecovery.hpp"
#include "Redactor/EditorController.hpp"

void test_table_settings_round_trip()
{
  TableFixture f("a,b,c\n1,2,3\n");
  TableView &tv = f.tv();
  tv.SetHeader(false);
  tv.HideColumns(1, 1);
  tv.SetColumnWidth(2, 123);
  std::string json = tv.SettingsJson();

  TableFixture g("a,b,c\n1,2,3\n");
  g.tv().LoadSettingsJson(json);
  assert(!g.tv().header && g.tv().IsHidden(1) && g.tv().ColWidth(2) == 123);
  assert(!g.tv().settings_changed);                    // loading isn't a change to save
  g.tv().LoadSettingsJson("{\"hidden\":[7],\"widths\":{\"9\":50}}");  // columns that don't exist
  g.Draw();
  assert(!g.tv().IsHidden(7) || g.tv().index.ColCount() <= 7);
  g.tv().LoadSettingsJson("not json");                 // ignored
}
REGISTER_TEST(test_table_settings_round_trip);

void test_table_settings_saved_per_file()
{
  std::string db = "test_table_settings.db";
  std::remove(db.c_str());
  CrashRecovery cr;
  assert(cr.InitWithDbPath(db));
  LspService lsp(std::vector<LspLaunch>{});
  HighlightScopes hl;
  ResourcePack res;
  ExtensionRegistry registry;
  EditorController controller;
  controller.crash_recovery = &cr;
  auto open = [&]() {
    auto ed = Box<Editor>::Make(lsp, hl, res, registry, "/proj/data.csv", std::string_view("a,b\n1,2\n"));
    ed->is_table = true;
    ed->ToggleTableView(res);
    controller.editors.push_back(std::move(ed));
    return controller.editors.back().get();
  };

  Editor *first = open();
  first->table_view->HideColumns(0, 0);
  controller.SaveTableSettings();
  assert(!first->table_view->settings_changed);
  controller.editors.clear();

  Editor *again = open();
  assert(!again->table_view->IsHidden(0));
  controller.LoadTableSettings(*again);
  assert(again->table_view->IsHidden(0));             // the same file: its settings come back
  controller.editors.clear();
  std::remove(db.c_str());
}
REGISTER_TEST(test_table_settings_saved_per_file);
```

- [ ] **Step 2: Run to verify failure** — expected: `no member named 'SettingsJson'`.

- [ ] **Step 3: Implement `SettingsJson`/`LoadSettingsJson`** (`TableView.cpp`, `#include "cJSON.h"`):

```cpp
auto TableView::SettingsJson() const -> std::string
{
  cJSON *root = cJSON_CreateObject();
  cJSON_AddBoolToObject(root, "header", this->header);
  cJSON *hidden = cJSON_AddArrayToObject(root, "hidden");
  for (I32 c : this->hidden) cJSON_AddItemToArray(hidden, cJSON_CreateNumber(c));
  cJSON *widths = cJSON_AddObjectToObject(root, "widths");
  for (const auto &[col, w] : this->manual_w) cJSON_AddNumberToObject(widths, std::to_string(col).c_str(), w);
  char *text = cJSON_PrintUnformatted(root);
  std::string out = text ? text : "{}";
  cJSON_free(text);
  cJSON_Delete(root);
  return out;
}

auto TableView::LoadSettingsJson(std::string_view json) -> void
{
  cJSON *root = cJSON_ParseWithLength(json.data(), json.size());
  if (!root) return;
  if (cJSON *h = cJSON_GetObjectItem(root, "header"); cJSON_IsBool(h)) this->header = cJSON_IsTrue(h);
  this->hidden.clear();
  cJSON *item = nullptr;
  cJSON_ArrayForEach(item, cJSON_GetObjectItem(root, "hidden")) {
    if (cJSON_IsNumber(item)) this->hidden.push_back((I32)item->valuedouble);
  }
  std::sort(this->hidden.begin(), this->hidden.end());
  this->manual_w.clear();
  cJSON_ArrayForEach(item, cJSON_GetObjectItem(root, "widths")) {
    if (cJSON_IsNumber(item) && item->string) this->manual_w.push_back({std::atoi(item->string), (F32)item->valuedouble});
  }
  std::sort(this->manual_w.begin(), this->manual_w.end());
  cJSON_Delete(root);
  // Columns the file no longer has are ignored where it matters: IsHidden and
  // ColWidth are only asked about columns below index.ColCount().
  if ((I32)this->hidden.size() >= this->index.ColCount() && this->index.ColCount() > 0) this->hidden.clear();
  if (this->active_row < this->FirstDataRow()) this->Select(this->FirstDataRow(), this->active_col, false);
  this->settings_changed = false;
}
```

`cJSON_free` exists in the vendored cJSON (check with `grep -n "cJSON_free" $(find build/_deps -name cJSON.h | head -1)`; if absent, use `free(text)` — cJSON allocates with malloc — and note it is third-party memory, the allowed exception in memory `raii-issue-112-status`).

- [ ] **Step 4: Controller** — `EditorController.hpp` (public):

```cpp
  // A table view's per-file settings (header, hidden columns, widths) in the
  // project's session store, under "table:<file>". Load after turning a
  // table view on; Save each frame (it writes only changed ones).
  void LoadTableSettings(Editor &editor);
  void SaveTableSettings();
```

`EditorController.cpp`:

```cpp
void EditorController::LoadTableSettings(Editor &editor)
{
  if (!editor.table_view || !this->crash_recovery) return;
  if (auto json = this->crash_recovery->GetSessionState("table:" + editor.file_target.filename)) {
    editor.table_view->LoadSettingsJson(*json);
  }
}

void EditorController::SaveTableSettings()
{
  for (auto &ed : this->editors) {
    if (!ed->table_view || !ed->table_view->settings_changed) continue;
    ed->table_view->settings_changed = false;
    if (this->crash_recovery) {
      this->crash_recovery->SetSessionState("table:" + ed->file_target.filename, ed->table_view->SettingsJson());
    }
  }
}
```

Call sites: in `Redactor_Views.cpp` "Table View" button, after `window.GetEditor()->ToggleTableView(window.res.pack);` add `window.app->editor_controller.LoadTableSettings(*window.GetEditor());`. In `SqliteView.cpp`, after each of the two `ToggleTableView` calls, `window.app->editor_controller.LoadTableSettings(*target_editor)` / `(*editor)` (before `editor` is moved into the vector). In `RedactorWindow::Frame`, right after `this->app->lsp_service->Update();`: `this->app->editor_controller.SaveTableSettings();`.

- [ ] **Step 5: Right-click menu and cursor** — in `RedactorWindow.cpp` `TargetEditorAt`, change the skip to `if (!ed || ed->IsSpecialTab()) continue;` and, after the rect check, before computing `at`:

```cpp
    if (ed->table_view) {
      // The table selected what was clicked (TableView::Event); its text cursor stays.
      window.dock.active_leaf_id = leaf->id;
      window.context_menu.zone = RedactorWindow::ContextZone::EDITOR;
      window.context_menu.leaf_id = leaf->id;
      return;
    }
```

In `Redactor_Views.cpp`, add before `PutEditorContextMenu` and call it at the top of `PutEditorContextMenu` (`if (editor->table_view) { PutTableContextMenu(window, menu, *editor); return; }`):

```cpp
static void PutTableContextMenu(RedactorWindow &window, ContextMenu &menu, Editor &editor)
{
  TableView &tv = *editor.table_view;
  TableView::Sel sel = tv.Selection();
  if (menu.AddButton("Copy")) SDL_SetClipboardText(tv.CopyText(editor).c_str());
  bool columns = tv.sel_mode == TableView::SelMode::COLUMNS;
  if (menu.AddButton(columns ? "Hide Columns" : "Hide Column")) {
    if (columns) tv.HideColumns(sel.col0, sel.col1);
    else tv.HideColumns(tv.active_col, tv.active_col);
  }
  if (menu.AddButton("Show All Columns", !tv.hidden.empty())) tv.ShowAllColumns();
  if (menu.AddButton("Fit Column Width")) tv.FitColumn(editor, window.res.pack, tv.active_col);
  if (menu.AddButton(tv.header ? "Don't Use First Row as Header" : "Use First Row as Header")) tv.SetHeader(!tv.header);
}
```

Hover cursor in `RedactorWindow::Event` (the `else` chain near line 1751): before `} else if (on_editor || on_terminal) {` add

```cpp
      } else if (on_editor && hover_editor->table_view) {
        TableHit hit = hover_editor->table_view->HitTest({mx, my});
        SDL_SetCursor(hit.kind == TableHit::Kind::COLUMN_BORDER || hover_editor->table_view->drag == TableView::Drag::RESIZE
                        ? this->cursor_ew_resize : this->cursor_default);
```

- [ ] **Step 6: Run tests, build the app, ASan** — `cmake --build build && ./build/RelWithDebInfo/unit_tests 2>&1 | grep -aE "Test Summary|\[ FAIL"` → 0 failed; ASan as in Task 5 Step 3.

- [ ] **Step 7: In-app check** (Xvfb): open a CSV with a numeric column → header guessed; right-click a column → Hide Column; drag a border; double-click a border; close and reopen the file → hidden column and width restored; toggle the header from the menu. Select cells with drag and Shift+click; Ctrl+C and paste into the text view to see TSV.

- [ ] **Step 8: Commit and PR 2**

```bash
git add -A src tests
git commit -m "table view: remember settings per file; right-click menu; resize cursor

Co-Authored-By: Claude Opus 5.5 <noreply@anthropic.com>"
gh pr create --base feature/csv-table-view --title "table view 2/4: selection, header, hiding, resizing" --body "<Problem / Change / Testing>"
```

---

## PR 3: Editing

Branch `feature/csv-table-view-3` from `feature/csv-table-view-2`.

### Task 9: `CsvEdits` cell actions and `Editor::ApplyEditsAsOneStep`

**Files:**
- Create: `src/TextEngine/CsvEdits.hpp`, `src/TextEngine/CsvEdits.cpp`; register in `_amalgam.cpp` (after `CsvIndex.cpp`) and `unit_tests`
- Modify: `src/TextEngine/Editor.hpp/.cpp` (`ApplyEditsAsOneStep`, used by `ApplyTextEdits`)
- Test: `tests/test_csv.cpp`

**Interfaces:**
- Consumes: `CsvIndex` (Task 3), `CsvQuote` (Task 2), `LspTextEdit` (`src/LSP/LspClient.hpp:101`).
- Produces:
  - `constexpr I32 CSV_BULK_ROWS = 10000;`
  - `struct CsvBlock { I32 row0, col0, row1, col1; };` (inclusive)
  - `auto CsvSetCell(CsvIndex &index, const Buffer &buffer, I32 row, I32 col, std::string_view value) -> std::vector<LspTextEdit>`
  - `auto CsvClearCells(CsvIndex &index, const Buffer &buffer, CsvBlock block) -> std::vector<LspTextEdit>`
  - `auto CsvPasteBlock(CsvIndex &index, const Buffer &buffer, I32 row, I32 col, const std::vector<std::vector<std::string>> &values) -> std::vector<LspTextEdit>`
  - `auto CsvParseClipboard(std::string_view text, char file_delimiter) -> std::vector<std::vector<std::string>>`
  - `void Editor::ApplyEditsAsOneStep(std::vector<LspTextEdit> edits)` (no-op if `read_only` or empty)

- [ ] **Step 1: Write the failing tests** (`tests/test_csv.cpp`, `#include "TextEngine/CsvEdits.hpp"`):

```cpp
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
```

Add `#include <algorithm>` and `#include <functional>` to the test file.

- [ ] **Step 2: Run to verify failure** — expected: `TextEngine/CsvEdits.hpp: No such file or directory`.

- [ ] **Step 3: Implement** — `src/TextEngine/CsvEdits.hpp`:

```cpp
/* table actions as text edits: none of them touches the buffer */
#pragma once

#include "LSP/LspClient.hpp"
#include "TextEngine/CsvIndex.hpp"
#include <string>
#include <string_view>
#include <vector>

// Above this many rows an action is one replacement of the rows it spans,
// not an edit per row.
constexpr I32 CSV_BULK_ROWS = 10000;

struct CsvBlock { I32 row0, col0, row1, col1; };  // inclusive

auto CsvSetCell(CsvIndex &index, const Buffer &buffer, I32 row, I32 col, std::string_view value) -> std::vector<LspTextEdit>;
auto CsvClearCells(CsvIndex &index, const Buffer &buffer, CsvBlock block) -> std::vector<LspTextEdit>;
// Writes values from (row, col) on, adding rows and cells where needed.
auto CsvPasteBlock(CsvIndex &index, const Buffer &buffer, I32 row, I32 col,
                   const std::vector<std::vector<std::string>> &values) -> std::vector<LspTextEdit>;
// Clipboard text as rows of values: tab-separated if it has a tab, else in
// the file's delimiter. A final line break doesn't add a row.
auto CsvParseClipboard(std::string_view text, char file_delimiter) -> std::vector<std::vector<std::string>>;
```

`src/TextEngine/CsvEdits.cpp`:

```cpp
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

```

And `CsvParseClipboard`, which joins lines while a quote is open:

```cpp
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
```


- [ ] **Step 4: `Editor::ApplyEditsAsOneStep`** — in `Editor.hpp` next to `ApplyTextEdits`:

```cpp
  // Ranged edits (in buffer positions) as one undo step; nothing when read-only.
  void ApplyEditsAsOneStep(std::vector<LspTextEdit> edits);
```

In `Editor.cpp`, move the body of `ApplyTextEdits` from the sort through the `_EdDo` loop into `ApplyEditsAsOneStep`, adding `if (edits.empty() || this->read_only) return;` at its top, and make `ApplyTextEdits` call it:

```cpp
void Editor::ApplyEditsAsOneStep(std::vector<LspTextEdit> edits)
{
  if (edits.empty() || this->read_only) return;
  std::sort(edits.begin(), edits.end(), [](const LspTextEdit &a, const LspTextEdit &b) {
    if (a.start_line != b.start_line) return a.start_line > b.start_line;
    return a.start_col > b.start_col;
  });
  _EdStage(*this);
  for (const auto &edit : edits) {
    BufferCurs from = { (int)edit.start_line, (int)edit.start_col };
    BufferCurs to = { (int)edit.end_line, (int)edit.end_col };
    if (!buffer.CursorsEqual(from, to)) {
      BufferRange r = {from, to};
      if (r.from > r.to) std::swap(r.from, r.to);
      _EdDo(*this, TxtAction{ .type = TxtAction::Type::REMOVE, .range = r, .txt = buffer.GetRange(r) });
    }
    if (!edit.new_text.empty()) {
      _EdDo(*this, TxtAction{ .type = TxtAction::Type::INSERT, .range = { from, from }, .txt = edit.new_text });
    }
  }
}
```

and in `ApplyTextEdits`, replace the moved lines with `this->ApplyEditsAsOneStep(std::move(edits));`, keeping the lines after the loop (completion clearing, `_EdFocusCursor`). Check whether `ApplyTextEdits` previously ran for read-only editors: if any caller relies on that (grep `ApplyTextEdits` callers; LSP edits never target read-only panes), keep the `read_only` check only in `ApplyEditsAsOneStep`.

- [ ] **Step 5: Run tests** — `./build/RelWithDebInfo/unit_tests --test=csv_edits` → PASS; full suite 0 failed (LSP edit tests exercise the refactored path).

- [ ] **Step 6: Commit**

```bash
git add -A src/TextEngine tests/test_csv.cpp CMakeLists.txt
git commit -m "csv: cell actions as text edits; Editor::ApplyEditsAsOneStep

Co-Authored-By: Claude Opus 5.5 <noreply@anthropic.com>"
```

### Task 10: `CsvEdits` row and column actions

**Files:**
- Modify: `src/TextEngine/CsvEdits.hpp/.cpp`
- Test: `tests/test_csv.cpp`

**Interfaces:**
- Produces:
  - `auto CsvInsertRows(CsvIndex &, const Buffer &, I32 at, I32 count) -> std::vector<LspTextEdit>`
  - `auto CsvDeleteRows(CsvIndex &, const Buffer &, I32 first, I32 count) -> std::vector<LspTextEdit>`
  - `auto CsvInsertColumns(CsvIndex &, const Buffer &, I32 at, I32 count) -> std::vector<LspTextEdit>`
  - `auto CsvDeleteColumns(CsvIndex &, const Buffer &, I32 first, I32 count) -> std::vector<LspTextEdit>`

- [ ] **Step 1: Write the failing tests**

```cpp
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
  assert(Edited(t, del_rows(0, 3)) == "\n");                                // the final line break stays
  assert(Edited(t, ins_cols(1, 1)) == "a,,b,c\n1,,2,3\n4,,5,6\n");
  assert(Edited(t, ins_cols(3, 1)) == "a,b,c,\n1,2,3,\n4,5,6,\n");
  assert(Edited(t, del_cols(1, 1)) == "a,c\n1,3\n4,6\n");
  assert(Edited(t, del_cols(0, 3)) == "\n\n\n");
  assert(Edited("a,\"x,y\",c\n1\n", del_cols(1, 1)) == "a,c\n1\n");           // short rows untouched
  assert(Edited("a,\"x,y\",c\n", del_cols(0, 1)) == "\"x,y\",c\n");            // quoting kept as written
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
  assert(Edited("", ins_end) == "");                                          // nothing to shape a row on: no columns
}
REGISTER_TEST(test_csv_edits_rows_at_end_of_file);

// Past CSV_BULK_ROWS the single replacement gives the same text.
void test_csv_edits_bulk_matches_per_row()
{
  std::string text;
  for (int i = 0; i < CSV_BULK_ROWS + 5; i++) text += std::to_string(i) + ",\"q,\"\"" + std::to_string(i) + "\"\",z\n";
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
```

- [ ] **Step 2: Run to verify failure** — expected: `'CsvInsertRows' was not declared`.

- [ ] **Step 3: Implement** (append to `CsvEdits.hpp` declarations as in Interfaces; in `CsvEdits.cpp`):

```cpp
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
```

Note `CsvInsertColumns(3, 1)` on 3-column rows gives `a,b,c,` (rows with exactly `at` cells get the new trailing cell), matching the test.

- [ ] **Step 4: Run tests** — `--test=csv_edits` → PASS. Undo check: add to `test_csv_edits_rows_and_columns` an Editor-level round trip:

```cpp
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
```

with the includes `TextEngine/Editor.hpp`, `LSP/LspService.hpp`, `Ext/HighlightScopes.hpp`, `Ext/ExtensionRegistry.hpp`, `Gfx/ResourcePack.hpp`.

- [ ] **Step 5: Commit**

```bash
git add src/TextEngine/CsvEdits.hpp src/TextEngine/CsvEdits.cpp tests/test_csv.cpp
git commit -m "csv: insert and delete rows and columns as text edits

Co-Authored-By: Claude Opus 5.5 <noreply@anthropic.com>"
```

### Task 11: Multi-line rows through every action

**Files:**
- Test: `tests/test_csv.cpp` (no production code expected; fix `CsvEdits` if a case fails)

- [ ] **Step 1: Write the test**

```cpp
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
```

- [ ] **Step 2: Run** — `--test=multiline_rows` → PASS. If a case fails, the bug is in a range computation (`RowRange` / `CellRange` across lines); fix it in `CsvIndex`/`CsvEdits` and re-run all `csv_` tests.

- [ ] **Step 3: Commit**

```bash
git add tests/test_csv.cpp src/TextEngine
git commit -m "csv: pin every action on rows with line breaks in quotes

Co-Authored-By: Claude Opus 5.5 <noreply@anthropic.com>"
```

### Task 12: Editing in the table view, PR 3

**Files:**
- Modify: `src/TextEngine/TableView.hpp/.cpp`, `src/Redactor/Redactor_Views.cpp` (`PutTableContextMenu`), `src/Redactor/SqliteView.cpp` (`read_only = true` on result editors)
- Test: `tests/test_table_view.cpp`

**Interfaces:**
- Consumes: `CsvSetCell`, `CsvClearCells`, `CsvPasteBlock`, `CsvParseClipboard`, `CsvInsertRows`, `CsvDeleteRows`, `CsvInsertColumns`, `CsvDeleteColumns` (Tasks 9–10), `Editor::ApplyEditsAsOneStep`, `Editor::Undo/Redo`, `TextInput` (`src/UI/TextInput.hpp`: `buf`, `cursor`, `focused`, `HandleEvent`).
- Produces (`TableView`): `bool editing = false; TextInput edit_input; I32 edit_row = -1, edit_col = -1;` and `BeginEdit(Editor &, std::string text, bool replace)`, `CommitEdit(Editor &)`, `CancelEdit()`, `ClearSelection(Editor &)`, `DeleteSelection(Editor &)`, `Paste(Editor &, std::string_view text)`, `InsertRows(Editor &, bool below)`, `InsertColumns(Editor &, bool right)`, `DeleteRows(Editor &)`, `DeleteColumns(Editor &)`.

- [ ] **Step 1: Write the failing tests**

```cpp
void test_table_cell_editing()
{
  TableFixture f("a,b\n1,2\n3,4\n");
  TableView &tv = f.tv();
  tv.SetHeader(false);
  f.Draw();
  tv.Select(1, 1, false);
  f.Key(SDLK_RETURN);                                  // edit, keeping the text
  assert(tv.editing && tv.edit_input.buf == "2");
  f.Type("5");
  f.Key(SDLK_RETURN);                                  // commit, move down
  assert(!tv.editing && f.Text() == "a,b\n1,25\n3,4\n" && tv.active_row == 2);
  f.Type("x");                                         // typing replaces
  assert(tv.editing && tv.edit_input.buf == "x");
  f.Key(SDLK_RETURN, SDL_KMOD_SHIFT);                  // a line break in the cell
  f.Type("y");
  f.Key(SDLK_TAB);                                     // commit, move right (none: stays)
  assert(f.Text() == "a,b\n1,25\n3,\"x\ny\"\n");
  f.Key(SDLK_F2);
  f.Type("zzz");
  f.Key(SDLK_ESCAPE);                                  // cancel
  assert(!tv.editing && f.Text() == "a,b\n1,25\n3,\"x\ny\"\n");
  f.Key(SDLK_Z, SDL_KMOD_CTRL);                        // undo is the editor's
  assert(f.Text() == "a,b\n1,25\n3,4\n");
  f.Key(SDLK_Y, SDL_KMOD_CTRL);
  assert(f.Text() == "a,b\n1,25\n3,\"x\ny\"\n");
}
REGISTER_TEST(test_table_cell_editing);

void test_table_edit_commit_after_rows_vanish()
{
  TableFixture f("a,b\n1,2\n3,4\n");
  TableView &tv = f.tv();
  tv.SetHeader(false);
  tv.Select(2, 0, false);
  f.Key(SDLK_RETURN);
  f.Type("9");
  f.ed.buffer.Remove({{1, 0}, {3, 0}});               // rows 1-2 go underneath
  f.Key(SDLK_RETURN);
  assert(f.Text() == "a,b\n");                         // nothing written into another cell
  assert(!tv.editing);
}
REGISTER_TEST(test_table_edit_commit_after_rows_vanish);

void test_table_delete_paste_insert()
{
  TableFixture f("a,b,c\n1,2,3\n4,5,6\n");
  TableView &tv = f.tv();
  tv.SetHeader(false);
  tv.Select(1, 1, false);
  tv.Select(2, 2, true);
  f.Key(SDLK_DELETE);                                  // clears cells
  assert(f.Text() == "a,b,c\n1,,\n4,,\n");
  tv.SelectRows(1, false);
  f.Key(SDLK_DELETE);                                  // whole rows: deletes them
  assert(f.Text() == "a,b,c\n4,,\n");
  tv.SelectColumns(0, false);
  f.Key(SDLK_DELETE);
  assert(f.Text() == "b,c\n,\n");
  tv.Select(0, 0, false);
  tv.Paste(f.ed, "x\ty\nz\tw\n");
  assert(f.Text() == "x,y\nz,w\n");
  tv.Select(0, 0, false);
  tv.InsertRows(f.ed, true);
  assert(f.Text() == "x,y\n,\nz,w\n");
  tv.InsertColumns(f.ed, false);
  assert(f.Text() == ",x,y\n,,\n,z,w\n");

  // Read-only: nothing changes.
  f.ed.read_only = true;
  f.Key(SDLK_DELETE);
  f.Key(SDLK_RETURN);
  assert(!tv.editing && f.Text() == ",x,y\n,,\n,z,w\n");
}
REGISTER_TEST(test_table_delete_paste_insert);
```

- [ ] **Step 2: Run to verify failure** — expected: `no member named 'editing'`.

- [ ] **Step 3: Implement** — `TableView.hpp` (public, `#include "UI/TextInput.hpp"`):

```cpp
  // The cell editor: its own copy of the text until committed.
  bool editing = false;
  TextInput edit_input;
  I32 edit_row = -1, edit_col = -1;

  auto BeginEdit(Editor &editor, std::string text, bool replace) -> void;
  auto CommitEdit(Editor &editor) -> void;
  auto CancelEdit() -> void;
  auto ClearSelection(Editor &editor) -> void;
  // Whole rows or columns selected: deletes them; otherwise clears the cells.
  auto DeleteSelection(Editor &editor) -> void;
  auto Paste(Editor &editor, std::string_view text) -> void;
  auto InsertRows(Editor &editor, bool below) -> void;
  auto InsertColumns(Editor &editor, bool right) -> void;
  auto DeleteRows(Editor &editor) -> void;
  auto DeleteColumns(Editor &editor) -> void;
```

`TableView.cpp` (`#include "TextEngine/CsvEdits.hpp"`):

```cpp
auto TableView::BeginEdit(Editor &editor, std::string text, bool replace) -> void
{
  if (editor.read_only || this->index.RowCount() == 0) return;
  this->editing = true;
  this->edit_row = this->active_row;
  this->edit_col = this->active_col;
  this->edit_input.buf = replace ? std::move(text) : this->index.Cell(editor.buffer, this->edit_row, this->edit_col);
  this->edit_input.cursor = this->edit_input.buf.size();
  this->edit_input.sel_start = (size_t)-1;
  this->edit_input.focused = true;
  this->EnsureVisible(this->edit_row, this->edit_col);
}

auto TableView::CommitEdit(Editor &editor) -> void
{
  if (!this->editing) return;
  this->editing = false;
  this->index.Sync(editor.buffer);
  // The text may have changed underneath (undo, an agent): only a cell that's
  // still there is written.
  if (this->edit_row >= this->index.RowCount()) return;
  if (this->index.Cell(editor.buffer, this->edit_row, this->edit_col) == this->edit_input.buf) return;
  editor.ApplyEditsAsOneStep(CsvSetCell(this->index, editor.buffer, this->edit_row, this->edit_col, this->edit_input.buf));
}

auto TableView::CancelEdit() -> void { this->editing = false; }

auto TableView::ClearSelection(Editor &editor) -> void
{
  Sel s = this->Selection();
  editor.ApplyEditsAsOneStep(CsvClearCells(this->index, editor.buffer, {s.row0, s.col0, s.row1, s.col1}));
}

auto TableView::DeleteRows(Editor &editor) -> void
{
  Sel s = this->Selection();
  editor.ApplyEditsAsOneStep(CsvDeleteRows(this->index, editor.buffer, s.row0, s.row1 - s.row0 + 1));
  this->index.Sync(editor.buffer);
  this->Select(s.row0, this->active_col, false);
}

auto TableView::DeleteColumns(Editor &editor) -> void
{
  Sel s = this->Selection();
  editor.ApplyEditsAsOneStep(CsvDeleteColumns(this->index, editor.buffer, s.col0, s.col1 - s.col0 + 1));
  this->index.Sync(editor.buffer);
  // Settings for columns after the deleted ones move left with them.
  std::vector<I32> hidden;
  for (I32 c : this->hidden) {
    if (c < s.col0) hidden.push_back(c);
    else if (c > s.col1) hidden.push_back(c - (s.col1 - s.col0 + 1));
  }
  this->hidden = hidden;
  this->settings_changed = true;
  this->Select(this->active_row, s.col0, false);
}

auto TableView::DeleteSelection(Editor &editor) -> void
{
  if (this->sel_mode == SelMode::ROWS) this->DeleteRows(editor);
  else if (this->sel_mode == SelMode::COLUMNS) this->DeleteColumns(editor);
  else this->ClearSelection(editor);
}

auto TableView::Paste(Editor &editor, std::string_view text) -> void
{
  auto values = CsvParseClipboard(text, this->index.delimiter);
  if (values.empty()) return;
  Sel s = this->Selection();
  editor.ApplyEditsAsOneStep(CsvPasteBlock(this->index, editor.buffer, s.row0, s.col0, values));
}

auto TableView::InsertRows(Editor &editor, bool below) -> void
{
  Sel s = this->Selection();
  I32 count = this->sel_mode == SelMode::ROWS ? s.row1 - s.row0 + 1 : 1;
  editor.ApplyEditsAsOneStep(CsvInsertRows(this->index, editor.buffer, below ? s.row1 + 1 : s.row0, count));
}

auto TableView::InsertColumns(Editor &editor, bool right) -> void
{
  Sel s = this->Selection();
  I32 count = this->sel_mode == SelMode::COLUMNS ? s.col1 - s.col0 + 1 : 1;
  editor.ApplyEditsAsOneStep(CsvInsertColumns(this->index, editor.buffer, right ? s.col1 + 1 : s.col0, count));
}
```

Keys in `Event` — at the top of `SDL_EVENT_KEY_DOWN` (after the focus check):

```cpp
    bool editable = !editor.read_only;
    if (this->editing) {
      switch (event.key.key) {
      case SDLK_ESCAPE: this->CancelEdit(); return true;
      case SDLK_RETURN:
      case SDLK_KP_ENTER:
        if (shift) {
          this->edit_input.buf.insert(this->edit_input.cursor, "\n");
          this->edit_input.cursor++;
          return true;
        }
        this->CommitEdit(editor);
        this->MoveActive(1, 0, false);
        return true;
      case SDLK_TAB:
        this->CommitEdit(editor);
        this->MoveActive(0, shift ? -1 : 1, false);
        return true;
      default:
        this->edit_input.HandleEvent(event);
        return true;
      }
    }
```

and in the navigation switch:

```cpp
    case SDLK_RETURN:
    case SDLK_KP_ENTER:
    case SDLK_F2: this->BeginEdit(editor, "", false); return true;
    case SDLK_DELETE:
      if (editable) this->DeleteSelection(editor);
      return true;
    case SDLK_V:
      if (ctrl && editable) {
        if (char *clip = SDL_GetClipboardText()) {
          this->Paste(editor, clip);
          SDL_free(clip);
        }
        return true;
      }
      return false;
    case SDLK_Z:
      if (ctrl) { (shift ? editor.Redo() : editor.Undo()); return true; }
      return false;
    case SDLK_Y:
      if (ctrl) { editor.Redo(); return true; }
      return false;
```

Text input:

```cpp
  case SDL_EVENT_TEXT_INPUT:
    if (!editor.is_focused) return false;
    if (this->editing) {
      this->edit_input.HandleEvent(event);
    } else {
      this->BeginEdit(editor, event.text.text, true);
    }
    return true;
```

(`SDL_GetClipboardText` returns memory owned by the caller, freed with `SDL_free` — the SDL API's own allocation, the same as `_EdPaste` does.) A mouse button-down anywhere while `editing` first commits: add `if (this->editing) this->CommitEdit(editor);` at the start of the button-down case.

Draw the editor over the active cell, after the cell loops (`gfx` calls only):

```cpp
  if (this->editing) {
    Rect cell = this->CellRect(this->edit_row, this->edit_col);
    cell.w = std::max(cell.w, GetTextSize(res, "font.ui", this->edit_input.buf).x + PAD * 2);
    gfx.BeginClip(view);
    gfx.AddRect(Th(0x1E1E1EFF), cell);
    gfx.AddRectLine(Th(0x5E9BFFFF), cell);
    std::string shown = this->edit_input.buf;
    for (char &ch : shown) if (ch == '\n') ch = ' ';
    gfx.AddText("font.ui", shown, Th(0xFFFFFFFF), {cell.x + PAD, cell.y + PAD_Y, 0, 0});
    F32 cx = cell.x + PAD + GetTextSize(res, "font.ui", shown.substr(0, this->edit_input.cursor)).x;
    gfx.AddRect(Th(0xFFFFFFFF), {cx, cell.y + PAD_Y, 1, this->row_h - PAD_Y * 2});
    gfx.EndClip();
  }
```

(inside a `ScopedFontPhase render_phase(res, FontPhase::RENDER);` block).

Menu — extend `PutTableContextMenu` (`Redactor_Views.cpp`) before the hide items:

```cpp
  bool editable = !editor.read_only;
  if (menu.AddButton("Paste", editable && SDL_HasClipboardText())) {
    if (char *clip = SDL_GetClipboardText()) {
      tv.Paste(editor, clip);
      SDL_free(clip);
    }
  }
  if (menu.AddButton("Clear", editable)) tv.ClearSelection(editor);
  if (menu.AddButton("Insert Row Above", editable)) tv.InsertRows(editor, false);
  if (menu.AddButton("Insert Row Below", editable)) tv.InsertRows(editor, true);
  if (menu.AddButton("Delete Rows", editable)) tv.DeleteRows(editor);
  if (menu.AddButton("Insert Column Left", editable)) tv.InsertColumns(editor, false);
  if (menu.AddButton("Insert Column Right", editable)) tv.InsertColumns(editor, true);
  if (menu.AddButton("Delete Columns", editable)) tv.DeleteColumns(editor);
```

Per the spec, read-only tables show only non-editing items: wrap these in `if (editable) { ... }` instead of passing `editable` as the enabled flag.

SQL results — in `SqliteView.cpp`, set `target_editor->read_only = true;` and `editor->read_only = true;` next to the existing `is_table = true` lines; the reuse path's direct `buffer.Remove/Insert` bypasses `read_only` and keeps working.

- [ ] **Step 4: Run tests, ASan** — `--test=table_` PASS; full suite 0 failed; ASan clean.

- [ ] **Step 5: In-app check** (Xvfb): edit a cell (Enter, type, Enter), Shift+Enter inside a cell, Escape cancels, Delete on cells/rows/columns, Ctrl+V a 2x2 block from the text view, the insert/delete menu items, Ctrl+Z after each. Open a SQL result: no editing items, typing does nothing.

- [ ] **Step 6: Commit and PR 3**

```bash
git add -A src tests
git commit -m "table view: edit cells, clear, paste, insert and delete rows and columns

Co-Authored-By: Claude Opus 5.5 <noreply@anthropic.com>"
gh pr create --base feature/csv-table-view-2 --title "table view 3/4: editing" --body "<Problem / Change / Testing>"
```

---

## PR 4: Moving rows

Branch `feature/csv-table-view-4` from `feature/csv-table-view-3`.

### Task 13: `CsvMoveRows` and Alt+Up/Down

**Files:**
- Modify: `src/TextEngine/CsvEdits.hpp/.cpp`, `src/TextEngine/TableView.hpp/.cpp`
- Test: `tests/test_csv.cpp`, `tests/test_table_view.cpp`

**Interfaces:**
- Produces: `auto CsvMoveRows(CsvIndex &, const Buffer &, I32 first, I32 count, I32 before) -> std::vector<LspTextEdit>` (rows `[first, first+count)` to just before row `before`, `0 <= before <= RowCount()`; empty when `before` is inside or adjacent to the block); `auto TableView::MoveSelectedRows(Editor &editor, I32 before) -> void`.

- [ ] **Step 1: Write the failing tests**

```cpp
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
```

`tests/test_table_view.cpp`:

```cpp
void test_table_move_rows_keys()
{
  TableFixture f("h\n1\n2\n3\n");
  TableView &tv = f.tv();
  tv.SetHeader(true);
  tv.SelectRows(1, false);
  tv.SelectRows(2, true);
  f.Key(SDLK_DOWN, SDL_KMOD_ALT);
  assert(f.Text() == "h\n3\n1\n2\n");
  TableView::Sel s = tv.Selection();
  assert(tv.sel_mode == TableView::SelMode::ROWS && s.row0 == 2 && s.row1 == 3);   // the rows stay selected
  f.Key(SDLK_DOWN, SDL_KMOD_ALT);                      // already last: nothing
  assert(f.Text() == "h\n3\n1\n2\n");
  f.Key(SDLK_UP, SDL_KMOD_ALT);
  f.Key(SDLK_UP, SDL_KMOD_ALT);                        // not above the header
  assert(f.Text() == "h\n1\n2\n3\n");
  f.Key(SDLK_Z, SDL_KMOD_CTRL);
  assert(f.Text() == "h\n3\n1\n2\n");                  // one move, one undo step
}
REGISTER_TEST(test_table_move_rows_keys);
```

- [ ] **Step 2: Run to verify failure** — expected: `'CsvMoveRows' was not declared`.

- [ ] **Step 3: Implement**

```cpp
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
```

`TableView` (public):

```cpp
  // The selected rows (or the active one) to just before `before`.
  auto MoveSelectedRows(Editor &editor, I32 before) -> void;
```

```cpp
auto TableView::MoveSelectedRows(Editor &editor, I32 before) -> void
{
  if (editor.read_only) return;
  Sel s = this->Selection();
  I32 first = this->sel_mode == SelMode::ROWS ? s.row0 : this->active_row;
  I32 count = this->sel_mode == SelMode::ROWS ? s.row1 - s.row0 + 1 : 1;
  before = std::clamp(before, this->FirstDataRow(), this->index.RowCount());
  std::vector<LspTextEdit> edits = CsvMoveRows(this->index, editor.buffer, first, count, before);
  if (edits.empty()) return;
  editor.ApplyEditsAsOneStep(std::move(edits));
  this->index.Sync(editor.buffer);
  // The selection moves with the rows.
  I32 new_first = before < first ? before : before - count;
  this->anchor_row += new_first - first;
  this->active_row += new_first - first;
  this->EnsureVisible(this->active_row, this->active_col);
}
```

Keys (navigation switch): before the plain `SDLK_UP`/`SDLK_DOWN` cases, check Alt:

```cpp
    case SDLK_UP:
      if (event.key.mod & SDL_KMOD_ALT) {
        Sel s = this->Selection();
        I32 top = this->sel_mode == SelMode::ROWS ? s.row0 : this->active_row;
        if (top > this->FirstDataRow()) this->MoveSelectedRows(editor, top - 1);
        return true;
      }
      this->MoveActive(-1, 0, shift);
      return true;
    case SDLK_DOWN:
      if (event.key.mod & SDL_KMOD_ALT) {
        Sel s = this->Selection();
        I32 bottom = this->sel_mode == SelMode::ROWS ? s.row1 : this->active_row;
        if (bottom + 1 < this->index.RowCount()) this->MoveSelectedRows(editor, bottom + 2);
        return true;
      }
      this->MoveActive(1, 0, shift);
      return true;
```

- [ ] **Step 4: Run tests** — `--test=move_rows` PASS (both).

- [ ] **Step 5: Commit**

```bash
git add src/TextEngine/CsvEdits.hpp src/TextEngine/CsvEdits.cpp src/TextEngine/TableView.hpp src/TextEngine/TableView.cpp tests/test_csv.cpp tests/test_table_view.cpp
git commit -m "table view: move rows with Alt+Up/Down

Co-Authored-By: Claude Opus 5.5 <noreply@anthropic.com>"
```

### Task 14: Drag rows by their numbers, PR 4

**Files:**
- Modify: `src/TextEngine/TableView.hpp/.cpp`
- Test: `tests/test_table_view.cpp`

**Interfaces:**
- Produces (`TableView`): `I32 drop_before = -1; Vector2f drag_from = {}, drag_at = {}; bool drag_moved = false;`

- [ ] **Step 1: Write the failing test**

```cpp
void test_table_drag_rows()
{
  TableFixture f("h\n1\n2\n3\n4\n");
  TableView &tv = f.tv();
  tv.SetHeader(true);
  f.Draw();
  F32 gx = f.ed.rect.x + 2;
  tv.SelectRows(1, false);
  Vector2f from = {gx, f.CellCenter(1, 0).y};
  Rect row4 = tv.CellRect(4, 0);
  Vector2f to = {gx, row4.y + row4.h * 0.9f};          // low in row 4: before row 5 (the end)
  f.Mouse(SDL_EVENT_MOUSE_BUTTON_DOWN, SDL_BUTTON_LEFT, from);
  f.Mouse(SDL_EVENT_MOUSE_MOTION, SDL_BUTTON_LEFT, {gx, from.y + 10});
  f.Mouse(SDL_EVENT_MOUSE_MOTION, SDL_BUTTON_LEFT, to);
  assert(tv.drop_before == 5);
  f.Mouse(SDL_EVENT_MOUSE_BUTTON_UP, SDL_BUTTON_LEFT, to);
  assert(f.Text() == "h\n2\n3\n4\n1\n");
  assert(tv.sel_mode == TableView::SelMode::ROWS && tv.Selection().row0 == 4);

  // A click without moving just selects.
  f.Click({gx, f.CellCenter(2, 0).y});
  assert(f.Text() == "h\n2\n3\n4\n1\n" && tv.Selection().row0 == 2);

  // Not above the header.
  tv.SelectRows(2, false);
  f.Mouse(SDL_EVENT_MOUSE_BUTTON_DOWN, SDL_BUTTON_LEFT, {gx, f.CellCenter(2, 0).y});
  f.Mouse(SDL_EVENT_MOUSE_MOTION, SDL_BUTTON_LEFT, {gx, f.ed.rect.y + 2});
  assert(tv.drop_before >= 1);
  f.Mouse(SDL_EVENT_MOUSE_BUTTON_UP, SDL_BUTTON_LEFT, {gx, f.ed.rect.y + 2});
  assert(f.Text().rfind("h\n", 0) == 0);
}
REGISTER_TEST(test_table_drag_rows);
```

- [ ] **Step 2: Run to verify failure** — expected: `no member named 'drop_before'`.

- [ ] **Step 3: Implement** — `TableView.hpp` (public):

```cpp
  I32 drop_before = -1;     // while dragging rows: where they'd land
  Vector2f drag_from = {}, drag_at = {};
  bool drag_moved = false;  // past the 4 px that make a press a drag
```

In `Event`'s left-button `ROW` case, before selecting:

```cpp
    case TableHit::Kind::ROW: {
      Sel s = this->Selection();
      bool in_rows = this->sel_mode == SelMode::ROWS && hit.row >= s.row0 && hit.row <= s.row1;
      if (in_rows && !shift && !editor.read_only) {
        this->drag = Drag::MOVE_ROWS;
        this->drag_from = this->drag_at = at;
        this->drag_moved = false;
        this->drop_before = -1;
      } else {
        this->SelectRows(hit.row, shift);
        this->drag = Drag::SELECT;
      }
      break;
    }
```

A helper (private) for the drop position, used by motion and by `Draw`'s auto-scroll:

```cpp
auto TableView::DropBeforeAt(F32 y) const -> I32
{
  Vector2f o = this->CellsOrigin();
  I32 d = (I32)std::lround((y - o.y + this->scroll.y) / this->row_h);
  return std::clamp(this->FirstDataRow() + d, this->FirstDataRow(), this->index.RowCount());
}
```

(declare `auto DropBeforeAt(F32 y) const -> I32;` in the private section). Motion:

```cpp
    if (this->drag == Drag::MOVE_ROWS) {
      this->drag_at = {event.motion.x, event.motion.y};
      F32 dx = this->drag_at.x - this->drag_from.x, dy = this->drag_at.y - this->drag_from.y;
      if (dx * dx + dy * dy > 16) this->drag_moved = true;
      if (this->drag_moved) this->drop_before = this->DropBeforeAt(this->drag_at.y);
      return true;
    }
```

Button-up, before resetting `drag`:

```cpp
    if (this->drag == Drag::MOVE_ROWS) {
      if (this->drag_moved && this->drop_before >= 0) {
        this->MoveSelectedRows(editor, this->drop_before);
      } else {
        TableHit hit = this->HitTest({event.button.x, event.button.y});
        if (hit.kind == TableHit::Kind::ROW) this->SelectRows(hit.row, false);  // a click: just select
      }
      this->drop_before = -1;
    }
```

`Draw`: while `drag == MOVE_ROWS && drag_moved`, auto-scroll near the edges and draw the drop line:

```cpp
  if (this->drag == Drag::MOVE_ROWS && this->drag_moved) {
    if (this->drag_at.y < o.y + this->row_h) this->scroll.y -= this->row_h / 3;
    if (this->drag_at.y > view.y + view.h - this->row_h) this->scroll.y += this->row_h / 3;
    this->drop_before = this->DropBeforeAt(this->drag_at.y);
    F32 y = o.y + (this->drop_before - this->FirstDataRow()) * this->row_h - this->scroll.y;
    gfx.BeginClip(view);
    gfx.AddRect(Th(0x5E9BFFFF), {view.x, y - 1, view.w, 2});
    gfx.EndClip();
  }
```

(place the auto-scroll before the scroll clamp and the line after the cells; the test's `Draw()` after each motion keeps `drop_before` consistent).

- [ ] **Step 4: Run tests, full suite, ASan** — all PASS; 0 failed; ASan clean.

- [ ] **Step 5: In-app check** (Xvfb): select rows by their numbers, drag them down past the visible area (auto-scroll), drop; drag a multi-line row; Ctrl+Z restores; Alt+Up/Down.

- [ ] **Step 6: Commit and PR 4**

```bash
git add src/TextEngine/TableView.hpp src/TextEngine/TableView.cpp tests/test_table_view.cpp
git commit -m "table view: drag rows by their numbers

Co-Authored-By: Claude Opus 5.5 <noreply@anthropic.com>"
gh pr create --base feature/csv-table-view-3 --title "table view 4/4: moving rows" --body "<Problem / Change / Testing>"
```

Merging the stack: retarget each PR to `main` before merging it (memory `stacked-pr-merging`).
