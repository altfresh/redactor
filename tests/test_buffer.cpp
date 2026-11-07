#include "test_common.hpp"
#include "TextEngine/Buffer.hpp"
#include "TextEngine/TextEngine.hpp"
#include "TextEngine/Tabs.hpp"
#include "TextEngine/DocDetect.hpp"
#include "TextEngine/MergeConflict.hpp"
#include "Ext/HighlightScopes.hpp"
#include "Basics/Utf8.hpp"
#include "TextEngine/TxtActionLog.hpp"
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

// The text before and after a cursor on its line. A cursor outside the buffer is
// clamped into it first, so one past the last line has the whole last line before it.
void test_pre_and_post_range()
{
  Buffer buf;
  buf.Insert({0, 0}, "abc\nde");

  assert(buf.GetRange(buf.GetPreRange({0, 1})) == "a");
  assert(buf.GetRange(buf.GetPostRange({0, 1})) == "bc");
  assert(buf.GetRange(buf.GetPreRange({0, 9})) == "abc");
  assert(buf.GetRange(buf.GetPreRange({5, 1})) == "de");
  assert(buf.GetRange(buf.GetPostRange({5, 1})) == "");

  BufferRange pre = buf.GetPreRange({5, 1});
  assert(pre.from.line == 1 && pre.from.column == 0);
  assert(pre.to.line == 1 && pre.to.column == 2);
}
REGISTER_TEST(test_pre_and_post_range);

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

  // 2. Reused by a brand-new TextViewInfo (as every frame builds). Change a line
  //    without bumping the buffer's revision (resetting its cached width, as Buffer
  //    does when it edits a line): a view that shares the cache still gets the
  //    old widest width, while one without it measures the real text.
  buf.lines[0].data = std::string(20, 'x');
  buf.lines[0].width = -1;
  assert(make_view(&cache).MaxLineWidth(res) == 48.0f);
  assert(make_view(nullptr).MaxLineWidth(res) == 160.0f);

  // 3. Insert and Remove invalidate it.
  buf.Insert({0, 0}, "y");
  assert(make_view(&cache).MaxLineWidth(res) == 168.0f);
  buf.Remove({{0, 0}, {0, 21}});
  assert(make_view(&cache).MaxLineWidth(res) == 48.0f);

  // 4. After an edit only the lines Buffer touched are measured again. Shorten
  //    line 1 behind the buffer's back: its cached width (48) survives an edit to
  //    line 0, because a full re-measure would have made the widest line "xaa" (24).
  Buffer per_line;
  per_line.Insert({0, 0}, "aa\nbbbbbb\ncc");
  MaxLineWidthCache c2;
  auto view_of = [&](Buffer &b, MaxLineWidthCache *shared) {
    return TextViewInfo {
      .font_id = "font.code", .scroll = 0, .scroll_x = 0, .view_box = {0, 0, 800, 600},
      .buffer = b, .cursor_a = {0, 0}, .cursor_b = {0, 0}, .is_focused = true,
      .hl = hl, .lines = lines, .max_line_width_cache = shared,
    };
  };
  assert(view_of(per_line, &c2).MaxLineWidth(res) == 48.0f);
  per_line.lines[1].data = "b";
  per_line.Insert({0, 0}, "x");
  assert(view_of(per_line, &c2).MaxLineWidth(res) == 48.0f);   // line 1 was not re-measured
  per_line.Remove({{1, 0}, {1, 1}});                           // now Buffer touches line 1
  assert(view_of(per_line, &c2).MaxLineWidth(res) == 24.0f);   // "xaa"

  // 5. Revisions are unique per buffer and per edit, so a buffer moved into the
  //    same slot can never be mistaken for the one that was cached.
  U64 before = buf.revision;
  buf.Insert({0, 0}, "z");
  assert(buf.revision != before);
  Buffer other;
  assert(other.revision != buf.revision);
}
REGISTER_TEST(test_max_line_width_cache);

// The cached widest-line value has to stay right through any sequence of edits,
// including the ones that split and join lines: apply thousands of random inserts
// and removes and compare against measuring every line from scratch each time. A
// missed cache reset anywhere in Buffer shows up as a stale width here.
void test_max_line_width_survives_random_edits()
{
  Buffer buf;
  HighlightScopes hl;
  std::vector<TextLine> lines;
  ResourcePack res;  // empty pack: a line is 8 px per byte
  MaxLineWidthCache cache;

  auto widest = [&]() {
    TextViewInfo view {
      .font_id = "font.code", .scroll = 0, .scroll_x = 0, .view_box = {0, 0, 800, 600},
      .buffer = buf, .cursor_a = {0, 0}, .cursor_b = {0, 0}, .is_focused = true,
      .hl = hl, .lines = lines, .max_line_width_cache = &cache,
    };
    return view.MaxLineWidth(res);
  };
  auto brute_force = [&]() {
    F32 w = 0;
    for (const BufferLine &l : buf.lines) w = std::max(w, (F32)TabsExpand(l.data, 0, res.tab_width).size() * 8.0f);
    return w;
  };

  U32 seed = 12345;
  auto rnd = [&](U32 n) { seed = seed * 1664525u + 1013904223u; return (seed >> 8) % n; };
  auto random_cursor = [&]() {
    int line = (int)rnd((U32)buf.lines.size());
    int col = (int)rnd((U32)buf.lines[line].length + 1);
    return BufferCurs{line, col};
  };
  const char *pieces[] = {"a", "xyz", "\n", "one\ntwo", "  ", "long text here", "\n\n", "q", "\t", "a\tb\nc"};

  buf.Insert({0, 0}, "seed line\nsecond\nthird one is longer");
  assert(widest() == brute_force());

  for (int step = 0; step < 4000; step++) {
    if (rnd(3) != 0) {
      buf.Insert(random_cursor(), pieces[rnd(10)]);
    } else {
      BufferCurs a = random_cursor(), b = random_cursor();
      if (Buffer::CursorCmp(a, b) > 0) std::swap(a, b);
      buf.Remove({a, b});
    }
    assert(widest() == brute_force());
  }
}
REGISTER_TEST(test_max_line_width_survives_random_edits);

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
  // Insert gives back the cursor after the text, in code points: past the
  // rocket, not past its 4 bytes.
  BufferCurs after = buf.Insert({0, 7}, "x\n\xC3\xA9y");
  assert(after.line == 1 && after.column == 2);
  after = buf.Insert({0, 7}, "z");
  assert(after.line == 0 && after.column == 8);
  buf.Remove({{0, 7}, {1, 2}});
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

void test_merge_conflict_detection()
{
  // 1. A single well-formed conflict block
  Buffer buf;
  buf.Insert({}, "line1\n<<<<<<< HEAD\nours line\n=======\ntheirs line\n>>>>>>> feature\nline2\n");
  auto blocks = DetectConflictBlocks(buf);
  assert(blocks.size() == 1);
  assert(blocks[0].start_line == 1);
  assert(blocks[0].base_marker_line == -1); // not a diff3 block
  assert(blocks[0].sep_line == 3);
  assert(blocks[0].end_line == 5);
  assert(blocks[0].ours_label == "HEAD");
  assert(blocks[0].theirs_label == "feature");
  assert(blocks[0].OursEnd() == blocks[0].sep_line);
  assert(blocks[0].Contains(1));
  assert(blocks[0].Contains(3));
  assert(blocks[0].Contains(5));
  assert(!blocks[0].Contains(0));
  assert(!blocks[0].Contains(6));

  // 2. No markers at all
  Buffer clean;
  clean.Insert({}, "just\nsome\ntext\n");
  assert(DetectConflictBlocks(clean).empty());

  // 3. Two separate blocks in one file
  Buffer two;
  two.Insert({}, "<<<<<<< HEAD\na\n=======\nb\n>>>>>>> br1\nmiddle\n<<<<<<< HEAD\nc\n=======\nd\n>>>>>>> br2\n");
  auto two_blocks = DetectConflictBlocks(two);
  assert(two_blocks.size() == 2);
  assert(two_blocks[0].theirs_label == "br1");
  assert(two_blocks[1].theirs_label == "br2");

  // 4. Malformed: "<<<<<<<" with no matching "=======" / ">>>>>>>" before
  // EOF is simply not reported, rather than producing a bogus block.
  Buffer malformed;
  malformed.Insert({}, "<<<<<<< HEAD\nours only, no end\n");
  assert(DetectConflictBlocks(malformed).empty());

  // 5. A stray "<<<<<<<" (re)starts scanning at the newest marker instead
  // of nesting or getting confused.
  Buffer nested;
  nested.Insert({}, "<<<<<<< first\nstuff\n<<<<<<< second\nours\n=======\ntheirs\n>>>>>>> br\n");
  auto nested_blocks = DetectConflictBlocks(nested);
  assert(nested_blocks.size() == 1);
  assert(nested_blocks[0].start_line == 2);
  assert(nested_blocks[0].ours_label == "second");

  // 6. diff3-style block ("|||||||" introduces the common-ancestor section
  // between "ours" and "======="); OursEnd() stops before it rather than
  // at sep_line.
  Buffer diff3;
  diff3.Insert({}, "before\n<<<<<<< HEAD\nours line\n||||||| merged common ancestors\nbase line\n=======\ntheirs line\n>>>>>>> feature\nafter\n");
  auto diff3_blocks = DetectConflictBlocks(diff3);
  assert(diff3_blocks.size() == 1);
  assert(diff3_blocks[0].start_line == 1);
  assert(diff3_blocks[0].base_marker_line == 3);
  assert(diff3_blocks[0].sep_line == 5);
  assert(diff3_blocks[0].end_line == 7);
  assert(diff3_blocks[0].OursEnd() == 3);
  assert(diff3_blocks[0].ours_label == "HEAD");
  assert(diff3_blocks[0].theirs_label == "feature");

  // 7. A "|||||||" line seen before any "<<<<<<<" has opened a block is
  // just ordinary text, not a base marker.
  Buffer stray_base;
  stray_base.Insert({}, "||||||| not a conflict\njust text\n");
  assert(DetectConflictBlocks(stray_base).empty());
}
REGISTER_TEST(test_merge_conflict_detection);

// Bytes that aren't UTF-8 (Latin-1 text, cut-off sequences) are one column
// each, shown as U+FFFD, and every helper agrees on that (#235): no hang on a
// stray continuation byte, and columns map back to the same bytes.
void test_utf8_invalid_bytes_are_one_column_each()
{
  const char *latin1_copy = "copyright \xA9 2024";       // stray continuation byte
  assert(Utf8::LengthCStr(latin1_copy) == 16);
  assert(Utf8::GlyphLength("\xA9x") == 1);
  assert(Utf8::GlyphLength("\xE9,o") == 1);              // a lead byte without its continuations
  assert(Utf8::GlyphLength("\xE2\x82") == 1);            // cut off at the end
  assert(Utf8::GlyphLength("\xFF") == 1);
  assert(Utf8::GlyphLength("\xC3\xA9") == 2);            // é, valid
  assert(Utf8::GlyphLength("\xF0\x9F\x98\x80") == 4);    // 😀, valid
  assert(Utf8::Length(std::string_view("\xE2\x82\xAC", 2)) == 2);  // € cut by the view: 2 bytes, 2 columns

  std::string_view v = "\xA9\xE9,\xC3\xA9";
  assert(Utf8::Next(v) == 0xFFFD && v.size() == 4);
  assert(Utf8::Next(v) == 0xFFFD && v.size() == 3);
  assert(Utf8::Next(v) == ',' && v.size() == 2);
  assert(Utf8::Next(v) == 0xE9 && v.empty());

  Buffer buf;
  buf.Insert({0, 0}, latin1_copy);
  assert(buf.LineLength(0) == 16);
  assert(buf.GetRange({{0, 10}, {0, 11}}) == "\xA9");

  Buffer csv;
  csv.Insert({0, 0}, "Caf\xE9,old,z");
  assert(csv.LineLength(0) == 10);
  assert(csv.GetRange(csv.GetWholeRange()) == "Caf\xE9,old,z");
  assert(csv.GetRange({{0, 4}, {0, 5}}) == ",");
  csv.Remove({{0, 5}, {0, 8}});
  csv.Insert({0, 5}, "new");
  assert(csv.GetRange(csv.GetWholeRange()) == "Caf\xE9,new,z");
  assert(csv.GetChar({0, 3}) == 0xFFFD);

  // Undo and redo walk the text with Utf8::Next too.
  Buffer undo_buf;
  TxtActionLog log;
  auto apply = [&](TxtAction a) {
    if (a.type == TxtAction::Type::INSERT) undo_buf.Insert(a.range.from, a.txt);
    else undo_buf.Remove(a.range);
  };
  log.Do(apply, TxtAction{.type = TxtAction::Type::INSERT, .range = {{0, 0}, {0, 0}}, .txt = latin1_copy});
  log.Undo(apply);
  assert(undo_buf.GetRange(undo_buf.GetWholeRange()) == "");
}
REGISTER_TEST(test_utf8_invalid_bytes_are_one_column_each);

void test_utf8_append_round_trips()
{
  const U32 runes[] = { 'a', 0x7F, 0x80, 0xE9, 0x7FF, 0x800, 0x20AC, 0xFFFF, 0x10000, 0x1F600, 0x10FFFF };
  for (U32 r : runes) {
    std::string s;
    Utf8::Append(s, r);
    assert(s.size() == Utf8::GlyphLengthIn(s.data(), s.size()));
    std::string_view v = s;
    assert((U32)Utf8::Next(v) == r && v.empty());
  }
  std::string s;
  Utf8::Append(s, 0x20AC);
  assert(s == "\xE2\x82\xAC");
}
REGISTER_TEST(test_utf8_append_round_trips);

// #234: tabs stay tabs. Insert used to turn each into 8 spaces, and files load
// through Insert, so opening and saving a file rewrote all its tabs.
void test_buffer_keeps_tabs()
{
  Buffer buf;
  BufferCurs end = buf.Insert({0, 0}, "a\tb");
  assert(buf.GetRange(buf.GetWholeRange()) == "a\tb");
  assert(end.line == 0 && end.column == 3);
  assert(buf.LineLength(0) == 3);

  end = buf.Insert({0, 1}, "\t\n\tx");
  assert(buf.GetRange(buf.GetWholeRange()) == "a\t\n\tx\tb");
  assert(end.line == 1 && end.column == 2);
}
REGISTER_TEST(test_buffer_keeps_tabs);
