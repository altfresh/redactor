#pragma once

#include "Basics/Types.hpp"
#include "SDL3/SDL_events.h"
#include "UI/TextInput.hpp"

// Keys for a list picker (action menu, file switcher, symbol picker, plugin
// quick pick), once its search box has had first refusal of the event:
// Escape closes, Up/Down move the selection within the rows, Enter asks for
// the chosen row to run. Returns false for any other key so the caller can
// still handle it. Callers handle their own extras (such as Escape's
// callback) before calling this.
inline bool HandlePickerNavKey(const SDL_Event &event, bool &open, IZ &selected, IZ item_count, bool &execute)
{
  if (event.type != SDL_EVENT_KEY_DOWN) return false;
  if (event.key.key == SDLK_ESCAPE) {
    open = false;
  } else if (event.key.key == SDLK_DOWN) {
    if (selected + 1 < item_count) selected++;
  } else if (event.key.key == SDLK_UP) {
    if (selected > 0) selected--;
  } else if (event.key.key == SDLK_RETURN || event.key.key == SDLK_KP_ENTER) {
    execute = true;
  } else {
    return false;
  }
  return true;
}

// The state every list picker shares: whether it is open, its search box, the
// selected row, how many rows the last frame drew, and the one-shot flags the
// event handler and the UI pass (execute: Enter pressed; hovered: the mouse is
// over the picker). Each picker derives from it and adds its own data.
struct PickerState
{
  bool open = false;
  IZ selected = 0;
  IZ item_count = 0;
  bool execute = false;
  bool hovered = false;
  TextInput search;

  // HandlePickerNavKey on this picker's own fields.
  bool HandleNavKey(const SDL_Event &event)
  {
    return HandlePickerNavKey(event, open, selected, item_count, execute);
  }
};
