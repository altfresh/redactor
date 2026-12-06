#include "test_common.hpp"
#include "UI/Focus.hpp"
#include "UI/Scrollbar.hpp"
#include <cassert>
#include <cmath>

static bool Near(F32 a, F32 b)
{
  return std::fabs(a - b) < 0.01f;
}

void test_scrollbar_geometry()
{
  ScrollbarSetFrame(1.0f, 0xFFFFFF22, 0xFFFFFF66, {-1, -1});
  Scrollbar bar;

  // 100 of 400 shows: the thumb is a quarter of the track, at the right edge.
  bar.Place({0, 0, 200, 100}, ScrollAxis::VERTICAL, 100, 300, 0);
  assert(bar.Visible());
  assert(Near(bar.track.x, 200 - ScrollbarThickness()));
  assert(Near(bar.track.h, 100));
  assert(Near(bar.thumb.y, 0) && Near(bar.thumb.h, 25));

  // Scrolled to the end, the thumb is at the end of the track.
  bar.Place({0, 0, 200, 100}, ScrollAxis::VERTICAL, 100, 300, 300);
  assert(Near(bar.thumb.y + bar.thumb.h, 100));

  // A corner left for the other bar shortens the track.
  bar.Place({0, 0, 200, 100}, ScrollAxis::HORIZONTAL, 200, 200, 0, 10);
  assert(Near(bar.track.y, 100 - ScrollbarThickness()));
  assert(Near(bar.track.w, 190));

  // A tiny thumb is kept big enough to grab.
  bar.Place({0, 0, 200, 100}, ScrollAxis::VERTICAL, 100, 100000, 0);
  assert(bar.thumb.h >= 24);

  // Nothing to scroll: no bar.
  bar.Place({0, 0, 200, 100}, ScrollAxis::VERTICAL, 100, 0, 0);
  assert(!bar.Visible());
  assert(!bar.Contains(195, 50));
}

void test_scrollbar_press_and_drag()
{
  ScrollbarSetFrame(1.0f, 0xFFFFFF22, 0xFFFFFF66, {-1, -1});
  Scrollbar bar;
  bar.Place({0, 0, 200, 100}, ScrollAxis::VERTICAL, 100, 300, 0);  // thumb 0..25, travel 75
  F32 x = bar.track.x + 2;

  // A press on the thumb grabs it where it is: no jump.
  F32 offset = -1;
  assert(bar.Press(x, 10, &offset));
  assert(bar.Dragging());
  assert(Near(offset, 0));
  // Dragging it down half its travel scrolls half the way.
  assert(Near(bar.DragTo(x, 10 + 37.5f), 150));
  // Past the ends it stays at them.
  assert(Near(bar.DragTo(x, 1000), 300));
  assert(Near(bar.DragTo(x, -1000), 0));
  bar.Release();
  assert(!bar.Dragging());

  // A press on the track brings the thumb's middle there.
  assert(bar.Press(x, 50, &offset));
  assert(Near(offset, (50 - 12.5f) / 75 * 300));
  bar.Release();

  // A press beside the bar isn't its.
  assert(!bar.Press(10, 50, &offset));
  assert(!bar.Dragging());
}

// What a frame does for a scrolling column: registered, its scrollbar laid out.
static void _AddScroller(FocusManager &focus, U64 hash, Rect rect, UZ order, UZ subtree_end, F32 max)
{
  focus.SetScrollDirection(hash, ScrollDirection::VERTICAL);
  focus.AddElement(hash, rect, {0, 0, 10000, 10000}, order);
  FocusElement &elem = *focus.Get(hash);
  elem.scroll_max = {0, max};
  elem.scrollbar.Place(elem.rect, ScrollAxis::VERTICAL, rect.h, max, -elem.scroll.y);
  elem.scrollbar_order = subtree_end;
}

void test_scrollbar_focus_routing()
{
  ScrollbarSetFrame(1.0f, 0xFFFFFF22, 0xFFFFFF66, {-1, -1});
  FocusManager focus = FocusManager::Create();
  const U64 TREE = 1, ROW = 2, POPUP = 3;
  _AddScroller(focus, TREE, {0, 0, 200, 100}, 0, 5, 300);
  focus.AddElement(ROW, {0, 0, 200, 20}, {0, 0, 10000, 10000}, 1);  // a row of the tree, under its bar

  // Over the bar: the bar, not the row under it.
  focus.EventMouseMove(195, 10);
  assert(focus.scrollbar_hovered_hash == TREE);
  assert(focus.hovered_element_hash == 0);
  // Beside it: the row.
  focus.EventMouseMove(100, 10);
  assert(focus.scrollbar_hovered_hash == 0);
  assert(focus.hovered_element_hash == ROW);

  // A press on the track jumps there, and dragging scrolls.
  focus.EventMouseMove(195, 50);
  focus.EventMouseDown(1);
  assert(focus.scrollbar_dragged_hash == TREE);
  assert(focus.clicked_element_hash == 0);
  assert(Near(focus.Get(TREE)->scroll.y, -(50 - 12.5f) / 75 * 300));
  focus.EventMouseMove(100, 1000);  // dragging leaves the bar: still the bar's
  assert(Near(focus.Get(TREE)->scroll.y, -300));
  assert(focus.hovered_element_hash == 0);
  focus.EventMouseUp();
  assert(focus.scrollbar_dragged_hash == 0);
  assert(!focus.Get(TREE)->scrollbar.Dragging());

  // A popup drawn after the tree, over its bar, keeps the mouse.
  focus.AddElement(POPUP, {150, 0, 100, 30}, {0, 0, 10000, 10000}, 6);
  focus.EventMouseMove(195, 10);
  assert(focus.scrollbar_hovered_hash == 0);
  assert(focus.hovered_element_hash == POPUP);
}

// An element without an ID has hash 0. Calls on it (here SetPointerCursor
// before SetID, as the SQLite table rows did) must not register a "0" element:
// Get(0), with no scrollbar dragged, found it, and every mouse move after that
// was taken for a drag, so nothing could be hovered or clicked.
void test_focus_ignores_untracked_hash()
{
  ScrollbarSetFrame(1.0f, 0xFFFFFF22, 0xFFFFFF66, {-1, -1});
  FocusManager focus = FocusManager::Create();
  const U64 BUTTON = 7;
  focus.SetPointerCursor(0, true);
  focus.SetInteractive(0, true);
  focus.SetScrollDirection(0, ScrollDirection::VERTICAL);
  focus.AddElement(BUTTON, {0, 0, 100, 30}, {0, 0, 10000, 10000}, 1);
  assert(focus.Get(0) == nullptr);

  focus.EventMouseMove(50, 15);
  assert(focus.hovered_element_hash == BUTTON);
  focus.EventMouseDown(1);
  assert(focus.clicked_element_hash == BUTTON);
}

REGISTER_TEST(test_scrollbar_geometry);
REGISTER_TEST(test_scrollbar_press_and_drag);
REGISTER_TEST(test_scrollbar_focus_routing);
REGISTER_TEST(test_focus_ignores_untracked_hash);

void test_scrollbar_tiny_and_scaled()
{
  // A track shorter than the minimum thumb: the thumb fills it and dragging
  // goes nowhere, rather than dividing by zero.
  Scrollbar bar;
  bar.Place({0, 0, 100, 10}, ScrollAxis::VERTICAL, 5, 100, 50);
  assert(bar.Visible() && Near(bar.thumb.h, 10) && Near(bar.thumb.y, 0));
  F32 offset = -1;
  assert(bar.Press(95, 5, &offset));
  assert(offset == 0 && bar.DragTo(95, 1000) == 0);

  // No room across it: hidden, and presses fall through.
  bar.Place({0, 0, 0, 200}, ScrollAxis::VERTICAL, 100, 100, 0);
  assert(!bar.Visible() && !bar.Press(0, 10, &offset) && !bar.Dragging());

  // An offset past either end pins the thumb to that end.
  bar.Place({0, 0, 100, 200}, ScrollAxis::VERTICAL, 100, 100, -50);
  assert(Near(bar.thumb.y, 0));

  // At 2x scale the bar is twice as thick and the minimum thumb twice as long.
  ScrollbarSetFrame(2.0f, 0xFFFFFF22, 0xFFFFFF66, {-1, -1});
  bar.Place({0, 0, 100, 200}, ScrollAxis::VERTICAL, 1, 100000, 0);
  assert(Near(bar.track.w, 20) && Near(bar.track.x, 80) && Near(bar.thumb.h, 48));
  ScrollbarSetFrame(1.0f, 0xFFFFFF22, 0xFFFFFF66, {-1, -1});
}
REGISTER_TEST(test_scrollbar_tiny_and_scaled);
