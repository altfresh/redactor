#include "Editor.hpp"
#include "Buffer.hpp"
#include "TextEngine/buffer.hpp"
#include <cstdio>

void editor::Create()
{
    if (Buffer.IsValid())
    {
        Buffer.Destroy();
    }
    Buffer = buffer::Create();
    Cursor = { 0 };
}

void editor::CreateFromStr(str Str)
{
    if (Buffer.IsValid())
    {
        Buffer.Destroy();
    }
    Buffer = buffer::Create();
    Buffer.Insert({}, Str);
    Cursor = {};
}

void editor::MoveCursor(i32 ByX, i32 ByY)
{
    Cursor = Buffer.MoveCursor(Cursor, ByX, ByY);
}

void editor::Destroy()
{
    Buffer.Destroy();
}

void editor::Insert(str Text)
{
    Cursor = Buffer.Insert(Cursor, Text);
}

void editor::Remove()
{
    Cursor = Buffer.Remove(BufferRangeFromCursor(Cursor));
}

void editor::Draw(graphics_builder &Gfx, resource_pack &Resources, rect Rect)
{
    str Range = Buffer.GetRange({{}, {100000, 100000}});

    text_engine_view_info ViewInfo = { 0 };
    ViewInfo.FontId = "font.code"_s;
    ViewInfo.Buffer = Range;
    ViewInfo.ViewBox = Rect;
    ViewInfo.Cursor = Cursor;
    ViewInfo.Scroll = 0;

    text_engine_graphics Graphics = CreateGraphics(Resources, ViewInfo);
    RenderGraphics(Gfx, Resources, Graphics);
    DestroyGraphics(Graphics);

    free(Range.Data);
} 