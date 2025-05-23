#ifndef REDACTOR_TEXTLAYOUT_HPP
#define REDACTOR_TEXTLAYOUT_HPP

#include "Basics/Defines.hpp"
#include "Basics/Vec.hpp"

struct sub_line
{
    f32 Height;
    f32 Width;
    f32 OffsetY;
};

struct inline_object
{
    // Input
    vector2d Size;
    
    // Calculated
    vector2d Position; // position of the object
    i32 SubLine; // sub-line index like wrapped words
    i32 SubLineIndex; // index of the object in the sub-line
};

struct inline_layout
{
    vector2d Size;

    vec<inline_object> Objects;
    vec<sub_line> SubLines;

    void Destroy();
};

inline_layout LineLayout(vec<inline_object> &Objects, f32 MaxWidth);

#endif