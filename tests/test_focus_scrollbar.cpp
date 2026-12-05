#include "test_common.hpp"
#include "UI/Focus.hpp"
#include "UI/Scrollbar.hpp"
#include <cassert>
#include <cmath>

static bool Near(F32 a, F32 b) { return std::fabs(a - b) < 0.01f; }

static void ResetFrame()
{
  ScrollbarSetFrame(1.0f, 0xFFFFFF22, 0xFFFFFF66, {-1, -1});
}

void test_scrollbar_hidden_without_overflow()
{
  ResetFrame();
  Scrollbar bar;
  bar.Place({0, 0, 100, 200}, ScrollAxis::VERTICAL, 200, 0, 0);
  assert(!bar.Visible());
  bar.Place({0, 0, 100, 200}, ScrollAxis::VERTICAL, 0, 50, 0);
  assert(!bar.Visible());
}

void test_scrollbar_thumb_size_and_position()
{
  ResetFrame();
  Scrollbar bar;
  // Half of the content shows: the thumb is half the track.
  bar.Place({0, 0, 100, 200}, ScrollAxis::VERTICAL, 100, 100, 0);
  assert(bar.Visible());
  assert(Near(bar.track.x, 90) && Near(bar.track.w, 10) && Near(bar.track.h, 200));
  assert(Near(bar.thumb.y, 0) && Near(bar.thumb.h, 100));
  bar.Place({0, 0, 100, 200}, ScrollAxis::VERTICAL, 100, 100, 100);
  assert(Near(bar.thumb.y, 100));
  // Offsets out of range are clamped.
  bar.Place({0, 0, 100, 200}, ScrollAxis::VERTICAL, 100, 100, 500);
  assert(Near(bar.thumb.y, 100));
  // A huge document still gets a thumb you can grab.
  bar.Place({0, 0, 100, 200}, ScrollAxis::VERTICAL, 10, 100000, 0);
  assert(Near(bar.thumb.h, 24));
}

void test_scrollbar_horizontal_leaves_corner()
{
  ResetFrame();
  Scrollbar bar;
  bar.Place({10, 20, 300, 100}, ScrollAxis::HORIZONTAL, 300, 300, 0, 10);
  assert(Near(bar.track.y, 110) && Near(bar.track.w, 290) && Near(bar.track.h, 10));
  assert(Near(bar.thumb.w, 145));
}

void test_scrollbar_press_track_and_drag()
{
  ResetFrame();
  Scrollbar bar;
  bar.Place({0, 0, 100, 200}, ScrollAxis::VERTICAL, 100, 100, 0);
  F32 offset = -1;
  assert(!bar.Press(50, 50, &offset));  // beside the bar
  // On the track below the thumb: its middle jumps there.
  assert(bar.Press(95, 150, &offset));
  assert(bar.Dragging() && Near(offset, 100));
  assert(Near(bar.DragTo(95, 50), 0));
  assert(Near(bar.DragTo(95, 100), 50));
  bar.Release();
  assert(!bar.Dragging());
}

void test_scrollbar_press_thumb_keeps_grab_point()
{
  ResetFrame();
  Scrollbar bar;
  bar.Place({0, 0, 100, 200}, ScrollAxis::VERTICAL, 100, 100, 0);
  F32 offset = -1;
  assert(bar.Press(95, 10, &offset));
  assert(Near(offset, 0));  // grabbing the thumb doesn't move it
  assert(Near(bar.DragTo(95, 60), 50));
}

static FocusManager OneElement(U64 hash, Rect rect)
{
  FocusManager focus = FocusManager::Create();
  focus.AddElement(hash, rect, {0, 0, 1000, 1000}, 1);
  return focus;
}

void test_focus_starts_clean()
{
  FocusManager focus = FocusManager::Create();
  assert(focus.mouse_x == 0 && focus.mouse_y == 0);
  assert(!focus.IsHovered(42) && !focus.IsClicked(42));
  focus.EventMouseWheel(1.0f);  // nothing under the mouse, no crash
}

void test_focus_untracked_element_never_hovered_or_clicked()
{
  FocusManager focus = OneElement(7, {0, 0, 10, 10});
  focus.EventMouseMove(500, 500);  // over nothing
  assert(!focus.IsHovered(0));
  focus.EventMouseDown(1);
  assert(!focus.IsClicked(0) && !focus.IsPressed(0) && !focus.IsFocused(0));
  assert(!focus.IsClicked(7));
}

void test_focus_topmost_wins_and_click_lifecycle()
{
  FocusManager focus = FocusManager::Create();
  Rect clip = {0, 0, 1000, 1000};
  focus.AddElement(1, {0, 0, 100, 100}, clip, 1);
  focus.AddElement(2, {20, 20, 10, 10}, clip, 2);  // drawn later, on top
  focus.EventMouseMove(25, 25);
  assert(focus.IsHovered(2) && !focus.IsHovered(1));
  focus.EventMouseMove(50, 50);
  assert(focus.IsHovered(1));

  focus.EventMouseDown(1);
  assert(focus.IsClicked(1) && focus.IsPressed(1) && focus.IsFocused(1) && focus.mouse_held);
  focus.EventMouseUp();
  assert(!focus.IsPressed(1) && focus.IsFocused(1) && !focus.mouse_held);
}

void test_focus_non_interactive_and_clip()
{
  FocusManager focus = FocusManager::Create();
  focus.AddElement(1, {0, 0, 100, 100}, {0, 0, 50, 50}, 1);
  focus.EventMouseMove(75, 75);  // inside the rect, outside its clip
  assert(!focus.IsHovered(1));
  focus.SetInteractive(1, false);
  focus.EventMouseMove(25, 25);
  assert(!focus.IsHovered(1));
}

void test_focus_elements_expire_and_keep_scroll()
{
  FocusManager focus = OneElement(9, {0, 0, 10, 10});
  focus.Get(9)->keep_scroll = true;
  focus.Get(9)->scroll = {0, -40};
  for (int i = 0; i < 3; i++) focus.Clear();
  assert(focus.Get(9) == nullptr);
  assert(Near(focus.GetOrCreate(9).scroll.y, -40));
}

void test_focus_wheel_scrolls_innermost()
{
  FocusManager focus = FocusManager::Create();
  Rect clip = {0, 0, 1000, 1000};
  focus.AddElement(1, {0, 0, 500, 500}, clip, 1);
  focus.AddElement(2, {10, 10, 100, 100}, clip, 2);
  focus.SetScrollDirection(1, ScrollDirection::VERTICAL);
  focus.SetScrollDirection(2, ScrollDirection::HORIZONTAL);
  focus.EventMouseMove(50, 50);
  focus.EventMouseWheel(-1.0f);  // vertical wheel scrolls a horizontal list sideways
  assert(Near(focus.Get(2)->scroll.x, -20) && Near(focus.Get(1)->scroll.y, 0));
  focus.EventMouseMove(300, 300);
  focus.EventMouseWheel(-1.0f);
  assert(Near(focus.Get(1)->scroll.y, -20));
}

void test_focus_scrollbar_drag_takes_mouse()
{
  ResetFrame();
  FocusManager focus = OneElement(5, {0, 0, 100, 200});
  FocusElement *el = focus.Get(5);
  el->scrollbar.Place(el->rect, ScrollAxis::VERTICAL, 100, 100, 0);
  el->scrollbar_order = 2;
  focus.EventMouseMove(95, 150);
  assert(focus.scrollbar_hovered_hash == 5 && !focus.IsHovered(5));
  focus.EventMouseDown(1);
  assert(focus.scrollbar_dragged_hash == 5 && Near(el->scroll.y, -100));
  focus.EventMouseMove(95, 50);
  assert(Near(el->scroll.y, 0));
  focus.EventMouseUp();
  assert(focus.scrollbar_dragged_hash == 0 && !el->scrollbar.Dragging());
}

REGISTER_TEST(test_scrollbar_hidden_without_overflow);
REGISTER_TEST(test_scrollbar_thumb_size_and_position);
REGISTER_TEST(test_scrollbar_horizontal_leaves_corner);
REGISTER_TEST(test_scrollbar_press_track_and_drag);
REGISTER_TEST(test_scrollbar_press_thumb_keeps_grab_point);
REGISTER_TEST(test_focus_starts_clean);
REGISTER_TEST(test_focus_untracked_element_never_hovered_or_clicked);
REGISTER_TEST(test_focus_topmost_wins_and_click_lifecycle);
REGISTER_TEST(test_focus_non_interactive_and_clip);
REGISTER_TEST(test_focus_elements_expire_and_keep_scroll);
REGISTER_TEST(test_focus_wheel_scrolls_innermost);
REGISTER_TEST(test_focus_scrollbar_drag_takes_mouse);
