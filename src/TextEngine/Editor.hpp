#ifndef EDITOR_HPP
#define EDITOR_HPP

#include "TextEngine/Buffer.hpp"
#include "TextEngine/TextEngine.hpp"
#include "Gfx/Graphics.hpp"
#include "Gfx/ResourcePack.hpp"
#include "Basics/StrBuilder.hpp"

struct editor
{
    buffer Buffer;
    buffer_cursor Cursor;
    f32 TargetScroll;
    text_engine_view_state View;
    rect Rect;
    bool IsHovered;

    void Create();
    void CreateFromStr(str Str);
    void Destroy();
    void Insert(str Text);
    void Remove();
    bool Event(SDL_Event &Event, resource_pack &Resources);
    void MoveCursor(i32 ByX, i32 ByY);
    void SetRect(rect Rect);
    void Draw(graphics_builder &Gfx, resource_pack &Resources);
};

#endif

