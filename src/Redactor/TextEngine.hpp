#ifndef REDACTOR_TEXTENGINE_HPP
#define REDACTOR_TEXTENGINE_HPP

#include "Basics/OrderedTable.hpp"
#include "Basics/StringBuf.hpp"
#include "Redactor/ResourcePack.hpp"
#include "Redactor/Graphics.hpp"

struct text_engine_graphics
{
    stringbuf StrBuf;
    ordered_table<str> VisibleLines;
    i32 LineStart;
    i32 LineEnd;
    str FontId;
    f32 LineColumnWidth;
    f32 LineHeight;
    rect ViewBox;
};

struct virtual_cursor
{
    i32 Line;
    i32 Column;
};

struct text_engine_view_info
{
    str FontId;
    f32 Scroll;
    rect ViewBox;
    str Buffer;
    virtual_cursor Cursor;
};

vector2d GetTextSize(resource_pack Resources, str FontId, str Text);
text_engine_graphics CreateGraphics(resource_pack Resources, text_engine_view_info ViewInfo);
void RenderGraphics(graphics_builder &Builder, text_engine_graphics &Graphics);
void DestroyGraphics(text_engine_graphics &Graphics);

#endif