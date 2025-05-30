#include <string.h>
#include <stdlib.h>
#include <stdint.h>
#include "Basics/Utf8.hpp"
#include "Buffer.hpp"

#define LINE_REALLOC_PERIOD 1024
#define LINES_REALLOC_PERIOD 32

static void AddLine(buffer *Buffer)
{
    if (Buffer->LineCount % LINES_REALLOC_PERIOD == 0)
        Buffer->Lines = (buffer_line *)realloc(Buffer->Lines, sizeof(buffer_line)*(Buffer->LineCount+LINES_REALLOC_PERIOD));
    Buffer->LineCount += 1;
}

static void InsertLine(buffer *Buffer, int At)
{
    AddLine(Buffer);
    memmove(Buffer->Lines+At+1, Buffer->Lines+At, sizeof(buffer_line)*(Buffer->LineCount-At-1));
    Buffer->Lines[At].Data = (char *)calloc(1, LINE_REALLOC_PERIOD+1 /* plus sentinel */);
    Buffer->Lines[At].Length = 0;
    Buffer->Lines[At].Size = 0;
}

static void RemoveLine(buffer *Buffer, int At)
{
    free(Buffer->Lines[At].Data);
    memmove(Buffer->Lines+At, Buffer->Lines+At+1, sizeof(buffer_line)*(Buffer->LineCount-At-1));
    Buffer->LineCount -= 1;
}

static void LinePutAt(buffer_line *Line, int At, int c)
{
    if (Line->Size % LINE_REALLOC_PERIOD == 0)
        Line->Data = (char *)realloc(Line->Data, Line->Size+LINE_REALLOC_PERIOD+1);
    memmove(Line->Data+At+1, Line->Data+At, Line->Size-At);
    Line->Data[At] = c;
    Line->Data[++Line->Size] = 0;
}

static void LineWriteAt(buffer_line *Line, int At, const char *s) 
{
    for (int i = 0; s[i]; i++) {
        LinePutAt(Line, At++, s[i]);
    }
    Line->Length = Utf8::LengthCStr(Line->Data);
}

static auto SanitizeCursor(buffer *Buffer, buffer_cursor Cursor) -> buffer_cursor
{
    if (Cursor.Line < 0)
        Cursor.Line = 0;
    else if (Cursor.Line >= Buffer->LineCount)
        Cursor.Line = (int)(Buffer->LineCount-1);

    usz Ulen = Utf8::LengthCStr(Buffer->Lines[Cursor.Line].Data);

    if (Cursor.Column < 0)
        Cursor.Column = 0;
    else if (Cursor.Column > Ulen)
        Cursor.Column = (int)Ulen;
    return Cursor;
}

static auto SwapRanges(buffer_range Range) -> buffer_range
{
    buffer_cursor Temp;

    if ((Range.From.Line > Range.To.Line) || 
        ((Range.From.Line == Range.To.Line) && (Range.From.Column > Range.To.Column))) {
        Temp = Range.From;
        Range.From = Range.To;
        Range.To = Temp;
    }
    return Range;
}

static auto SanitizeRange(buffer *Buffer, buffer_range Range) -> buffer_range 
{
    Range.From = SanitizeCursor(Buffer, Range.From);
    Range.To = SanitizeCursor(Buffer, Range.To);
    
    Range = SwapRanges(Range);
    return Range;
}

static auto UtifyCursor(buffer *Buffer, buffer_cursor Cursor) -> buffer_cursor 
{
    const char *Line = Buffer->Lines[Cursor.Line].Data;
    const char *LineOriginal = Line;
    usz max = Buffer->Lines[Cursor.Line].Size;

    while (Cursor.Column-- && Utf8::NextCStr(&Line, &max)) 
        ;

    Cursor.Column = (int)(Line - LineOriginal);
    return Cursor;
}

// Gives correct offsets from UTF-8 text
static auto UtifyRange(buffer *Buffer, buffer_range Range) -> buffer_range 
{
    Range.From = UtifyCursor(Buffer, Range.From);
    Range.To   = UtifyCursor(Buffer, Range.To);
    return Range;
}

static void EraseFromLine(buffer_line *Line, int From, int To)
{
    memmove(Line->Data+From, Line->Data+To, Line->Size-To);
    Line->Size -= To-From;
    Line->Data[Line->Size] = 0;
    Line->Length = Utf8::LengthCStr(Line->Data);
}

static auto BufferInsert2(buffer *Buffer, buffer_cursor Cursor, const char *Text, int Alignment) -> buffer_cursor 
{
    Buffer->Dirty = true;
    buffer_cursor TestCursor = SanitizeCursor(Buffer, Cursor);
    Cursor = UtifyCursor(Buffer, TestCursor);
    usz sl = Utf8::LengthCStr(Text);
    char c;
    while ((c = *Text++)) {
        if (c == '\r') {
            // Temporary?
            sl -= 1;
        } else if (c == '\n') {
            int pl = Cursor.Line;
            char *Tail = Buffer->Lines[Cursor.Line].Data+Cursor.Column;
            InsertLine(Buffer, ++Cursor.Line);
            LineWriteAt(&Buffer->Lines[Cursor.Line], 0, Tail);
            Buffer->Lines[pl].Data[Cursor.Column] = 0;
            Buffer->Lines[pl].Size = Cursor.Column;
            Buffer->Lines[pl].Length = Utf8::LengthCStr(Buffer->Lines[pl].Data);
            Cursor.Column = 0;
            sl = Utf8::LengthCStr(Text);
        } else if (c == '\t') {
            char s[] = { ' ', 0 };
            for (int j = 0; j < Alignment; j++) {
                LineWriteAt(&Buffer->Lines[Cursor.Line], Cursor.Column++, s);
            }
        } else {
            char s[] = {c, 0};
            LineWriteAt(&Buffer->Lines[Cursor.Line], Cursor.Column++, s);
        }
    }
    
    return Cursor;
}

static auto RangeLength(buffer *Buffer, buffer_range Range) -> usz 
{
    if (Range.From.Line == Range.To.Line) {
        return Range.To.Column - Range.From.Column;
    } else {
        usz Length = Buffer->Lines[Range.From.Line].Size-Range.From.Column+Range.To.Column;
        for (int i = Range.From.Line+1; i < Range.To.Line; i++) {
            Length += Buffer->Lines[i].Size;
        }
        return Length;
    }
}

static auto BufferMoveCursor_(buffer *Buffer, buffer_cursor Cursor, int Hor, int Ver) -> buffer_cursor 
{
    Cursor = SanitizeCursor(Buffer, Cursor);
    if (Cursor.Column == 0 && Hor < 0 && Cursor.Line > 0) {
        Cursor.Line--;
        Cursor.Column = (int)Buffer->Lines[Cursor.Line].Length;
        return BufferMoveCursor_(Buffer, Cursor, Hor+1, 0);
    } else if (Cursor.Line < Buffer->LineCount-1 && Cursor.Column >= Buffer->Lines[Cursor.Line].Length && Hor > 0) {
        Cursor.Line++;
        Cursor.Column = 0;
        return BufferMoveCursor_(Buffer, Cursor, Hor-1, 0);
    } else {
        Cursor.Column += Hor;
        Cursor.Line += Ver;
        return SanitizeCursor(Buffer, Cursor);
    }
}

auto buffer::SanitizeRange(buffer_range Range) -> buffer_range 
{
    return ::SanitizeRange(this, Range);
}

auto buffer::SanitizeCursor(buffer_cursor Cursor) -> buffer_cursor 
{
    return ::SanitizeCursor(this, Cursor);
}

auto buffer::NormalizeRange(buffer_range Range)  -> buffer_range 
{
    return SwapRanges(Range);
}

bool buffer::CursorsEqual(buffer_cursor a, buffer_cursor b)
{
    return a.Line == b.Line && a.Column == b.Column;
}

bool buffer::RangeEmpty(buffer_range Range)
{
    return buffer::CursorsEqual(Range.From, Range.To);
}

auto buffer::Remove(buffer_range Range) -> buffer_cursor 
{
    if (buffer::CursorsEqual(Range.From, Range.To))
    {
        Range.From = buffer::MoveCursor(Range.From, -1, 0);
    }

    this->Dirty = true;
    buffer_range ReturnRange = SanitizeRange(Range);
    Range = UtifyRange(this, ReturnRange);
    if (Range.From.Line == Range.To.Line)
    {
        EraseFromLine(&this->Lines[Range.From.Line], Range.From.Column, Range.To.Column);
    }
    else
    {
        this->Lines[Range.From.Line].Data[Range.From.Column] = 0;
        this->Lines[Range.From.Line].Size = Range.From.Column;
        LineWriteAt(&this->Lines[Range.From.Line], Range.From.Column, this->Lines[Range.To.Line].Data+Range.To.Column);
        this->Lines[Range.From.Line].Length = Utf8::LengthCStr(this->Lines[Range.From.Line].Data);

        for (int i = Range.From.Line+1; i <= Range.To.Line; ++i)
        {
            RemoveLine(this, Range.From.Line+1);
        }
    }
    return ReturnRange.From;
}

// FIXME: SLOW!
auto buffer::Insert(buffer_cursor Cursor, str Str) -> buffer_cursor 
{
    char *Copy = (char*)malloc(Str.Size+1);
    memcpy(Copy, Str.Data, Str.Size);
    Copy[Str.Size] = 0;

    return BufferInsert2(this, Cursor, Copy, 8);
}

// FIXME: This function is atrocious
auto buffer::GetRange(buffer_range Range) -> str 
{
    int Overline = SwapRanges(Range).To.Line > this->LineCount;
    Range = UtifyRange(this, this->SanitizeRange(Range));

    usz RangeLen = RangeLength(this, Range);
    usz BufLen = RangeLen+(Range.To.Line-Range.From.Line)+2;
    char *Buf = (char *)malloc(BufLen);
    *Buf = 0;
    char *Cur = Buf;
    
    if (Range.From.Line == Range.To.Line)
    {
        Cur = strncat(Buf, this->Lines[Range.From.Line].Data+Range.From.Column, RangeLen);
    }
    else 
    {
        Cur = strcat(Cur, this->Lines[Range.From.Line].Data+Range.From.Column);
        Cur = strcat(Cur, "\n");

        for (int i = Range.From.Line+1; i < Range.To.Line; ++i) {
            Cur = strcat(Cur, this->Lines[i].Data);
            Cur = strcat(Cur, "\n");
        }
        Cur = strncat(Cur, this->Lines[Range.To.Line].Data, Range.To.Column);
    }
    if (Overline) 
        Buf[BufLen-2] = '\n'; 
    Buf[BufLen-1] = 0; 
    return {(u8*)Buf, strlen(Buf)};
}

auto buffer::GetChar(buffer_cursor At) -> int 
{
    if (At.Line < 0)
        return 0;
    else if (At.Line >= this->LineCount)
        return 0;
    else if (At.Column < 0)
        return 0;
    else if (At.Column == this->Lines[At.Line].Size)
    {
        // NOTE: We shouldn't report a newline on the last line.
        if (At.Line == this->LineCount-1)
            return 0;
        else
            return '\n';
    }
    else if (At.Column > this->Lines[At.Line].Size)
        return 0;
    At = UtifyCursor(this, At);
    usz Max = this->Lines[At.Line].Size-At.Column;
    const char *l = &this->Lines[At.Line].Data[At.Column];
    return Utf8::NextCStr(&l, &Max);
}

auto buffer::Create() -> buffer 
{
    buffer Buffer = { 0 };
    InsertLine(&Buffer, 0);
    return Buffer;
}

auto buffer::MoveCursor(buffer_cursor Cursor, int Hor, int Ver)  -> buffer_cursor 
{
    return BufferMoveCursor_(this, Cursor, Hor, Ver);
}

auto buffer::GetWholeRange() -> buffer_range
{
    return {{}, GetEndCursor()};
}

auto buffer::GetEndCursor() -> buffer_cursor
{
    // like that would ever happen :)
    assert(this->LineCount > 0);

    return {(i32)this->LineCount-1, (i32)this->Lines[this->LineCount-1].Size};
}

auto buffer::GetPreRange(buffer_cursor Cursor) -> buffer_range 
{
    buffer_range Result = {};
    Result.From = Cursor;
    Result.To = Cursor;
    Result.From.Column = 0;
    return Result;
}

auto buffer::GetPostRange(buffer_cursor Cursor) -> buffer_range 
{
    Cursor = SanitizeCursor(Cursor);

    buffer_range Result = {};
    Result.From = Cursor;
    Result.To = Cursor;
    Result.From.Column = this->Lines[Cursor.Line].Length;
    return Result;
}

auto buffer::GetLineRange(i32 Line) -> buffer_range
{
    buffer_range Result = {};
    if (Line == LineCount-1) {
        Result.From.Line = Line-1; 
        Result.From.Column = 100000; 
        Result.To.Line = Line; 
        Result.To.Column = 100000;
    } else {
        Result.From.Line = Line; 
        Result.To.Line = Line+1; 
    }
    return SanitizeRange(Result);
}

bool buffer::TryMoveCursor(buffer_cursor &Cursor, int Hor, int Ver)
{
    buffer_cursor PrevCursor = Cursor;
    Cursor = BufferMoveCursor_(this, Cursor, Hor, Ver);
    return !buffer::CursorsEqual(PrevCursor, Cursor);
}

bool buffer::IsValid()
{
    return this->LineCount > 0;
}

void buffer::Destroy()
{
    for (int i = 0; i < this->LineCount; i += 1)
        free(this->Lines[i].Data);
    free(this->Lines);
}

auto buffer::LineLength(int Line) -> int 
{
    if (Line >= 0 && Line < this->LineCount)
        return (int)Utf8::LengthCStr(this->Lines[Line].Data);
    else
        return 0;
}

auto buffer::CursorCmp(buffer_cursor a, buffer_cursor b) -> int 
{
    if (a.Line == b.Line && a.Column == b.Column)
        return 0;
    else if ((a.Line == b.Line && a.Column < b.Column) || (a.Line < b.Line))
        return -1;
    else
        return 1;
}