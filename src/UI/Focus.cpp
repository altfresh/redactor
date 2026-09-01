#include "Focus.hpp"
#include "SDL3/SDL_rect.h"
#include <assert.h>
#include <stdio.h>
#include "Doctor/Doctor.hpp"

#define MAX_ELEMENTS 4096
#define LIFE_EXISTING 2  // Frames an existing element stays alive after re-registration
#define LIFE_NEW      3  // Frames a newly added element stays alive (extra frame for first-frame setup)

static
auto GetElement(FocusManager *manager, U64 hash) -> FocusElement*
{
  for (U32 i = 0; i < MAX_ELEMENTS; i++) {
    if (manager->elements[i].life_count > 0 && manager->elements[i].hash == hash) {
      return &manager->elements[i];
    }
  }

  return NULL;
}

static
bool RectContains(Rect rect, I64 x, I64 y)
{
  return x >= rect.x && x <= rect.x + rect.w && y >= rect.y && y <= rect.y + rect.h;
}

auto FocusManager::Create() -> FocusManager 
{
  FocusManager Manager;
  Manager.elements = (FocusElement *)calloc(MAX_ELEMENTS, sizeof(FocusElement));
  return Manager;
}

void FocusManager::Clear()
{
  mouse_down = false;
  for (U32 i = 0; i < MAX_ELEMENTS; i++) {
    if (elements[i].life_count > 0) {
      elements[i].life_count--;
    }
  }
}

void FocusManager::SetScrollDirection(U64 hash, ScrollDirection direction)
{
  FocusElement *element = GetElement(this, hash);
  if (element) {
    element->scroll_direction = direction;
  }
}

void FocusManager::AddElement(U64 hash, Rect rect, Rect clip_rect)
{
  clicked_element_hash = 0;

  FocusElement *element = GetElement(this, hash);
  if (element) {
    Rect actual;
    SDL_GetRectIntersectionFloat(&rect, &clip_rect, &actual);
    element->rect = actual;
    element->clip_rect = clip_rect;
    element->life_count = LIFE_EXISTING;
    return;
  }

  for (U32 i = 0; i < MAX_ELEMENTS; i++) {
    if (elements[i].life_count == 0) {
      Rect actual;
      SDL_GetRectIntersectionFloat(&rect, &clip_rect, &actual);
      elements[i] = {};
      elements[i].hash = hash;
      elements[i].rect = actual;
      elements[i].clip_rect = clip_rect;
      elements[i].interactive = true;
      elements[i].pointer_cursor = false;
      elements[i].life_count = LIFE_NEW;
      return;
    }
  }
}

void FocusManager::SetInteractive(U64 hash, bool interactive)
{
  FocusElement *element = GetElement(this, hash);
  if (element) {
    element->interactive = interactive;
  }
}

void FocusManager::SetPointerCursor(U64 hash, bool pointer_cursor)
{
  FocusElement *element = GetElement(this, hash);
  if (element) {
    element->pointer_cursor = pointer_cursor;
  }
}

void FocusManager::EventMouseMove(I32 x, I32 y)
{
  mouse_x = x;
  mouse_y = y;
  
  hovered_element_hash = 0;
  for (U32 i = 0; i < MAX_ELEMENTS; i++) {
    FocusElement *element = &elements[i];
    if (element->life_count > 0 && element->interactive && RectContains(element->rect, mouse_x, mouse_y)) {
      hovered_element_hash = element->hash;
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
}

void FocusManager::EventMouseUp()
{
  pressed_element_hash = 0;
}

void FocusManager::EventMouseWheel(F32 delta)
{
  U64 hash = 0;

  for (U32 i = 0; i < MAX_ELEMENTS; i++) {
    FocusElement *element = &elements[i];
    if (element->life_count > 0 && element->scroll_direction != ScrollDirection::NONE && RectContains(element->rect, mouse_x, mouse_y)) {
      hash = element->hash;
    }
  }


  FocusElement *element = GetElement(this, hash);
  if (element) {
    if (element->scroll_direction == ScrollDirection::VERTICAL) {
      element->scroll.y += delta*20;
    } else if (element->scroll_direction == ScrollDirection::HORIZONTAL) {
      element->scroll.x += delta*20;
    }
  }
}

auto FocusManager::GetImmediateHoverHash(Vector2f pos) -> U64
{
  U64 hash = 0;

  for (U32 i = 0; i < MAX_ELEMENTS; i++) {
    FocusElement *element = &elements[i];
    if (element->life_count > 0 && element->interactive && RectContains(element->rect, pos.x, pos.y)) {
      hash = element->hash;
    }
  }

  return hash;
}

auto FocusManager::Get(U64 hash) -> FocusElement*
{
  return GetElement(this, hash);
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
