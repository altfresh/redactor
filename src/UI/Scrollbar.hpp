#pragma once

#include "Basics/Math.hpp"
#include "Gfx/Graphics.hpp"

// The one scrollbar everything that scrolls has: the UI's scrolling columns
// (the file tree, the other sidebars, popups), the editor, the terminal and
// the table view. It lies over the end edge of what scrolls, its thumb shown
// while there is more to see than fits; the track shows under the mouse.
// Dragging the thumb scrolls, and a press on the track jumps there (and goes
// on as a drag).
//
// The owner keeps one per axis, lays it out each frame with Place() (or
// Hide()s it), draws it over its content and hands it the mouse: Press() on a
// button down over it, DragTo() while Dragging(), Release() on the button up.

enum class ScrollAxis
{
  VERTICAL,
  HORIZONTAL,
};

struct Scrollbar
{
  ScrollAxis axis = ScrollAxis::VERTICAL;
  Rect track = {};  // pixels; empty while hidden
  Rect thumb = {};
  F32 max_offset = 0;  // the owner's units
  bool dragging = false;
  F32 grab = 0;  // where along the thumb it was grabbed, pixels from its start

  // Lays the bar along the end edge of `area` (its right edge, or its bottom
  // one), shortened by `end_gap` pixels to leave a corner for the other bar.
  // `viewport` is how much of the content shows and `offset` how far it is
  // scrolled (0 to `max`), all in one unit, any.
  void Place(Rect area, ScrollAxis along, F32 viewport, F32 max, F32 offset, F32 end_gap = 0);
  void Hide();
  bool Visible() const;
  bool Contains(F32 x, F32 y) const;

  // A left button press at (x, y): true if it's on the bar, which then drags.
  // `offset` is where to scroll to: a press on the track brings the thumb's
  // middle there; one on the thumb keeps it where it is.
  bool Press(F32 x, F32 y, F32 *offset);
  // While Dragging(): the offset for the mouse at (x, y).
  auto DragTo(F32 x, F32 y) const -> F32;
  void Release();
  bool Dragging() const { return this->dragging; }

  void Draw(GfxBuilder &gfx) const;
};

// What every scrollbar drawn this frame shares, set by the window before it
// draws: its scale, the color scheme's scrollbar colors and the mouse (in
// pixels), for the track under it.
void ScrollbarSetFrame(F32 scale, Rgba track, Rgba thumb, Vector2f mouse);
// How thick a bar is, in pixels.
auto ScrollbarThickness() -> F32;
