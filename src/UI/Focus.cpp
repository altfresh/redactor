#include "Focus.hpp"
#include <assert.h>
#include <stdio.h>

#define MAX_ELEMENTS 4096

static FocusElement *GetElement(FocusManager *manager, U64 hash)
{
  for (U32 i = 0; i < MAX_ELEMENTS; i++)
  {
    if (manager->elements[i].life_count > 0 && manager->elements[i].hash == hash)
    {
      return &manager->elements[i];
    }
  }

  return NULL;
}

static bool RectContains(rect rect, I64 x, I64 y)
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
  for (U32 i = 0; i < MAX_ELEMENTS; i++)
  {
    if (elements[i].life_count > 0)
    {
      elements[i].life_count--;
    }
  }
}

void FocusManager::SetScrollDirection(U64 Hash, ScrollDirection Direction)
{
  FocusElement *element = GetElement(this, Hash);
  if (element)
  {
    element->scroll_direction = Direction;
  }
}

void FocusManager::AddElement(U64 Hash, rect Rect)
{
  clicked_element_hash = 0;

  FocusElement *Element = GetElement(this, Hash);
  if (Element)
  {
    Element->rect = Rect;
    return;
  }

  for (U32 i = 0; i < MAX_ELEMENTS; i++)
  {
    if (elements[i].life_count == 0)
    {
      elements[i] = {};
      elements[i].hash = Hash;
      elements[i].rect = Rect;
      elements[i].life_count = 2;
      return;
    }
  }
}

void FocusManager::EventMouseMove(int X, int Y)
{
  mouse_x = X;
  mouse_y = Y;

  for (U32 i = 0; i < MAX_ELEMENTS; i++)
  {
    FocusElement *Element = &elements[i];
    if (Element->life_count > 0 && RectContains(Element->rect, mouse_x, mouse_y))
    {
      Element->is_hovered = true;
      hovered_element_hash = Element->hash;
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

void FocusManager::EventMouseWheel(F32 Delta)
{
  FocusElement *Element = GetElement(this, hovered_element_hash);
  if (Element)
  {
    if (Element->scroll_direction == ScrollDirection::Vertical)
    {
      Element->rect.y += Delta;
    }
    else if (Element->scroll_direction == ScrollDirection::Horizontal)
    {
      Element->rect.x += Delta;
    }
  }
}

U64 FocusManager::GetImmediateHoverHash(Vector2d Pos)
{
  U64 Hash = 0;

  for (U32 i = 0; i < MAX_ELEMENTS; i++)
  {
    FocusElement *Element = &elements[i];
    if (Element->life_count > 0 && RectContains(Element->rect, Pos.x, Pos.y))
    {
      Hash = Element->hash;
    }
  }

  return Hash;
}

bool FocusManager::IsHovered(U64 Hash)
{
  return hovered_element_hash == Hash;
}

bool FocusManager::IsFocused(U64 Hash)
{
  return focused_element_hash == Hash;
}

bool FocusManager::IsClicked(U64 Hash)
{
  return clicked_element_hash == Hash;
}

bool FocusManager::IsPressed(U64 Hash)
{
  return pressed_element_hash == Hash;
}
