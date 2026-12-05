#pragma once

#include "UI/Builder.hpp"
#include <string>
#include <SDL3/SDL.h>

struct TextInput {
  std::string buf;
  size_t cursor = 0;
  size_t sel_start = (size_t)-1;
  bool focused = false;

  bool HasSelection() const;
  void DeleteSelection();
  // Snaps cursor and sel_start to glyph boundaries inside buf.
  void Clamp();

  // Returns true if the event was consumed by the text input.
  bool HandleEvent(SDL_Event &event);
  
  // Render the text input. Call this inside your view.
  // Returns true if the input was clicked in this frame.
  // `id` names its element (for hover, clicks, focus); without one the
  // placeholder does, so two inputs with the same placeholder need ids.
  bool Render(UiBuilder &ui, const char *placeholder = "", bool expand = true, const char *id = nullptr);
};
