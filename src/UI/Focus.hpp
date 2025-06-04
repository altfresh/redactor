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
    U64 LifeCount;
    U64 Hash;
    rect Rect;
    bool IsHovered;
    scroll_direction ScrollDirection;
};

struct focus_manager
{
    focus_element *Elements;
    int MouseX;
    int MouseY;

    U64 HoveredElementHash;
    U64 FocusedElementHash;
    U64 ClickedElementHash;
    U64 PressedElementHash;

    static focus_manager Create();
    void Clear();

    void SetScrollDirection(U64 Hash, scroll_direction Direction);

    void AddElement(U64 Hash, rect Rect);
    void EventMouseMove(int X, int Y);
    void EventMouseDown();
    void EventMouseUp();
    void EventMouseWheel(F32 Delta);

    // For hit tests
    U64 GetImmediateHoverHash(vector2d Pos);

    bool IsHovered(U64 Hash);
    bool IsFocused(U64 Hash);
    bool IsClicked(U64 Hash);
    bool IsPressed(U64 Hash);
};

#endif

