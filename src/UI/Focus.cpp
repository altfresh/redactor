#include "Focus.hpp"
#include <assert.h>
#include <stdio.h>

#define MAX_ELEMENTS 4096

static focus_element *GetElement(focus_manager *Manager, u64 Hash)
{
    for (u32 i = 0; i < MAX_ELEMENTS; i++)
    {
        if (Manager->Elements[i].LifeCount > 0 && Manager->Elements[i].Hash == Hash)
        {
            return &Manager->Elements[i];
        }
    }

    return NULL;
}

static bool RectContains(rect Rect, int X, int Y)
{
    return X >= Rect.x && X <= Rect.x + Rect.w && Y >= Rect.y && Y <= Rect.y + Rect.h;
}

focus_manager focus_manager::Create()
{
    focus_manager Manager;
    Manager.Elements = (focus_element *)calloc(MAX_ELEMENTS, sizeof(focus_element));
    return Manager;
}

void focus_manager::Clear()
{
    for (u32 i = 0; i < MAX_ELEMENTS; i++)
    {
        if (Elements[i].LifeCount > 0)
        {
            Elements[i].LifeCount--;
        }
    }
}

void focus_manager::SetScrollDirection(u64 Hash, scroll_direction Direction)
{
    focus_element *Element = GetElement(this, Hash);
    if (Element)
    {
        Element->ScrollDirection = Direction;
    }
}

void focus_manager::AddElement(u64 Hash, rect Rect)
{
    ClickedElementHash = 0;

    focus_element *Element = GetElement(this, Hash);
    if (Element)
    {
        Element->Rect = Rect;
        return;
    }

    for (u32 i = 0; i < MAX_ELEMENTS; i++)
    {
        if (Elements[i].LifeCount == 0)
        {
            Elements[i] = {};
            Elements[i].Hash = Hash;
            Elements[i].Rect = Rect;
            Elements[i].LifeCount = 2;
            return;
        }
    }
}

void focus_manager::EventMouseMove(int X, int Y)
{
    MouseX = X;
    MouseY = Y;

    for (u32 i = 0; i < MAX_ELEMENTS; i++)
    {
        focus_element *Element = &Elements[i];
        if (Element->LifeCount > 0 && RectContains(Element->Rect, MouseX, MouseY))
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

void focus_manager::EventMouseWheel(f32 Delta)
{
    focus_element *Element = GetElement(this, HoveredElementHash);
    if (Element)
    {
        if (Element->ScrollDirection == scroll_direction::Vertical)
        {
            Element->Rect.y += Delta;
        }
        else if (Element->ScrollDirection == scroll_direction::Horizontal)
        {
            Element->Rect.x += Delta;
        }
    }
}

u64 focus_manager::GetImmediateHoverHash(vector2d Pos)
{
    u64 Hash = 0;

    for (u32 i = 0; i < MAX_ELEMENTS; i++)
    {
        focus_element *Element = &Elements[i];
        if (Element->LifeCount > 0 && RectContains(Element->Rect, Pos.x, Pos.y))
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
