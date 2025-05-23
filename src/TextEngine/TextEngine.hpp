#ifndef REDACTOR_TEXTENGINE_HPP
#define REDACTOR_TEXTENGINE_HPP

#include "Basics/Vec.hpp"
#include "Basics/StrBuf.hpp"
#include "Gfx/ResourcePack.hpp"
#include "Gfx/Graphics.hpp"
#include "TextEngine/Buffer.hpp"

struct text_object
{
    enum class type
    {
        NewLine,
        Text,
    };

    type Type;
    str Text;
};

struct virtual_cursor
{
    i32 Line;
    i32 Column;
};

struct text_engine_graphics
{
    strbuf StrBuf;
    vec<str> VisibleLines;
    i32 LineStart;
    i32 LineEnd;
    str FontId;
    f32 LineColumnWidth;
    f32 LineHeight;
    rect ViewBox;
    virtual_cursor Cursor;
};

struct text_engine_view_info
{
    str FontId;
    f32 Scroll;
    rect ViewBox;
    str Buffer;
    buffer_cursor Cursor;
};

vector2d GetTextSize(resource_pack Resources, str FontId, str Text);
text_engine_graphics CreateGraphics(resource_pack Resources, text_engine_view_info ViewInfo);
void RenderGraphics(graphics_builder &Builder, resource_pack Resources, text_engine_graphics &Graphics);
void DestroyGraphics(text_engine_graphics &Graphics);

#endif