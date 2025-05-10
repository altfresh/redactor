#ifndef FOCUS_HPP
#define FOCUS_HPP

#include "Basics/Defines.hpp"

enum class scroll_direction
{
    None,
    Horizontal,
    Vertical
};

struct focus_element
{
    u64 LifeCount;
    u64 Hash;
    rect Rect;
    bool IsHovered;
    scroll_direction ScrollDirection;
};

struct focus_manager
{
    focus_element *Elements;
    int MouseX;
    int MouseY;

    u64 HoveredElementHash;
    u64 FocusedElementHash;
    u64 ClickedElementHash;
    u64 PressedElementHash;

    static focus_manager Create();
    void Clear();

    void SetScrollDirection(u64 Hash, scroll_direction Direction);

    void AddElement(u64 Hash, rect Rect);
    void EventMouseMove(int X, int Y);
    void EventMouseDown();
    void EventMouseUp();
    void EventMouseWheel(f32 Delta);

    // For hit tests
    u64 GetImmediateHoverHash(vector2d Pos);

    bool IsHovered(u64 Hash);
    bool IsFocused(u64 Hash);
    bool IsClicked(u64 Hash);
    bool IsPressed(u64 Hash);
};

#endif

