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
      it = elements.erase(it);
    }
  }
}

auto FocusManager::GetOrCreate(U64 hash) -> FocusElement&
{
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

void FocusManager::AddElement(U64 hash, Rect rect, Rect clip_rect)
{
  Rect actual;
  SDL_GetRectIntersectionFloat(&rect, &clip_rect, &actual);

  auto &elem = GetOrCreate(hash);
  elem.rect = actual;
  elem.clip_rect = clip_rect;
  elem.life_count = LIFE_EXISTING;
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
  F32 best_area = std::numeric_limits<F32>::max();
  for (auto &[key, element] : elements) {
    if (element.interactive && RectContains(element.rect, mouse_x, mouse_y)) {
      F32 area = element.rect.w * element.rect.h;
      if (area < best_area) {
        best_area = area;
        hovered_element_hash = element.hash;
      }
    }
  }
}

void FocusManager::EventMouseDown(int clicks)
{
  focused_element_hash = hovered_element_hash;
  pressed_element_hash = hovered_element_hash;
  clicked_element_hash = hovered_element_hash;
  click_count = clicks;
  mouse_down = true;

#ifdef DEBUG_FOCUS
  printf("FocusManager::EventMouseDown: clicked_hash=%llu, mouse=(%d,%d), element_count=%zu\n",
         clicked_element_hash, mouse_x, mouse_y, elements.size());
#endif
}

void FocusManager::EventMouseUp()
{
  pressed_element_hash = 0;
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
  U64 hash = 0;
  F32 best_area = std::numeric_limits<F32>::max();

  for (auto &[key, element] : elements) {
    if (element.interactive && RectContains(element.rect, pos.x, pos.y)) {
      F32 area = element.rect.w * element.rect.h;
      if (area < best_area) {
        best_area = area;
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
  return hovered_element_hash == hash;
}

bool FocusManager::IsFocused(U64 hash)
{
  return focused_element_hash == hash;
}

bool FocusManager::IsClicked(U64 hash)
{
  return clicked_element_hash == hash;
}

bool FocusManager::IsPressed(U64 hash)
{
  return pressed_element_hash == hash;
}
