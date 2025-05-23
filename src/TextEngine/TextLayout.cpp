#include "TextEngine/TextLayout.hpp"

void FindSubLines(vec<sub_line> &SubLines, vec<inline_object> &Objects, f32 MaxWidth)
{
    i32 Line = 0;
    i32 SubLineIndexStart = 0;
    f32 CurrentX = 0;
    f32 LineHeight = 0;
    f32 OffsetY = 0;

    for (i32 I = 0; I < Objects.Count(); I++)
    {
        inline_object &Object = *Objects.Get(I);
        bool Overflow = CurrentX + Object.Size.x > MaxWidth;

        if (Overflow)
        {
            if (LineHeight > 0)
            {
                SubLines.Append(sub_line{LineHeight, CurrentX, OffsetY});
                Line++;
                SubLineIndexStart = I;
                CurrentX = 0;
                OffsetY += LineHeight;
                LineHeight = 0;
            }

            LineHeight = Math::Max(LineHeight, Object.Size.y);
            CurrentX += Object.Size.x;
            Object.SubLine = Line;
            Object.SubLineIndex = I - SubLineIndexStart;
        }
        else
        {
            LineHeight = Math::Max(LineHeight, Object.Size.y);
            CurrentX += Object.Size.x;
            Object.SubLine = Line;
            Object.SubLineIndex = I - SubLineIndexStart;
        }
    }
    
    SubLines.Append(sub_line{LineHeight, CurrentX, OffsetY});
}

void PositionObjects(vec<inline_object> &Objects, vec<sub_line> &SubLines)
{
    i32 LastSubLineIndex = 0;
    f32 CurrentX = 0;

    for (i32 I = 0; I < Objects.Count(); I++)
    {
        inline_object &Object = *Objects.Get(I);
        sub_line &SubLine = *SubLines.Get(Object.SubLine);
        if (Object.SubLine != LastSubLineIndex)
        {
            CurrentX = 0;
            LastSubLineIndex = Object.SubLine;
        }
        Object.Position.x = CurrentX;
        Object.Position.y = SubLine.OffsetY + (SubLine.Height - Object.Size.y);
        CurrentX += Object.Size.x;
    }
}

vector2d GetBaseContainerSize(vec<sub_line> &SubLines)
{
    f32 Width = 0;
    f32 Height = 0;

    for (i32 I = 0; I < SubLines.Count(); I++)
    {
        sub_line &SubLine = *SubLines.Get(I);
        Width = Math::Max(Width, SubLine.Width);
        Height += SubLine.Height;
    }

    return {Width, Height};
}

inline_layout LineLayout(vec<inline_object> &Objects, f32 MaxWidth)
{
    inline_layout Result = { };

    vec<sub_line> SubLines = vec<sub_line>::Create();
    FindSubLines(SubLines, Objects, MaxWidth);
    Result.Size = GetBaseContainerSize(SubLines);
    PositionObjects(Objects, SubLines);

    Result.Objects = Objects;
    Result.SubLines = SubLines;
    return Result;
}

void inline_layout::Destroy()
{
    Objects.Destroy();
    SubLines.Destroy();
}

