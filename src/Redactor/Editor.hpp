#ifndef EDITOR_HPP
#define EDITOR_HPP

#include "Edit/Buffer.hpp"
#include "TextEngine.hpp"
#include "Graphics.hpp"
#include "ResourcePack.hpp"
#include "Basics/StrBuilder.hpp"

struct editor
{
    buffer Buffer;
    buffer_cursor Cursor;

    void Create();
    void Destroy();
    void Insert(str Text);
    void Remove();
    void Draw(graphics_builder &Gfx, resource_pack &Resources, rect Rect);
};

#endif

