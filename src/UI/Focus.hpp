#ifndef FOCUS_HPP
#define FOCUS_HPP

#include "Basics/Defines.hpp"

struct focus_element
{
    u64 Hash;
    rect Rect;
    bool IsHovered;
};

struct focus_manager
{
    focus_element *Elements;
    usz ElementCount;
    int MouseX;
    int MouseY;

    u64 HoveredElementHash;
    u64 FocusedElementHash;
    u64 ClickedElementHash;
    u64 PressedElementHash;

    static focus_manager Create();
    void Clear();

    void AddElement(u64 Hash, rect Rect);
    void EventMouseMove(int X, int Y);
    void EventMouseDown();
    void EventMouseUp();

    // For hit tests
    u64 GetImmediateHoverHash(vector2d Pos);

    bool IsHovered(u64 Hash);
    bool IsFocused(u64 Hash);
    bool IsClicked(u64 Hash);
    bool IsPressed(u64 Hash);
};

#endif

