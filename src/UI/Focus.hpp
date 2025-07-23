#pragma once

#include "Basics/Math.hpp"

enum class ScrollDirection
{
  NONE,
  HORIZONTAL,
  VERTICAL
};

struct FocusElement
{
  U64 life_count;
  U64 hash;
  Rect rect;
  Rect clip_rect;
  bool is_hovered;
  Vector2f scroll;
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
  
  void SetScrollDirection(U64 hash, ScrollDirection direction);
  
  void AddElement(U64 hash, Rect rect, Rect clip_rect);
  void EventMouseMove(int x, int y);
  void EventMouseDown();
  void EventMouseUp();
  void EventMouseWheel(F32 delta);
  
  // For hit tests
  U64 GetImmediateHoverHash(Vector2f pos);
  
  FocusElement *Get(U64 hash);

  bool IsHovered(U64 hash);
  bool IsFocused(U64 hash);
  bool IsClicked(U64 hash);
  bool IsPressed(U64 hash);
};
