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

    void Create();
    void CreateFromStr(str Str);
    void Destroy();
    void Insert(str Text);
    void Remove();
    void MoveCursor(i32 ByX, i32 ByY);
    void Draw(graphics_builder &Gfx, resource_pack &Resources, rect Rect);
};

#endif

