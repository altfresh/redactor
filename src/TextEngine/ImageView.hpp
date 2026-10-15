#pragma once

#include "Basics/Math.hpp"
#include "Basics/Types.hpp"
#include "Gfx/Graphics.hpp"
#include <SDL3/SDL.h>
#include <string>

struct Editor;
struct ResourcePack;

struct ImageView
{
  std::string image_res_id;
  std::string file_path;
  F32 image_w = 0;
  F32 image_h = 0;
  size_t file_size = 0;
  F32 zoom = 1.0f;
  F32 pan_x = 0;
  F32 pan_y = 0;
  bool fit_mode = true;
  bool is_panning = false;
  F32 drag_start_x = 0;
  F32 drag_start_y = 0;
  F32 pan_start_x = 0;
  F32 pan_start_y = 0;
  bool loaded = false;
  std::string error_msg;

  auto Open(Editor &editor, ResourcePack &resources, std::string_view path) -> bool;
  auto Close(ResourcePack &resources) -> void;
  auto Draw(Editor &editor, Rect view, GfxBuilder &gfx, ResourcePack &res) -> void;
  auto Event(Editor &editor, SDL_Event &event, ResourcePack &res) -> bool;

  auto ZoomIn(Vector2f center = {}) -> void;
  auto ZoomOut(Vector2f center = {}) -> void;
  auto SetFitMode(bool fit) -> void;
  auto SetZoom100() -> void;
  auto ResetView() -> void;
};
