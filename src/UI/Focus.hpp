#pragma once

#include "Basics/Math.hpp"
#include "UI/Scrollbar.hpp"
#include <unordered_map>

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
  bool interactive;
  bool pointer_cursor;
  Vector2f scroll;
  Vector2f scroll_max; // how far it can scroll (layout units, not pixels), as of the last layout
  ScrollDirection scroll_direction;
  // Keep `scroll` when the element goes (see FocusManager::kept_scroll).
  bool keep_scroll;
  // When it was drawn this frame, among the others: what's drawn later is
  // over it.
  UZ order;
  // A scrolling element's, laid out as it's drawn (over its children: its
  // `order` is the last of theirs).
  Scrollbar scrollbar;
  UZ scrollbar_order;
};

struct FocusManager
{
  std::unordered_map<U64, FocusElement> elements;
  // Elements go a few frames after they stop being drawn, their scroll with
  // them. Those marked keep_scroll (a page in a tab) leave it here, and get
  // it back when they're drawn again.
  std::unordered_map<U64, Vector2f> kept_scroll;
  // What GetOrCreate(0) hands out: an element without an ID (hash 0) isn't
  // kept, so Get(0) finds nothing (0 means "none" in the hashes below).
  FocusElement untracked = {};
  I32 mouse_x = 0;
  I32 mouse_y = 0;

  // 0 is "none", so an element without an ID (hash 0) is never hovered,
  // focused, clicked or pressed.
  U64 hovered_element_hash = 0;
  U64 focused_element_hash = 0;
  U64 clicked_element_hash = 0;
  U64 pressed_element_hash = 0;
  int click_count = 0;
  bool mouse_down = false;
  // Whether the left button is held, from this window's press to its release
  // (mouse_down only lasts the frame of the press). Drags ask this, not SDL's
  // global mouse state, which events handed to the window don't pass through.
  bool mouse_held = false;
  // The element whose scrollbar is under the mouse (and nothing drawn over
  // it), or is being dragged. Neither hovers anything else.
  U64 scrollbar_hovered_hash = 0;
  U64 scrollbar_dragged_hash = 0;

  static
  auto Create() -> FocusManager;
  void Clear();

  auto GetOrCreate(U64 hash) -> FocusElement&;
  void SetScrollDirection(U64 hash, ScrollDirection direction);
  void SetInteractive(U64 hash, bool interactive);
  void SetPointerCursor(U64 hash, bool pointer_cursor);
  void AddElement(U64 hash, Rect rect, Rect clip_rect, UZ order = 0);
  void EventMouseMove(int x, int y);
  void EventMouseDown(int clicks);
  void EventMouseUp();
  void EventMouseWheel(F32 delta_y, F32 delta_x = 0.0f);

  // For hit tests
  auto GetImmediateHoverHash(Vector2f pos) -> U64;

  auto Get(U64 hash) -> FocusElement*;

  bool IsHovered(U64 hash);
  bool IsFocused(U64 hash);
  bool IsClicked(U64 hash);
  bool IsPressed(U64 hash);
};
