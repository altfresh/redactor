#ifndef EDITOR_HPP
#define EDITOR_HPP

#include "TextEngine/Buffer.hpp"
#include "TextEngine/DocDetect.hpp"
#include "TextEngine/TextEngine.hpp"
#include "Gfx/Graphics.hpp"
#include "Gfx/ResourcePack.hpp"
#include "Basics/StrBuilder.hpp"
#include "Ext/Treesitter.hpp"

struct Editor
{
    Buffer Buffer;
    BufferCurs Cursor;
    F32 TargetScroll;
    TextView View;
    rect Rect;
    bool IsHovered;
    TreeSitter TS;
    doc_info DocInfo;
    bool IsDirty;

    static auto Create() -> Editor;
    static auto CreateFromStr(Str Str) -> Editor;
    void Save(Str Filename);
    void Destroy();
    void Insert(Str Text);
    void Remove();
    bool Event(SDL_Event &Event, ResourcePack &Resources);
    void MoveCursor(I32 ByX, I32 ByY);
    void SetRect(rect Rect);
    void Draw(GfxBuilder &Gfx, ResourcePack &Resources);
};

#endif

