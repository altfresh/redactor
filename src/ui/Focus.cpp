#include "Focus.hpp"
#include <assert.h>
#include <stdio.h>

#define MAX_ELEMENTS 1024

static bool RectContains(rect Rect, int X, int Y)
{
    return X >= Rect.x && X <= Rect.x + Rect.w && Y >= Rect.y && Y <= Rect.y + Rect.h;
}

focus_manager focus_manager::Create()
{
    focus_manager Manager;
    Manager.Elements = (focus_element *)malloc(MAX_ELEMENTS * sizeof(focus_element));
    Manager.ElementCount = 0;
    return Manager;
}

void focus_manager::Clear()
{
    ElementCount = 0;
}

void focus_manager::AddElement(u64 Hash, rect Rect)
{
    ClickedElementHash = 0;

    for (u32 i = 0; i < ElementCount; i++)
    {
        if (Elements[i].Hash == Hash)
        {
            Elements[i].Rect = Rect;
            return;
        }
    }

    assert(ElementCount < MAX_ELEMENTS);
    Elements[ElementCount] = {};
    Elements[ElementCount].Hash = Hash;
    Elements[ElementCount].Rect = Rect;
    ElementCount++;
}

void focus_manager::EventMouseMove(int X, int Y)
{
    MouseX = X;
    MouseY = Y;

    for (u32 i = 0; i < ElementCount; i++)
    {
        focus_element *Element = &Elements[i];
        if (RectContains(Element->Rect, MouseX, MouseY))
        {
            Element->IsHovered = true;
            HoveredElementHash = Element->Hash;
        }
    }
}

void focus_manager::EventMouseDown()
{
    FocusedElementHash = HoveredElementHash;
    PressedElementHash = HoveredElementHash;
    ClickedElementHash = HoveredElementHash;
}

void focus_manager::EventMouseUp()
{
    PressedElementHash = 0;
}

u64 focus_manager::GetImmediateHoverHash(vector2d Pos)
{
    u64 Hash = 0;

    for (u32 i = 0; i < ElementCount; i++)
    {
        focus_element *Element = &Elements[i];
        if (RectContains(Element->Rect, Pos.x, Pos.y))
        {
            Hash = Element->Hash;
        }
    }

    return Hash;
}

bool focus_manager::IsHovered(u64 Hash)
{
    return HoveredElementHash == Hash;
}

bool focus_manager::IsFocused(u64 Hash)
{
    return FocusedElementHash == Hash;
}

bool focus_manager::IsClicked(u64 Hash)
{
    return ClickedElementHash == Hash;
}

bool focus_manager::IsPressed(u64 Hash)
{
    return PressedElementHash == Hash;
}
