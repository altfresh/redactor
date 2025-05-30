#ifndef RED_BUFFER_H
#define RED_BUFFER_H

#include "Basics/Defines.hpp"

struct buffer_cursor
{
    int Line;
    int Column;
};

struct buffer_range
{
    buffer_cursor From;
    buffer_cursor To;
};

struct buffer_line
{
    char *Data;
    usz Size;
    // UTF8 Length
    usz Length;
};

struct buffer
{
    bool Dirty;
    struct buffer_line *Lines;
    usz LineCount;

    static struct buffer Create();
    void Destroy();

    auto SanitizeRange(buffer_range Range) -> buffer_range;
    auto SanitizeCursor(buffer_cursor Cursor) -> buffer_cursor;
    auto NormalizeRange(buffer_range Range) -> buffer_range;
    auto Remove(buffer_range Range) -> buffer_cursor;
    auto Insert(buffer_cursor Cursor, str Str) -> buffer_cursor;
    auto MoveCursor(buffer_cursor Cursor, int Hor, int Ver) -> buffer_cursor;
    auto TryMoveCursor(buffer_cursor &Cursor, int Hor, int Ver) -> bool;
    auto GetRange(buffer_range Range) -> str;
    auto GetChar(buffer_cursor At) -> int;
    auto LineLength(int Line) -> int;
    auto CursorLineOffset(buffer_cursor Cursor) -> int;

    auto GetWholeRange() -> buffer_range;
    auto GetEndCursor() -> buffer_cursor;
    auto GetPreRange(buffer_cursor Cursor) -> buffer_range;
    auto GetPostRange(buffer_cursor Cursor) -> buffer_range;
    auto GetLineRange(i32 Line) -> buffer_range;

    auto IsValid() -> bool;

    static auto CursorsEqual(buffer_cursor a, buffer_cursor b) -> bool;
    static auto RangeEmpty(buffer_range Range) -> bool;
    // no sanitzing done, might return wrong result if not sanitized
    static auto CursorCmp(buffer_cursor a, buffer_cursor b) -> int;
};

static inline buffer_range BufferRangeFromCursor(buffer_cursor Cursor)
{
    buffer_range range = { Cursor, Cursor };
    return range;
}

#endif
