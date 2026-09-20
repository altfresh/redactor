#pragma once

#include <SDL3/SDL_events.h>

// SDL reports mouse positions in window units, but the UI is laid out and
// hit-tested in render pixels; on a HiDPI display the two differ by
// SDL_GetWindowPixelDensity. Every mouse event that carries a position has to
// be converted, or hover and scroll targeting land in the wrong place: a wheel
// event over the editor at 2x was tested at half its real coordinates, which
// falls inside the sidebar tree, so the tree scrolled and the editor did not.
// (The wheel deltas themselves, wheel.x/y, are not positions and stay as-is.)
inline void ScaleMouseEventToPixels(SDL_Event &event, float pixel_ratio)
{
  switch (event.type) {
  case SDL_EVENT_MOUSE_MOTION:
    event.motion.x *= pixel_ratio;
    event.motion.y *= pixel_ratio;
    event.motion.xrel *= pixel_ratio;
    event.motion.yrel *= pixel_ratio;
    break;
  case SDL_EVENT_MOUSE_BUTTON_DOWN:
  case SDL_EVENT_MOUSE_BUTTON_UP:
    event.button.x *= pixel_ratio;
    event.button.y *= pixel_ratio;
    break;
  case SDL_EVENT_MOUSE_WHEEL:
    event.wheel.mouse_x *= pixel_ratio;
    event.wheel.mouse_y *= pixel_ratio;
    break;
  default:
    break;
  }
}
