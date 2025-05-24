#ifndef REDACTOR_BUFFER_HPP
#define REDACTOR_BUFFER_HPP

#include "Basics/Defines.hpp"
#include "Basics/Vec.hpp"
#include "Basics/StrBuilder.hpp"

enum class buffer_piece_type
{
    Add,
    Original
};

struct buffer_piece
{
    buffer_piece_type Type;
    usz Index;
    usz Length;
};

struct buffer_piece_table
{
    vec<buffer_piece> Pieces;
};

struct buffer_cursor
{
    i64 Index;
};

struct buffer_range
{
    buffer_cursor Start;
    buffer_cursor End;
};

enum class buffer_edit_type
{
    Insert,
    Remove
};

struct buffer_edit
{
    buffer_edit_type Type;
    buffer_cursor At;
    usz Length;
    str Data;

    static inline buffer_edit Insert(buffer_cursor At, str Data)
    {
        buffer_edit Edit = {};
        Edit.Type = buffer_edit_type::Insert;
        Edit.At = At;
        Edit.Data = Data;
        Edit.Length = Data.Size;
        return Edit;
    }

    static inline buffer_edit Remove(buffer_cursor At, usz Length)
    {
        buffer_edit Edit = {};
        Edit.Type = buffer_edit_type::Remove;
        Edit.At = At;
        Edit.Length = Length;
        return Edit;
    }
};

struct line_segment
{
    usz Offset;
    usz Size;
};

struct virtual_cursor
{
    usz Column;
    usz Line;
};

struct buffer
{
    str_builder Original;
    str_builder Add;
    buffer_piece_table PieceTable;
    usz Size;
    vec<line_segment> Lines;

    static buffer Create();
    static buffer CreateFromStr(str Str);
    void Destroy();

    buffer_cursor DoEdit(buffer_edit Edit);
    str_builder ToStrBuilder();

    buffer_cursor SanitizeCursor(buffer_cursor Cursor);
    buffer_range SanitizeRange(buffer_range Range);
    bool IsValid();
};

void PrintBufferPieceTable(buffer *Buffer);
void PrintLineLengths(buffer *Buffer);

#endif