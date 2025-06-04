#ifndef EDITOR_HPP
#define EDITOR_HPP

#include "TextEngine/Buffer.hpp"
#include "TextEngine/DocDetect.hpp"
#include "TextEngine/TextEngine.hpp"
#include "Gfx/Graphics.hpp"
#include "Gfx/ResourcePack.hpp"
#include "Basics/StrBuilder.hpp"
#include "Ext/Treesitter.hpp"

struct editor
{
    buffer Buffer;
    buffer_cursor Cursor;
    F32 TargetScroll;
    text_view View;
    rect Rect;
    bool IsHovered;
    tree_sitter TS;
    doc_info DocInfo;
    bool IsDirty;

    static auto Create() -> editor;
    static auto CreateFromStr(Str Str) -> editor;
    void Save(Str Filename);
    void Destroy();
    void Insert(Str Text);
    void Remove();
    bool Event(SDL_Event &Event, resource_pack &Resources);
    void MoveCursor(I32 ByX, I32 ByY);
    void SetRect(rect Rect);
    void Draw(graphics_builder &Gfx, resource_pack &Resources);
};

#endif

