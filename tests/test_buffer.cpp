#include "test_common.hpp"
#include "TextEngine/Buffer.hpp"
#include "TextEngine/TextEngine.hpp"
#include "TextEngine/DocDetect.hpp"
#include "Ext/HighlightScopes.hpp"
#include "Basics/Utf8.hpp"
#include <cassert>
#include <string>
#include <string_view>
#include <vector>

void test_buffer()
{
  Buffer buf;
  
  // Test 1: Insert into empty buffer
  BufferCurs curs = {0, 0};
  curs = buf.Insert(curs, "Hello");
  assert(buf.lines.size() == 1);
  assert(buf.GetRange(buf.GetWholeRange()) == "Hello");
  assert(curs.line == 0 && curs.column == 5);

  // Test 2: Insert newline
  curs = buf.Insert(curs, "\nWorld");
  assert(buf.lines.size() == 2);
  assert(buf.GetRange(buf.GetWholeRange()) == "Hello\nWorld");
  assert(curs.line == 1 && curs.column == 5);

  // Test 3: Insert between
  curs = {0, 5};
  curs = buf.Insert(curs, " Beautiful");
  assert(buf.lines.size() == 2);
  assert(buf.GetRange(buf.GetWholeRange()) == "Hello Beautiful\nWorld");

  // Test 4: Delete
  BufferCurs del_from = {0, 5};
  BufferCurs del_to = {0, 15};
  curs = buf.Remove({del_from, del_to});
  assert(buf.GetRange(buf.GetWholeRange()) == "Hello\nWorld");
  assert(curs.line == 0 && curs.column == 5);

  // Test 5: Delete across lines
  del_from = {0, 3};
  del_to = {1, 2};
  curs = buf.Remove({del_from, del_to});
  assert(buf.GetRange(buf.GetWholeRange()) == "Helrld");
  assert(buf.lines.size() == 1);
  assert(curs.line == 0 && curs.column == 3);
}
REGISTER_TEST(test_buffer);

void test_word_wrapping()
{
  Buffer buf;
  buf.Insert({0, 0}, "The quick brown fox jumps over the lazy dog. A very long sentence that wraps across lines.");

  HighlightScopes hl;
  std::vector<TextLine> lines;

  TextViewInfo view_no_wrap {
    .font_id = "font.code",
    .scroll = 0,
    .scroll_x = 0,
    .view_box = {0, 0, 800, 600},
    .buffer = buf,
    .cursor_a = {0, 0},
    .cursor_b = {0, 0},
    .is_focused = true,
    .word_wrap = false,
    .hl = hl,
    .lines = lines
  };

  TextViewInfo view_wrapped {
    .font_id = "font.code",
    .scroll = 0,
    .scroll_x = 0,
    .view_box = {0, 0, 800, 600},
    .buffer = buf,
    .cursor_a = {0, 0},
    .cursor_b = {0, 0},
    .is_focused = true,
    .word_wrap = true,
    .hl = hl,
    .lines = lines
  };

  assert(!view_no_wrap.word_wrap);
  assert(view_wrapped.word_wrap);

  GfxBuffer dummy_buffer = {};
  GfxBuilder gfx = GfxBuilder::Begin(&dummy_buffer);
  ResourcePack res;
  view_wrapped.Draw(gfx, res);
  assert(view_wrapped.Height(res) > 0);
  dummy_buffer.Destroy();
}
REGISTER_TEST(test_word_wrapping);

// The widest-line measurement shapes every line of the buffer, so it must not be
// redone each frame: TextViewInfo is rebuilt every frame, and before the cache
// moved to the Editor a 20,000-line file cost ~190 ms per frame (a fraction of
// a millisecond now that only edits invalidate it).
void test_max_line_width_cache()
{
  Buffer buf;
  buf.Insert({0, 0}, "aa\nbbbbbb\ncc");

  HighlightScopes hl;
  std::vector<TextLine> lines;
  ResourcePack res;  // empty pack: GetTextSize falls back to 8 px per byte
  MaxLineWidthCache cache;

  auto make_view = [&](MaxLineWidthCache *shared) {
    return TextViewInfo {
      .font_id = "font.code",
      .scroll = 0,
      .scroll_x = 0,
      .view_box = {0, 0, 800, 600},
      .buffer = buf,
      .cursor_a = {0, 0},
      .cursor_b = {0, 0},
      .is_focused = true,
      .hl = hl,
      .lines = lines,
      .max_line_width_cache = shared,
    };
  };

  // 1. Correct: the widest line is "bbbbbb".
  assert(make_view(&cache).MaxLineWidth(res) == 48.0f);
  assert(cache.valid);

  // 2. Reused by a brand-new TextViewInfo (as every frame builds). Changing a
  //    line behind the buffer's back doesn't bump its revision, so a view that
  //    shares the cache still sees the old width while one without it measures
  //    the real text.
  buf.lines[0].data = std::string(20, 'x');
  assert(make_view(&cache).MaxLineWidth(res) == 48.0f);
  assert(make_view(nullptr).MaxLineWidth(res) == 160.0f);

  // 3. Insert and Remove invalidate it.
  buf.Insert({0, 0}, "y");
  assert(make_view(&cache).MaxLineWidth(res) == 168.0f);
  buf.Remove({{0, 0}, {0, 21}});
  assert(make_view(&cache).MaxLineWidth(res) == 48.0f);

  // 4. Revisions are unique per buffer and per edit, so a buffer moved into the
  //    same slot can never be mistaken for the one that was cached.
  U64 before = buf.revision;
  buf.Insert({0, 0}, "z");
  assert(buf.revision != before);
  Buffer other;
  assert(other.revision != buf.revision);
}
REGISTER_TEST(test_max_line_width_cache);

void test_utf8_and_buffer_edge_cases()
{
  // 1. Multi-byte UTF-8 character metrics and iteration
  std::string utf8_sample = "Hello 🚀 Мир 中文!";
  std::string_view sv = utf8_sample;
  
  int r1 = Utf8::Next(sv);
  assert(r1 == 'H');

  // Count runes in utf8_sample
  sv = utf8_sample;
  int rune_count = 0;
  while (!sv.empty()) {
    Utf8::Next(sv);
    rune_count++;
  }
  // "Hello " (6) + "🚀" (1) + " " (1) + "Мир" (3) + " " (1) + "中文" (2) + "!" (1) = 15 runes
  assert(rune_count == 15);

  // 2. Buffer UTF-8 insert & remove
  Buffer buf;
  buf.Insert({0, 0}, utf8_sample);
  assert(buf.lines.size() == 1);
  assert(buf.GetRange(buf.GetWholeRange()) == utf8_sample);

  // 3. Byte offset roundtrip on multi-byte text
  U64 total_bytes = utf8_sample.size();
  BufferCurs end_curs = buf.ByteOffsetToCursor(total_bytes);
  assert(end_curs.line == 0);
  assert(end_curs.column == rune_count);

  U64 roundtrip_bytes = buf.CursorToByteOffset(end_curs);
  assert(roundtrip_bytes == total_bytes);

  // 4. Line ending and indentation detection via DocDetect
  std::string crlf_text = "line1\r\n  line2\r\n  line3\r\n";
  DocInfo doc_crlf = DocDetect(crlf_text);
  assert(doc_crlf.line_ending == DocLineEndings::CRLF);
  assert(doc_crlf.indent_style == DocIndentStyle::SPACES);
  assert(doc_crlf.indent_size == 2);

  std::string lf_tabs_text = "line1\n\tline2\n\tline3\n";
  DocInfo doc_lf_tabs = DocDetect(lf_tabs_text);
  assert(doc_lf_tabs.line_ending == DocLineEndings::LF);
  assert(doc_lf_tabs.indent_style == DocIndentStyle::TABS);

  // 5. Binary file detection
  std::string binary_data("PK\x03\x04\x00\x00\x00\x00\x08\x00", 10);
  DocInfo doc_bin = DocDetect(binary_data);
  assert(doc_bin.type == DocType::BINARY);

  DocInfo doc_txt = DocDetect("Just plain text with some code.");
  assert(doc_txt.type == DocType::TEXT);
}
REGISTER_TEST(test_utf8_and_buffer_edge_cases);

void test_buffer_multiline_ops_and_perf()
{
  Buffer buf;
  // 1. Insert 500 lines
  std::string large_text;
  for (int i = 0; i < 500; i++) {
    large_text += "Line " + std::to_string(i) + ": const int value = " + std::to_string(i * 10) + ";\n";
  }
  buf.Insert({0, 0}, large_text);
  assert(buf.lines.size() >= 500);

  // 2. Remove multi-line range: from line 100 col 0 to line 350 col 0 (250 lines)
  BufferCurs rem_curs = buf.Remove({{100, 0}, {350, 0}});
  assert(rem_curs.line == 100 && rem_curs.column == 0);
  assert(buf.lines.size() == 251); // 501 - 250 = 251

  // Verify line 99 is still line 99 and line 100 is the old line 350
  std::string line_99 = buf.GetRange({{99, 0}, {99, 6}});
  assert(line_99 == "Line 9");
  std::string line_100 = buf.GetRange({{100, 0}, {100, 8}});
  assert(line_100 == "Line 350");

  // 3. Fast GetRange across 100 lines
  std::string range_text = buf.GetRange({{50, 0}, {150, 0}});
  assert(!range_text.empty());
  assert(range_text.find("Line 50:") != std::string::npos);

  // 4. Bulk insert with special characters (tabs, newlines)
  BufferCurs curs = buf.Insert({10, 0}, "\t// indented comment\n\t\tint inner_val = 1;\n");
  assert(curs.line == 12);
  assert(buf.lines.size() == 253);

  // 5. Delete entire remaining buffer
  buf.Remove(buf.GetWholeRange());
  assert(buf.lines.size() == 1);
  assert(buf.GetRange(buf.GetWholeRange()) == "");
}
REGISTER_TEST(test_buffer_multiline_ops_and_perf);
