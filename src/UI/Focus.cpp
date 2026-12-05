#include "Focus.hpp"
#include "SDL3/SDL_rect.h"
#include <limits>

#define LIFE_EXISTING 2  // Frames an existing element stays alive after re-registration
#define LIFE_NEW      3  // Frames a newly added element stays alive (extra frame for first-frame setup)

static
bool RectContains(Rect rect, I64 x, I64 y)
{
  return x >= rect.x && x <= rect.x + rect.w && y >= rect.y && y <= rect.y + rect.h;
}

auto FocusManager::Create() -> FocusManager
{
  FocusManager Manager;
  return Manager;
}

void FocusManager::Clear()
{
  mouse_down = false;
  for (auto it = elements.begin(); it != elements.end(); ) {
    if (it->second.life_count > 1) {
      it->second.life_count--;
      ++it;
    } else {
      if (it->second.keep_scroll) this->kept_scroll[it->first] = it->second.scroll;
      if (this->scrollbar_hovered_hash == it->first) this->scrollbar_hovered_hash = 0;
      if (this->scrollbar_dragged_hash == it->first) this->scrollbar_dragged_hash = 0;
      it = elements.erase(it);
    }
  }
}

auto FocusManager::GetOrCreate(U64 hash) -> FocusElement&
{
  if (hash == 0) {
    this->untracked = {};
    return this->untracked;
  }

  auto it = elements.find(hash);
  if (it != elements.end()) {
    return it->second;
  }

  FocusElement elem = {};
  elem.hash = hash;
  elem.interactive = true;
  elem.pointer_cursor = false;
  elem.scroll_direction = ScrollDirection::NONE;
  elem.life_count = LIFE_NEW;
  if (auto kept = this->kept_scroll.find(hash); kept != this->kept_scroll.end()) {
    elem.scroll = kept->second;
    elem.keep_scroll = true;
    this->kept_scroll.erase(kept);
  }
  auto [inserted_it, _] = elements.emplace(hash, elem);
  return inserted_it->second;
}

void FocusManager::SetScrollDirection(U64 hash, ScrollDirection direction)
{
  GetOrCreate(hash).scroll_direction = direction;
}

void FocusManager::AddElement(U64 hash, Rect rect, Rect clip_rect, UZ order)
{
  Rect actual;
  SDL_GetRectIntersectionFloat(&rect, &clip_rect, &actual);

  auto &elem = GetOrCreate(hash);
  elem.rect = actual;
  elem.clip_rect = clip_rect;
  elem.life_count = LIFE_EXISTING;
  elem.order = order;
}

// Scrolls `elem` to `offset` along its scrollbar.
static void _ScrollTo(FocusElement &elem, F32 offset)
{
  if (elem.scrollbar.axis == ScrollAxis::VERTICAL) {
    elem.scroll.y = -offset;
  } else {
    elem.scroll.x = -offset;
  }
}

void FocusManager::SetInteractive(U64 hash, bool interactive)
{
  GetOrCreate(hash).interactive = interactive;
}

void FocusManager::SetPointerCursor(U64 hash, bool pointer_cursor)
{
  GetOrCreate(hash).pointer_cursor = pointer_cursor;
}

void FocusManager::EventMouseMove(I32 x, I32 y)
{
  mouse_x = x;
  mouse_y = y;

  hovered_element_hash = 0;
  if (FocusElement *dragged = this->Get(this->scrollbar_dragged_hash)) {
    _ScrollTo(*dragged, dragged->scrollbar.DragTo(x, y));
    return;
  }

  // The one drawn last under the pointer is on top.
  UZ best_order = 0;
  for (auto &[key, element] : elements) {
    if (element.interactive && RectContains(element.rect, mouse_x, mouse_y)) {
      if (hovered_element_hash == 0 || element.order > best_order) {
        best_order = element.order;
        hovered_element_hash = element.hash;
      }
    }
  }

  // A scrollbar is over what it scrolls (and whatever was drawn before), so
  // it wins over a row under it; not over a popup drawn after it.
  scrollbar_hovered_hash = 0;
  FocusElement *bar_owner = nullptr;
  for (auto &[key, element] : elements) {
    if (element.scrollbar.Contains(mouse_x, mouse_y) && (!bar_owner || element.scrollbar_order > bar_owner->scrollbar_order)) {
      bar_owner = &element;
    }
  }
  FocusElement *hovered = this->Get(hovered_element_hash);
  if (bar_owner && (!hovered || hovered->order < bar_owner->scrollbar_order)) {
    scrollbar_hovered_hash = bar_owner->hash;
    hovered_element_hash = 0;
  }
}

void FocusManager::EventMouseDown(int clicks)
{
  if (FocusElement *owner = this->Get(this->scrollbar_hovered_hash)) {
    F32 offset = 0;
    if (owner->scrollbar.Press(mouse_x, mouse_y, &offset)) {
      _ScrollTo(*owner, offset);
      scrollbar_dragged_hash = owner->hash;
    }
  }

  focused_element_hash = hovered_element_hash;
  pressed_element_hash = hovered_element_hash;
  clicked_element_hash = hovered_element_hash;
  click_count = clicks;
  mouse_down = true;
  mouse_held = true;

#ifdef DEBUG_FOCUS
  printf("FocusManager::EventMouseDown: clicked_hash=%llu, mouse=(%d,%d), element_count=%zu\n",
         clicked_element_hash, mouse_x, mouse_y, elements.size());
#endif
}

void FocusManager::EventMouseUp()
{
  pressed_element_hash = 0;
  mouse_held = false;
  if (FocusElement *dragged = this->Get(this->scrollbar_dragged_hash)) dragged->scrollbar.Release();
  scrollbar_dragged_hash = 0;
}

void FocusManager::EventMouseWheel(F32 delta_y, F32 delta_x)
{
  U64 hash = 0;
  F32 best_area = std::numeric_limits<F32>::max();

  for (auto &[key, element] : elements) {
    if (element.scroll_direction != ScrollDirection::NONE && RectContains(element.rect, mouse_x, mouse_y)) {
      F32 area = element.rect.w * element.rect.h;
      if (area < best_area) {
        best_area = area;
        hash = element.hash;
      }
    }
  }

  auto it = elements.find(hash);
  if (it != elements.end()) {
    if (it->second.scroll_direction == ScrollDirection::VERTICAL) {
      F32 d = (delta_y != 0.0f) ? delta_y : delta_x;
      it->second.scroll.y += d * 20.0f;
    } else if (it->second.scroll_direction == ScrollDirection::HORIZONTAL) {
      // For horizontal elements (such as tab bar), prioritize delta_x if non-zero,
      // otherwise allow vertical scroll wheel (delta_y) to scroll horizontally.
      F32 d = (delta_x != 0.0f) ? delta_x : delta_y;
      it->second.scroll.x += d * 20.0f;
    }
  }
}

auto FocusManager::GetImmediateHoverHash(Vector2f pos) -> U64
{
  // The one drawn last under the pointer is on top (a modal's backdrop is over
  // what's behind it, whatever its size).
  U64 hash = 0;
  UZ best_order = 0;

  for (auto &[key, element] : elements) {
    if (element.interactive && RectContains(element.rect, pos.x, pos.y)) {
      if (hash == 0 || element.order > best_order) {
        best_order = element.order;
        hash = element.hash;
      }
    }
  }

  return hash;
}

auto FocusManager::Get(U64 hash) -> FocusElement*
{
  auto it = elements.find(hash);
  if (it != elements.end()) {
    return &it->second;
  }
  return nullptr;
}

bool FocusManager::IsHovered(U64 hash)
{
  return hash != 0 && hovered_element_hash == hash;
}

bool FocusManager::IsFocused(U64 hash)
{
  return hash != 0 && focused_element_hash == hash;
}

bool FocusManager::IsClicked(U64 hash)
{
  return hash != 0 && clicked_element_hash == hash;
}

bool FocusManager::IsPressed(U64 hash)
{
  return hash != 0 && pressed_element_hash == hash;
}
