#ifndef EDITOR_HPP
#define EDITOR_HPP

#include "TextEngine/Buffer.hpp"
#include "TextEngine/TextEngine.hpp"
#include "Redactor/Graphics.hpp"
#include "Redactor/ResourcePack.hpp"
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
    void Draw(graphics_builder &Gfx, resource_pack &Resources, rect Rect);
};

#endif

