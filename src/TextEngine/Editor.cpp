#include "Editor.hpp"
#include "Buffer.hpp"

void editor::Create()
{
    if (Buffer.IsValid())
    {
        Buffer.Destroy();
    }
    Buffer = buffer::CreateFromStr(""_s);
    Cursor = { 0 };
}

void editor::CreateFromStr(str Str)
{
    if (Buffer.IsValid())
    {
        Buffer.Destroy();
    }
    Buffer = buffer::CreateFromStr(Str);
    Cursor = { 0 };
}

void editor::MoveCursor(i32 By)
{
    Cursor.Index += By;
    Cursor = Buffer.SanitizeCursor(Cursor);
}

void editor::Destroy()
{
    Buffer.Destroy();
}

void editor::Insert(str Text)
{
    Cursor = Buffer.DoEdit(buffer_edit::Insert(Cursor, Text));
    PrintLineLengths(&Buffer);
}

void editor::Remove()
{
    Cursor = Buffer.DoEdit(buffer_edit::Remove({Cursor.Index - 1}, 1));
    PrintLineLengths(&Buffer);
}

void editor::Draw(graphics_builder &Gfx, resource_pack &Resources, rect Rect)
{
    str_builder Builder = Buffer.ToStrBuilder();

    text_engine_view_info ViewInfo = { 0 };
    ViewInfo.FontId = "font.code"_s;
    ViewInfo.Buffer = Builder.ToStr();
    ViewInfo.ViewBox = Rect;
    ViewInfo.Cursor = Cursor;
    ViewInfo.Scroll = 0;

    text_engine_graphics Graphics = CreateGraphics(Resources, ViewInfo);
    RenderGraphics(Gfx, Resources, Graphics);
    DestroyGraphics(Graphics);
    Builder.Destroy();
} 