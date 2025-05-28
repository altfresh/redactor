#ifndef REDACTOR_TEXTENGINE_HPP
#define REDACTOR_TEXTENGINE_HPP

#include "Gfx/ResourcePack.hpp"
#include "Gfx/Graphics.hpp"
#include "TextEngine/Buffer.hpp"

struct text_engine_view_state
{
    f32 Scroll;
};

struct text_engine_view_info
{
    str           FontId;
    f32           Scroll;
    rect          ViewBox;
    buffer        Buffer;
    buffer_cursor Cursor;
};

vector2d GetTextSize(resource_pack &Resources, str FontId, str Text);

void TxtViewDraw(text_engine_view_info &Info, graphics_builder &Builder, resource_pack &Resources);
option<buffer_cursor> TxtViewMap(text_engine_view_info &Info, resource_pack &Resources, vector2d Point);

#endif