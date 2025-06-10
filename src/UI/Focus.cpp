#include "Focus.hpp"
#include <assert.h>
#include <stdio.h>

#define MAX_ELEMENTS 4096

static FocusElement *GetElement(FocusManager *manager, U64 hash)
{
  for (U32 i = 0; i < MAX_ELEMENTS; i++) {
    if (manager->elements[i].life_count > 0 && manager->elements[i].hash == hash) {
      return &manager->elements[i];
    }
  }

  return NULL;
}

static bool RectContains(Rect rect, I64 x, I64 y)
{
  return x >= rect.x && x <= rect.x + rect.w && y >= rect.y && y <= rect.y + rect.h;
}

FocusManager FocusManager::Create()
{
  FocusManager Manager;
  Manager.elements = (FocusElement *)calloc(MAX_ELEMENTS, sizeof(FocusElement));
  return Manager;
}

void FocusManager::Clear()
{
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

void FocusManager::AddElement(U64 hash, Rect rect)
{
  clicked_element_hash = 0;

  FocusElement *element = GetElement(this, hash);
  if (element) {
    element->rect = rect;
    return;
  }

  for (U32 i = 0; i < MAX_ELEMENTS; i++)
  {
    if (elements[i].life_count == 0)
    {
      elements[i] = {};
      elements[i].hash = hash;
      elements[i].rect = rect;
      elements[i].life_count = 2;
      return;
    }
  }
}

void FocusManager::EventMouseMove(I32 x, I32 y)
{
  mouse_x = x;
  mouse_y = y;

  for (U32 i = 0; i < MAX_ELEMENTS; i++)
  {
    FocusElement *element = &elements[i];
    if (element->life_count > 0 && RectContains(element->rect, mouse_x, mouse_y))
    {
      element->is_hovered = true;
      hovered_element_hash = element->hash;
    }
  }
}

void FocusManager::EventMouseDown()
{
  focused_element_hash = hovered_element_hash;
  pressed_element_hash = hovered_element_hash;
  clicked_element_hash = hovered_element_hash;
}

void FocusManager::EventMouseUp()
{
  pressed_element_hash = 0;
}

void FocusManager::EventMouseWheel(F32 delta)
{
  FocusElement *element = GetElement(this, hovered_element_hash);
  if (element) {
    if (element->scroll_direction == ScrollDirection::VERTICAL) {
      element->rect.y += delta;
    } else if (element->scroll_direction == ScrollDirection::HORIZONTAL) {
      element->rect.x += delta;
    }
  }
}

U64 FocusManager::GetImmediateHoverHash(Vector2d pos)
{
  U64 hash = 0;

  for (U32 i = 0; i < MAX_ELEMENTS; i++) {
    FocusElement *element = &elements[i];
    if (element->life_count > 0 && RectContains(element->rect, pos.x, pos.y)) {
      hash = element->hash;
    }
  }

  return hash;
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
