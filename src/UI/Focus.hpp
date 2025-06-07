#ifndef FOCUS_HPP
#define FOCUS_HPP

#include "Basics/Defines.hpp"

enum class ScrollDirection
{
    None,
    Horizontal,
    Vertical
};

struct FocusElement
{
    U64 life_count;
    U64 hash;
    rect rect;
    bool is_hovered;
    ScrollDirection scroll_direction;
};

struct FocusManager
{
    FocusElement *elements;
    I32 mouse_x;
    I32 mouse_y;

    U64 hovered_element_hash;
    U64 focused_element_hash;
    U64 clicked_element_hash;
    U64 pressed_element_hash;

    static FocusManager Create();
    void Clear();

    void SetScrollDirection(U64 Hash, ScrollDirection Direction);

    void AddElement(U64 Hash, rect Rect);
    void EventMouseMove(int X, int Y);
    void EventMouseDown();
    void EventMouseUp();
    void EventMouseWheel(F32 Delta);

    // For hit tests
    U64 GetImmediateHoverHash(Vector2d Pos);

    bool IsHovered(U64 Hash);
    bool IsFocused(U64 Hash);
    bool IsClicked(U64 Hash);
    bool IsPressed(U64 Hash);
};

#endif

