#ifndef REDACTOR_BUFFER_HPP
#define REDACTOR_BUFFER_HPP

#include "Basics/Defines.hpp"
#include "Basics/OrderedTable.hpp"

enum class buffer_piece_type
{
    Add,
    Original
};

struct buffer_piece
{
    buffer_piece_type Type;
    usz StartIndex;
    usz EndIndex;
};

struct buffer_piece_table
{
    ordered_table<buffer_piece> Pieces;
};

struct buffer 
{
    str Original;
    str Add;
    buffer_piece_table PieceTable;
};

#endif