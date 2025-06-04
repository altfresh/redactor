#ifndef REDACTOR_TEXTLAYOUT_HPP
#define REDACTOR_TEXTLAYOUT_HPP

#include "Basics/Defines.hpp"
#include "Basics/Vec.hpp"

struct sub_line
{
    F32 Height;
    F32 Width;
    F32 OffsetY;
};

struct inline_object
{
    // Input
    vector2d Size;
    
    // Calculated
    vector2d Position; // position of the object
    I32 SubLine; // sub-line index like wrapped words
    I32 SubLineIndex; // index of the object in the sub-line
};

struct inline_layout
{
    vector2d Size;

    Vec<inline_object> Objects;
    Vec<sub_line> SubLines;

    void Destroy();
};

inline_layout LineLayout(Vec<inline_object> &Objects, F32 MaxWidth);

#endif