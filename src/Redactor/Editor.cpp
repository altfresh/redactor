#include "Editor.hpp"

void editor::Create()
{
    Buffer = buffer::CreateFromStr(""_s);
    Cursor = { 0 };
}

void editor::Destroy()
{
    Buffer.Destroy();
}

void editor::Insert(str Text)
{
    Cursor = Buffer.DoEdit(buffer_edit::Insert(Cursor, Text));
}

void editor::Remove()
{
    Cursor = Buffer.DoEdit(buffer_edit::Remove({Cursor.Index - 1}, 1));
}

void editor::Draw(graphics_builder &Gfx, resource_pack &Resources, rect Rect)
{
    str_builder Builder = Buffer.ToStrBuilder();

    text_engine_view_info ViewInfo = { 0 };
    ViewInfo.FontId = "font.code"_s;
    ViewInfo.Buffer = Builder.ToStr();
    ViewInfo.ViewBox = Rect;
    ViewInfo.Cursor = { 0 };
    ViewInfo.Scroll = 0;

    text_engine_graphics Graphics = CreateGraphics(Resources, ViewInfo);
    RenderGraphics(Gfx, Graphics);
    DestroyGraphics(Graphics);
    Builder.Destroy();
} 