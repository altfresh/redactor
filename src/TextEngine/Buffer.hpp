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

    buffer_range SanitizeRange(buffer_range Range);
    buffer_cursor SanitizeCursor(buffer_cursor Cursor);
    buffer_range NormalizeRange(buffer_range Range);
    buffer_cursor Remove(buffer_range Range);
    buffer_cursor Insert(buffer_cursor Cursor, str Str);
    buffer_cursor MoveCursor(buffer_cursor Cursor, int Hor, int Ver);
    bool TryMoveCursor(buffer_cursor &Cursor, int Hor, int Ver);
    str GetRange(buffer_range Range);
    int GetChar(buffer_cursor At);
    int LineLength(int Line);
    int CursorLineOffset(buffer_cursor Cursor);
    buffer_range GetPreRange(buffer_cursor Cursor);
    buffer_range GetPostRange(buffer_cursor Cursor);
    buffer_range GetLineRange(i32 Line);

    bool IsValid();

    static bool CursorsEqual(buffer_cursor a, buffer_cursor b);
    static bool RangeEmpty(buffer_range Range);
    // no sanitzing done, might return wrong result if not sanitized
    static int CursorCmp(buffer_cursor a, buffer_cursor b);
};

static inline buffer_range BufferRangeFromCursor(buffer_cursor Cursor)
{
    buffer_range range = { Cursor, Cursor };
    return range;
}

#endif
