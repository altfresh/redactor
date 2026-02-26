#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include "doctest.h"

#include "TextEngine/Buffer.hpp"

// ---------------------------------------------------------------------------
// Construction & state
// ---------------------------------------------------------------------------

TEST_CASE("default constructor") {
    Buffer b;
    CHECK(b.line_count == 1);
    CHECK(b.IsValid() == true);
    CHECK(b.lines != nullptr);
}

TEST_CASE("move constructor transfers ownership") {
    Buffer a;
    a.Insert({0, 0}, "hello");

    Buffer b(std::move(a));

    CHECK(b.line_count == 1);
    CHECK(b.GetRange(b.GetWholeRange()) == "hello");

    CHECK(a.line_count == 0);
    CHECK(a.lines == nullptr);
}

TEST_CASE("move assignment transfers ownership") {
    Buffer a;
    a.Insert({0, 0}, "world");

    Buffer b;
    b = std::move(a);

    CHECK(b.line_count == 1);
    CHECK(b.GetRange(b.GetWholeRange()) == "world");

    CHECK(a.line_count == 0);
    CHECK(a.lines == nullptr);
}

// ---------------------------------------------------------------------------
// Insert + GetRange round-trips
// ---------------------------------------------------------------------------

TEST_CASE("insert ASCII and get whole range") {
    Buffer b;
    b.Insert({0, 0}, "hello");
    CHECK(b.GetRange(b.GetWholeRange()) == "hello");
}

TEST_CASE("insert multi-line string") {
    Buffer b;
    b.Insert({0, 0}, "foo\nbar\nbaz");
    CHECK(b.line_count == 3);
    CHECK(b.GetRange(b.GetLineRangeInside(0)) == "foo");
    CHECK(b.GetRange(b.GetLineRangeInside(1)) == "bar");
    CHECK(b.GetRange(b.GetLineRangeInside(2)) == "baz");
}

TEST_CASE("insert CRLF treated as single newline") {
    Buffer b;
    b.Insert({0, 0}, "a\r\nb");
    CHECK(b.line_count == 2);
    CHECK(b.GetRange(b.GetLineRangeInside(0)) == "a");
    CHECK(b.GetRange(b.GetLineRangeInside(1)) == "b");
}

TEST_CASE("insert tab expands to 8 spaces") {
    Buffer b;
    b.Insert({0, 0}, "\t");
    CHECK(b.LineLength(0) == 8);
    CHECK(b.GetRange(b.GetWholeRange()) == "        ");
}

// ---------------------------------------------------------------------------
// UTF-8
// ---------------------------------------------------------------------------

TEST_CASE("UTF-8: LineLength returns glyph count not byte count") {
    Buffer b;
    b.Insert({0, 0}, "h\xc3\xa9llo");  // "héllo": 'é' is 2 bytes, 5 glyphs total
    CHECK(b.LineLength(0) == 5);
}

TEST_CASE("UTF-8: GetChar returns correct codepoint") {
    Buffer b;
    b.Insert({0, 0}, "h\xc3\xa9llo");  // "héllo"
    // column 0 → 'h'
    CHECK(b.GetChar({0, 0}) == 'h');
    // column 1 → U+00E9 é
    CHECK(b.GetChar({0, 1}) == 0xe9);
    // column 2 → 'l'
    CHECK(b.GetChar({0, 2}) == 'l');
}

// ---------------------------------------------------------------------------
// Remove
// ---------------------------------------------------------------------------

TEST_CASE("Remove with equal cursors does backspace") {
    Buffer b;
    b.Insert({0, 0}, "abc");
    // cursor at column 2 (after 'b'), equal from==to → removes 'b'
    b.Remove({{0, 2}, {0, 2}});
    CHECK(b.GetRange(b.GetWholeRange()) == "ac");
}

TEST_CASE("Remove a range within a single line") {
    Buffer b;
    b.Insert({0, 0}, "hello world");
    b.Remove({{0, 5}, {0, 11}});
    CHECK(b.GetRange(b.GetWholeRange()) == "hello");
}

TEST_CASE("Remove a multi-line range merges lines") {
    Buffer b;
    b.Insert({0, 0}, "foo\nbar\nbaz");
    // Remove from col 0 of line 1 to col 3 of line 2 (all of "bar\nbaz"),
    // leaving just "foo\n" → 2 lines: "foo" and ""
    b.Remove({{1, 0}, {2, 3}});
    CHECK(b.line_count == 2);
    CHECK(b.GetRange(b.GetLineRangeInside(0)) == "foo");
    CHECK(b.GetRange(b.GetLineRangeInside(1)) == "");
}

// ---------------------------------------------------------------------------
// Cursor movement
// ---------------------------------------------------------------------------

TEST_CASE("MoveCursor wraps forward across line boundary") {
    Buffer b;
    b.Insert({0, 0}, "ab\ncd");
    // At end of line 0 (column 2), move right → line 1, column 0
    BufferCurs c = b.MoveCursor({0, 2}, 1, 0);
    CHECK(c.line == 1);
    CHECK(c.column == 0);
}

TEST_CASE("MoveCursor wraps backward across line boundary") {
    Buffer b;
    b.Insert({0, 0}, "ab\ncd");
    // At start of line 1 (column 0), move left → line 0, column 2
    BufferCurs c = b.MoveCursor({1, 0}, -1, 0);
    CHECK(c.line == 0);
    CHECK(c.column == 2);
}

TEST_CASE("MoveCursor clamps at buffer start") {
    Buffer b;
    b.Insert({0, 0}, "hello");
    BufferCurs c = b.MoveCursor({0, 0}, -5, 0);
    CHECK(c.line == 0);
    CHECK(c.column == 0);
}

TEST_CASE("MoveCursor clamps at buffer end") {
    Buffer b;
    b.Insert({0, 0}, "hi");
    BufferCurs c = b.MoveCursor({0, 2}, 10, 0);
    CHECK(c.line == 0);
    CHECK(c.column == 2);
}

TEST_CASE("TryMoveCursor returns false at buffer start") {
    Buffer b;
    b.Insert({0, 0}, "x");
    BufferCurs c = {0, 0};
    bool moved = b.TryMoveCursor(c, -1, 0);
    CHECK(moved == false);
    CHECK(c.line == 0);
    CHECK(c.column == 0);
}

TEST_CASE("TryMoveCursor returns true when movement succeeds") {
    Buffer b;
    b.Insert({0, 0}, "hello");
    BufferCurs c = {0, 0};
    bool moved = b.TryMoveCursor(c, 1, 0);
    CHECK(moved == true);
    CHECK(c.column == 1);
}

// ---------------------------------------------------------------------------
// Sanitize / Normalize
// ---------------------------------------------------------------------------

TEST_CASE("SanitizeCursor clamps negative line to 0,0") {
    Buffer b;
    b.Insert({0, 0}, "test");
    BufferCurs c = b.SanitizeCursor({-1, 0});
    CHECK(c.line == 0);
    CHECK(c.column == 0);
}

TEST_CASE("SanitizeCursor clamps line past end to last line") {
    Buffer b;
    b.Insert({0, 0}, "foo\nbar");
    BufferCurs c = b.SanitizeCursor({99, 0});
    CHECK(c.line == 1);
}

TEST_CASE("SanitizeCursor clamps column past line end") {
    Buffer b;
    b.Insert({0, 0}, "abc");
    BufferCurs c = b.SanitizeCursor({0, 100});
    CHECK(c.column == 3);
}

TEST_CASE("NormalizeRange swaps reversed range") {
    Buffer b;
    b.Insert({0, 0}, "hello");
    BufferRange rev = {{0, 4}, {0, 1}};
    BufferRange norm = b.NormalizeRange(rev);
    CHECK(norm.from.column == 1);
    CHECK(norm.to.column == 4);
}

// ---------------------------------------------------------------------------
// Helpers
// ---------------------------------------------------------------------------

TEST_CASE("CursorCmp: a < b returns -1") {
    CHECK(Buffer::CursorCmp({0, 1}, {0, 2}) == -1);
    CHECK(Buffer::CursorCmp({0, 0}, {1, 0}) == -1);
}

TEST_CASE("CursorCmp: a == b returns 0") {
    CHECK(Buffer::CursorCmp({1, 3}, {1, 3}) == 0);
}

TEST_CASE("CursorCmp: a > b returns 1") {
    CHECK(Buffer::CursorCmp({0, 5}, {0, 2}) == 1);
    CHECK(Buffer::CursorCmp({2, 0}, {1, 9}) == 1);
}

TEST_CASE("CursorsEqual") {
    CHECK(Buffer::CursorsEqual({1, 2}, {1, 2}) == true);
    CHECK(Buffer::CursorsEqual({1, 2}, {1, 3}) == false);
    CHECK(Buffer::CursorsEqual({0, 0}, {1, 0}) == false);
}

TEST_CASE("RangeEmpty: empty and non-empty") {
    CHECK(Buffer::RangeEmpty({{0, 3}, {0, 3}}) == true);
    CHECK(Buffer::RangeEmpty({{0, 0}, {0, 1}}) == false);
}

TEST_CASE("GetEndCursor after multi-line insert") {
    Buffer b;
    b.Insert({0, 0}, "foo\nbar");
    BufferCurs end = b.GetEndCursor();
    CHECK(end.line == 1);
    CHECK(end.column == 3);  // byte length of "bar"
}

TEST_CASE("GetLineRangeInside returns correct range for a line") {
    Buffer b;
    b.Insert({0, 0}, "hello\nworld");
    BufferRange r = b.GetLineRangeInside(1);
    CHECK(r.from.line == 1);
    CHECK(r.from.column == 0);
    CHECK(r.to.line == 1);
    CHECK(r.to.column == 5);  // "world" = 5 glyphs
}

TEST_CASE("GetPreRange returns range from col 0 to cursor") {
    Buffer b;
    b.Insert({0, 0}, "hello");
    BufferRange r = b.GetPreRange({0, 3});
    CHECK(r.from.line == 0);
    CHECK(r.from.column == 0);
    CHECK(r.to.line == 0);
    CHECK(r.to.column == 3);
}

TEST_CASE("GetPostRange returns range from line-end to cursor") {
    Buffer b;
    b.Insert({0, 0}, "hello");
    // GetPostRange: from = {cursor.line, lines[line].length}, to = cursor
    // For cursor {0, 3}: from = {0, 5}, to = {0, 3}  (reversed — past end of cursor)
    BufferRange r = b.GetPostRange({0, 3});
    CHECK(r.from.line == 0);
    CHECK(r.to.line == 0);
    // from.column is the length (5), to.column is 3
    CHECK(r.from.column == 5);
    CHECK(r.to.column == 3);
}
