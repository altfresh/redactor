#ifndef REDACTOR_TEXTENGINE_HPP
#define REDACTOR_TEXTENGINE_HPP

#include "Basics/Vec.hpp"
#include "Gfx/ResourcePack.hpp"
#include "Gfx/Graphics.hpp"
#include "TextEngine/Buffer.hpp"

struct text_view
{
    F32 Scroll;
};

struct text_seg
{
    buffer_range Range;
    rgba Color;
};

struct text_segs
{
    Vec<text_seg> List;
};

struct text_view_info
{
    Str           FontId;
    F32           Scroll;
    rect          ViewBox;
    buffer        Buffer;
    buffer_cursor Cursor;
    text_segs     *Segs;
};

vector2d GetTextSize(resource_pack &Resources, Str FontId, Str Text);

auto BufWordSeg(buffer Buf) -> text_segs;
void TxtViewDraw(text_view_info &Info, graphics_builder &Builder, resource_pack &Resources);
auto TxtViewMap(text_view_info &Info, resource_pack &Resources, vector2d Point) -> option<buffer_cursor>;

#endif