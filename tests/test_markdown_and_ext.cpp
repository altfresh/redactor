#include "test_common.hpp"
#include "Ext/Treesitter.hpp"
#include "Ext/HighlightScopes.hpp"
#include "TextEngine/Buffer.hpp"
#include "TextEngine/FoldDetector.hpp"
#include "TextEngine/MdTableParser.hpp"
#include <cassert>
#include <string>
#include <vector>
#include <set>

void test_treesitter_sync_edits()
{
  HighlightScopes hl;
  TreeSitter ts(TreeSitter::Language::CPP);

  Buffer buf;
  buf.Insert({0, 0}, "int main() {\n    return 0;\n}\n");

  // Initial parse
  ts.Reparse(hl, buf);
  assert(ts.tree != nullptr);
  auto segments_initial = ts.GetSegments();
  assert(!segments_initial.empty());

  // Incremental insert: add variable declaration
  std::string inserted_text = "    int x = 42;\n";
  BufferCurs edit_from = {1, 0};
  BufferCurs edit_to = buf.Insert(edit_from, inserted_text);

  TextEdit insert_edit = {
    .kind = TextEdit::Kind::INSERT,
    .range = {edit_from, edit_to},
    .value = inserted_text
  };

  ts.Edit(hl, buf, insert_edit);
  assert(ts.tree != nullptr);
  auto segments_after_insert = ts.GetSegments();
  assert(segments_after_insert.size() >= segments_initial.size());

  // Incremental remove: remove the inserted line
  BufferRange remove_range = {edit_from, edit_to};
  buf.Remove(remove_range);

  TextEdit remove_edit = {
    .kind = TextEdit::Kind::REMOVE,
    .range = remove_range,
    .value = inserted_text
  };

  ts.Edit(hl, buf, remove_edit);
  assert(ts.tree != nullptr);
  auto segments_after_remove = ts.GetSegments();
  assert(!segments_after_remove.empty());
}
REGISTER_TEST(test_treesitter_sync_edits);

void test_html_highlighting()
{
  HighlightScopes hl;
  hl.Register("editor.scope.tag", {0xFF7777FF});
  hl.Register("editor.scope.attribute", {0x77FFFFFF});
  hl.Register("editor.scope.string", {0xFFFF77FF});
  hl.Register("editor.scope.comment", {0x888888FF});

  TreeSitter ts(TreeSitter::Language::HTML);

  Buffer buf;
  buf.Insert({0, 0}, "<!DOCTYPE html>\n<html>\n<head>\n  <title>Test</title>\n</head>\n<body>\n  <div id=\"app\" class=\"main\">\n    <!-- greeting -->\n    <h1>Hello World</h1>\n  </div>\n</body>\n</html>\n");

  ts.Reparse(hl, buf);
  assert(ts.tree != nullptr);

  auto segments = ts.GetSegments();
  assert(!segments.empty());

  bool found_tag_color = false;
  bool found_attribute_color = false;
  for (const auto &line : segments) {
    for (const auto &seg : line.segments) {
      if (seg.color == 0xFF7777FF) found_tag_color = true;
      if (seg.color == 0x77FFFFFF) found_attribute_color = true;
    }
  }

  assert(found_tag_color);
  assert(found_attribute_color);
}
REGISTER_TEST(test_html_highlighting);

void test_collapsible_sections()
{
  // Brace-based fold detection (C++/JS style)
  {
    Buffer buf;
    buf.Insert({}, "void foo() {\n  int x = 1;\n  int y = 2;\n}\n");
    auto folds = DetectFoldRanges(buf);
    bool found = false;
    for (const auto &fr : folds) {
      if (fr.start_line == 0 && fr.end_line == 3) { found = true; break; }
    }
    assert(found && "brace fold from line 0 to 3");
  }

  // Markdown heading fold
  {
    Buffer buf;
    buf.Insert({}, "# Section 1\n\nSome text here.\nMore text.\n\n## Subsection\n\nSub content.\n\n# Section 2\n\nAnother section.\n");
    auto folds = DetectFoldRanges(buf);

    // Section 1 should fold from line 0 to before "# Section 2"
    bool found_h1 = false;
    for (const auto &fr : folds) {
      if (fr.start_line == 0 && fr.end_line >= 7) { found_h1 = true; break; }
    }
    assert(found_h1 && "h1 fold from line 0");

    // Section 2 should fold from its heading to end
    bool found_h1_2 = false;
    for (const auto &fr : folds) {
      if (fr.start_line == 9) { found_h1_2 = true; break; }
    }
    assert(found_h1_2 && "second h1 fold at line 9");
  }

  // IsLineFolded logic: lines inside a folded range should be hidden
  {
    FoldRange fr { 2, 6 };
    std::vector<FoldRange> ranges = { fr };
    std::set<I32> folded = { 2 };

    auto is_hidden = [&](I32 line) -> bool {
      for (const auto &r : ranges) {
        if (folded.count(r.start_line) && line > r.start_line && line <= r.end_line)
          return true;
      }
      return false;
    };

    assert(!is_hidden(2));  // start line always visible
    assert(is_hidden(3));
    assert(is_hidden(6));
    assert(!is_hidden(7));
    assert(!is_hidden(1));
  }
}
REGISTER_TEST(test_collapsible_sections);

void test_md_table_embed()
{
  // Basic GFM pipe table
  {
    const char *md =
      "| Name   | Age |\n"
      "|--------|-----|\n"
      "| Alice  | 30  |\n"
      "| Bob    | 25  |\n";

    Buffer buf;
    buf.Insert({}, md);
    auto tables = ParseMdTables(buf);
    assert(tables.size() == 1);
    const auto &t = tables[0];
    assert(t.start_line == 0);
    assert(t.end_line == 3);
    assert(t.table.rows == 3); // header + 2 data rows
    assert(t.table.cols == 2);
    assert(t.table.Get(0, 0) == "Name");
    assert(t.table.Get(1, 0) == "Age");
    assert(t.table.Get(0, 1) == "Alice");
    assert(t.table.Get(1, 1) == "30");
    assert(t.table.Get(0, 2) == "Bob");
    assert(t.table.Get(1, 2) == "25");
  }

  // Table embedded in surrounding text
  {
    const char *md =
      "Some intro text\n"
      "\n"
      "| Col1 | Col2 | Col3 |\n"
      "|------|------|------|\n"
      "| A    | B    | C    |\n"
      "\n"
      "Some trailing text\n";

    Buffer buf;
    buf.Insert({}, md);
    auto tables = ParseMdTables(buf);
    assert(tables.size() == 1);
    const auto &t = tables[0];
    assert(t.start_line == 2);
    assert(t.end_line == 4);
    assert(t.table.rows == 2); // header + 1 data row
    assert(t.table.cols == 3);
    assert(t.table.Get(0, 0) == "Col1");
    assert(t.table.Get(2, 1) == "C");
  }

  // Multiple tables in one document
  {
    const char *md =
      "| A | B |\n"
      "|---|---|\n"
      "| 1 | 2 |\n"
      "\n"
      "| X | Y | Z |\n"
      "|---|---|---|\n"
      "| 7 | 8 | 9 |\n";

    Buffer buf;
    buf.Insert({}, md);
    auto tables = ParseMdTables(buf);
    assert(tables.size() == 2);
    assert(tables[0].table.cols == 2);
    assert(tables[1].table.cols == 3);
    assert(tables[1].table.Get(2, 1) == "9");
  }

  // No table (header without separator) should produce no blocks
  {
    const char *md =
      "| A | B |\n"
      "| C | D |\n";

    Buffer buf;
    buf.Insert({}, md);
    auto tables = ParseMdTables(buf);
    assert(tables.empty());
  }

  // Table with no data rows
  {
    const char *md =
      "| X | Y |\n"
      "|---|---|\n";

    Buffer buf;
    buf.Insert({}, md);
    auto tables = ParseMdTables(buf);
    assert(tables.size() == 1);
    assert(tables[0].table.rows == 1); // header only
    assert(tables[0].start_line == 0);
    assert(tables[0].end_line == 1);
  }
}
REGISTER_TEST(test_md_table_embed);

void test_rich_markdown()
{
  // Verify ByteOffsetToCursor roundtrip
  {
    Buffer buf;
    buf.Insert({}, "# Hello\n\nSome *italic* and **bold** text.\n\n> Blockquote line\n\n---\n");

    // Test roundtrip for a few known positions
    // Line 0 "# Hello" — byte 0 should map to {0, 0}
    BufferCurs c0 = buf.ByteOffsetToCursor(0);
    assert(c0.line == 0 && c0.column == 0);

    // "# Hello\n" = 8 bytes → byte 8 starts line 1 (empty)
    BufferCurs c1 = buf.ByteOffsetToCursor(8);
    assert(c1.line == 1);

    // Verify CursorToByteOffset is the inverse of ByteOffsetToCursor for a range
    for (int i = 0; i < (int)buf.GetWholeRange().to.line; i++) {
      BufferCurs curs = {i, 0};
      U64 byte_off = buf.CursorToByteOffset(curs);
      BufferCurs roundtrip = buf.ByteOffsetToCursor(byte_off);
      assert(roundtrip.line == i);
      assert(roundtrip.column == 0);
    }
  }
}
REGISTER_TEST(test_rich_markdown);
