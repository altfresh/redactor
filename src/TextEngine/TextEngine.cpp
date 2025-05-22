#include "TextEngine.hpp"

#define LINE_BUFFER_SIZE (1<<16)
#define LINE_HEIGHT_SCALE 1.5

vector2d GetTextSize(resource_pack Resources, str FontId, str Text)
{
    TTF_Font *Font = Resources.GetFont(FontId);
    assert(Font != nullptr);

    if (Text.Size == 0)
    {
        return {0, TTF_GetFontSize(Font)};
    }

    int W;
    TTF_MeasureString(Font, Text.ToCStr(), Text.Size, 0, &W, nullptr);
    return {(float)W, TTF_GetFontSize(Font)};
}

ordered_table<str> SplitTextIntoLines(strbuf StrBuf, str Text)
{
    ordered_table<str> Lines = ordered_table<str>::Create();

    size_t LastNewline = 0;

    for(usz i = 0; i < Text.Size; i++)
    {
        char c = Text.Data[i];
        if (c == '\n')
        {
            Lines.Append(StrBuf.AddStr(Text.SubStr(LastNewline, i)));
            LastNewline = i + 1;
        }
    }

    if (LastNewline <= Text.Size)
    {
        Lines.Append(StrBuf.AddStr(Text.SubStr(LastNewline, Text.Size)));
    }
 
    return Lines;
}

ordered_table<str> SubTable(ordered_table<str> Table, i32 Start, i32 End)
{
    ordered_table<str> SubTable = ordered_table<str>::Create();
    for (i32 i = Start; i < End; i++)
    {
        SubTable.Append(*Table.Get(i));
    }
    return SubTable;
}

text_engine_graphics CreateGraphics(resource_pack Resources, text_engine_view_info ViewInfo)
{
    TTF_Font *Font = Resources.GetFont(ViewInfo.FontId);
    f32 FontHeight = TTF_GetFontSize(Font)*LINE_HEIGHT_SCALE;

    text_engine_graphics Graphics = { 0 };
    Graphics.FontId = ViewInfo.FontId;
    Graphics.StrBuf = strbuf::Make(LINE_BUFFER_SIZE);
    ordered_table<str> Lines = SplitTextIntoLines(Graphics.StrBuf, ViewInfo.Buffer);
    Graphics.LineStart = Math::Max((i32)0, (i32)floor(ViewInfo.Scroll/FontHeight));
    Graphics.LineEnd = Math::Min((i32)Lines.Count(), (i32)ceil((ViewInfo.Scroll + ViewInfo.ViewBox.h)/FontHeight));
    Graphics.VisibleLines = SubTable(Lines, Graphics.LineStart, Graphics.LineEnd);
    Graphics.LineHeight = FontHeight;
    Graphics.LineColumnWidth = GetTextSize(Resources, ViewInfo.FontId, "M"_s).x * 5 + 20;
    Graphics.ViewBox = ViewInfo.ViewBox;

    for (usz I = 0; I < ViewInfo.Buffer.Size && I < ViewInfo.Cursor.Index; I++)
    {
        if (ViewInfo.Buffer.Data[I] == '\n')
        {
            Graphics.Cursor.Line++;
            Graphics.Cursor.Column = 0;
        }
        else
        {
            Graphics.Cursor.Column++;
        }
    }

    return Graphics;
}

void RenderGraphics(graphics_builder &Builder, resource_pack Resources, text_engine_graphics &Graphics)
{
    // Draw the line separator 
    rect LineSeparator = {};
    LineSeparator.x = Graphics.ViewBox.x + Graphics.LineColumnWidth;
    LineSeparator.y = Graphics.ViewBox.y;
    LineSeparator.w = 1;
    LineSeparator.h = Graphics.ViewBox.h;

    Builder.AddRect(0x444444FF, LineSeparator);

    f32 FontHeight = TTF_GetFontSize(Resources.GetFont(Graphics.FontId));

    for (usz i = 0; i < Graphics.VisibleLines.Count(); i++)
    {
        char LineNumber[16];
        sprintf(LineNumber, "%zu", i + 1);

        rect LineNumberRect = {};
        vector2d LineNumberSize = GetTextSize(Resources, Graphics.FontId, str::FromCStr(LineNumber));

        LineNumberRect.x = Graphics.ViewBox.x  + Graphics.LineColumnWidth - LineNumberSize.x - 10;
        LineNumberRect.y = Graphics.ViewBox.y + i * Graphics.LineHeight + (Graphics.LineHeight - FontHeight)/2;
        LineNumberRect.w = 20;
        LineNumberRect.h = Graphics.LineHeight;

        Builder.AddText(Graphics.FontId, str::FromCStr(LineNumber), 0xAAAAAAFF, LineNumberRect);

        str Line = *Graphics.VisibleLines.Get(i);
        rect LineRect = {};
        LineRect.x = Graphics.ViewBox.x + Graphics.LineColumnWidth + 10;
        LineRect.y = Graphics.ViewBox.y + i * Graphics.LineHeight + (Graphics.LineHeight - FontHeight)/2;
        LineRect.w = Graphics.ViewBox.w - Graphics.LineColumnWidth - 10;
        LineRect.h = Graphics.LineHeight;

        Builder.AddText(Graphics.FontId, Line, 0xFFFFFFFF, LineRect);
    }

    rect CursorRect = {};
    CursorRect.x = Graphics.ViewBox.x + Graphics.LineColumnWidth + 10;
    CursorRect.y = Graphics.ViewBox.y + Graphics.Cursor.Line * Graphics.LineHeight;
    CursorRect.w = 2;
    CursorRect.h = Graphics.LineHeight;

    i32 RelativeLine = Graphics.Cursor.Line - Graphics.LineStart;
    if (RelativeLine >= 0 && RelativeLine < Graphics.VisibleLines.Count())
    {
        f32 CursorX = GetTextSize(Resources, Graphics.FontId, Graphics.VisibleLines.Get(RelativeLine)->SubStr(0, Graphics.Cursor.Column)).x;
        CursorRect.x += CursorX;
    }

    Builder.AddRect(0x0077FFFF, CursorRect);
}

void DestroyGraphics(text_engine_graphics &Graphics)
{
    Graphics.StrBuf.Free();
}

