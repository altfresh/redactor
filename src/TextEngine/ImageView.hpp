#pragma once

#include "Basics/Math.hpp"
#include "Basics/Types.hpp"
#include "Gfx/Graphics.hpp"
#include "TextEngine/ContentView.hpp"
#include <SDL3/SDL.h>
#include <string>
#include <filesystem>

struct Editor;
struct ResourcePack;

struct ImageView : ContentView
{
  static constexpr ContentKind KIND = ContentKind::IMAGE;
  ImageView() : ContentView(KIND) {}
  // Frees the texture, from the pack Open put it in.
  ~ImageView() override;

  ResourcePack *pack = nullptr;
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
  std::filesystem::file_time_type last_mod_time{};
  U32 poll_counter = 0;

  auto Open(Editor &editor, ResourcePack &resources, std::string_view path) -> bool;
  auto Close(ResourcePack &resources) -> void;
  auto Reload(ResourcePack &resources) -> bool;
  auto Draw(Editor &editor, Rect view, GfxBuilder &gfx, ResourcePack &res) -> void override;
  auto Event(Editor &editor, SDL_Event &event, ResourcePack &res) -> bool override;
  auto UseResources(ResourcePack &res) -> void override;

  auto ZoomIn(Vector2f center = {}, Rect view_rect = {}) -> void;
  auto ZoomOut(Vector2f center = {}, Rect view_rect = {}) -> void;
  auto SetFitMode(bool fit) -> void;
  auto SetZoom100() -> void;
  auto ResetView() -> void;
};
