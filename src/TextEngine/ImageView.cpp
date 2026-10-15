#include "ImageView.hpp"
#include "TextEngine/Editor.hpp"
#include "Gfx/ResourcePack.hpp"
#include "Basics/FS.hpp"
#include "Basics/TempStringBuf.hpp"
#include <filesystem>
#include <algorithm>
#include <cmath>

static std::string _FormatSize(size_t bytes)
{
  if (bytes < 1024) return std::to_string(bytes) + " B";
  if (bytes < 1024 * 1024) return TempStringBuf::Fmt("%.1f KB", bytes / 1024.0f).data;
  return TempStringBuf::Fmt("%.2f MB", bytes / (1024.0f * 1024.0f)).data;
}

auto ImageView::Open(Editor &editor, ResourcePack &resources, std::string_view path) -> bool
{
  (void)editor;
  this->file_path = std::string(path);
  this->fit_mode = true;
  this->pan_x = 0;
  this->pan_y = 0;
  this->zoom = 1.0f;

  std::error_code ec;
  if (!std::filesystem::exists(this->file_path, ec) || ec) {
    this->loaded = false;
    this->error_msg = "File does not exist: " + this->file_path;
    return false;
  }

  this->file_size = std::filesystem::file_size(this->file_path, ec);
  if (ec) this->file_size = 0;

  this->image_res_id = TempStringBuf::Fmt("img.view.%016llx", (unsigned long long)this).data;

  SDL_Texture *texture = resources.LoadTexture(this->file_path);
  if (texture) {
    SDL_GetTextureSize(texture, &this->image_w, &this->image_h);
    resources.AddTexture(this->image_res_id, texture);
    this->loaded = true;
    return true;
  } else {
    this->loaded = false;
    this->error_msg = "Could not decode image file";
    return false;
  }
}

auto ImageView::Close(ResourcePack &resources) -> void
{
  if (this->loaded && !this->image_res_id.empty()) {
    resources.RemoveTexture(this->image_res_id);
    this->loaded = false;
  }
}

auto ImageView::Draw(Editor &editor, Rect view, GfxBuilder &gfx, ResourcePack &res) -> void
{
  (void)editor;
  (void)res;

  // Background
  gfx.AddRect(0x181818FF, view);

  if (!this->loaded) {
    std::string msg = this->error_msg.empty() ? "Failed to load image" : this->error_msg;
    gfx.AddText("font.ui", msg, 0xF7768EFF, {view.x + 20, view.y + 40, 0, 0});
    return;
  }

  if (this->image_w <= 0 || this->image_h <= 0) return;

  if (this->fit_mode) {
    F32 avail_w = Math::Max(32.0f, view.w - 32.0f);
    F32 avail_h = Math::Max(32.0f, view.h - 56.0f);
    F32 scale_x = avail_w / this->image_w;
    F32 scale_y = avail_h / this->image_h;
    this->zoom = Math::Min(scale_x, scale_y);
    if (this->zoom > 1.0f) this->zoom = 1.0f;
    this->pan_x = 0;
    this->pan_y = -10.0f; // slight offset above bottom HUD bar
  }

  F32 drawn_w = this->image_w * this->zoom;
  F32 drawn_h = this->image_h * this->zoom;
  F32 dest_x = view.x + (view.w - drawn_w) * 0.5f + this->pan_x;
  F32 dest_y = view.y + (view.h - drawn_h) * 0.5f + this->pan_y;
  Rect dest_rect = {dest_x, dest_y, drawn_w, drawn_h};

  gfx.BeginClip(view);

  // Card background
  gfx.AddRect(0x202020FF, dest_rect);

  // Checkerboard pattern behind dest_rect for transparent images (PNG / WebP)
  static constexpr F32 CHECK_SIZE = 16.0f;
  F32 start_x = Math::Max(view.x, dest_rect.x);
  F32 end_x = Math::Min(view.x + view.w, dest_rect.x + dest_rect.w);
  F32 start_y = Math::Max(view.y, dest_rect.y);
  F32 end_y = Math::Min(view.y + view.h, dest_rect.y + dest_rect.h);

  int x0 = (int)std::floor((start_x - dest_rect.x) / CHECK_SIZE);
  int x1 = (int)std::ceil((end_x - dest_rect.x) / CHECK_SIZE);
  int y0 = (int)std::floor((start_y - dest_rect.y) / CHECK_SIZE);
  int y1 = (int)std::ceil((end_y - dest_rect.y) / CHECK_SIZE);

  for (int y = y0; y < y1; y++) {
    for (int x = x0; x < x1; x++) {
      if ((x + y) % 2 == 1) {
        F32 tile_x = dest_rect.x + x * CHECK_SIZE;
        F32 tile_y = dest_rect.y + y * CHECK_SIZE;
        F32 tile_w = Math::Min(CHECK_SIZE, dest_rect.x + dest_rect.w - tile_x);
        F32 tile_h = Math::Min(CHECK_SIZE, dest_rect.y + dest_rect.h - tile_y);
        gfx.AddRect(0x282828FF, {tile_x, tile_y, tile_w, tile_h});
      }
    }
  }

  // Draw image
  gfx.AddImage(this->image_res_id, dest_rect, 0xFFFFFFFF);

  // Border around image
  gfx.AddRectLine(0x444444FF, dest_rect);

  gfx.EndClip();

  // Bottom HUD Bar
  if (view.w > 120 && view.h > 60) {
    Rect hud = {view.x + 12, view.y + view.h - 34, view.w - 24, 26};
    gfx.AddRect(0x1C1C1CEE, hud);
    gfx.AddRectLine(0x383838FF, hud);

    std::string filename = FS::GetFileName(this->file_path);
    std::string info = TempStringBuf::Fmt("%s   |   %dx%d px   |   %.0f%%%s   |   %s",
      filename.c_str(), (int)this->image_w, (int)this->image_h,
      this->zoom * 100.0f, this->fit_mode ? " (Fit)" : "",
      _FormatSize(this->file_size).c_str()).data;
    gfx.AddText("font.ui", info, 0xDDDDDDFF, {hud.x + 10, hud.y + 5, 0, 0});

    if (hud.w > 520) {
      gfx.AddText("font.ui", "Scroll: Zoom  |  Drag: Pan  |  0: Fit  |  1: 100%", 0x888888FF, {hud.x + hud.w - 330, hud.y + 5, 0, 0});
    }
  }
}

auto ImageView::Event(Editor &editor, SDL_Event &event, ResourcePack &res) -> bool
{
  (void)res;
  switch (event.type) {
  case SDL_EVENT_MOUSE_BUTTON_DOWN: {
    F32 mx = event.button.x;
    F32 my = event.button.y;
    if (mx < editor.rect.x || mx > editor.rect.x + editor.rect.w ||
        my < editor.rect.y || my > editor.rect.y + editor.rect.h) {
      return false;
    }
    if (event.button.clicks == 2 && event.button.button == SDL_BUTTON_LEFT) {
      if (this->fit_mode) {
        this->SetZoom100();
      } else {
        this->SetFitMode(true);
      }
      return true;
    }
    if (event.button.button == SDL_BUTTON_LEFT || event.button.button == SDL_BUTTON_MIDDLE) {
      this->is_panning = true;
      this->drag_start_x = mx;
      this->drag_start_y = my;
      this->pan_start_x = this->pan_x;
      this->pan_start_y = this->pan_y;
      this->fit_mode = false;
      return true;
    }
    break;
  }
  case SDL_EVENT_MOUSE_BUTTON_UP: {
    if (this->is_panning) {
      this->is_panning = false;
      return true;
    }
    break;
  }
  case SDL_EVENT_MOUSE_MOTION: {
    if (this->is_panning) {
      this->pan_x = this->pan_start_x + (event.motion.x - this->drag_start_x);
      this->pan_y = this->pan_start_y + (event.motion.y - this->drag_start_y);
      return true;
    }
    break;
  }
  case SDL_EVENT_MOUSE_WHEEL: {
    if (!editor.is_hovered) return false;
    F32 wy = event.wheel.y;
    if (wy != 0) {
      if (wy > 0) {
        this->ZoomIn();
      } else {
        this->ZoomOut();
      }
      return true;
    }
    break;
  }
  case SDL_EVENT_KEY_DOWN: {
    if (!editor.is_focused) return false;
    SDL_Keycode key = event.key.key;
    if (key == SDLK_EQUALS || key == SDLK_PLUS || key == SDLK_KP_PLUS) {
      this->ZoomIn();
      return true;
    } else if (key == SDLK_MINUS || key == SDLK_KP_MINUS) {
      this->ZoomOut();
      return true;
    } else if (key == SDLK_0 || key == SDLK_KP_0) {
      this->SetFitMode(true);
      return true;
    } else if (key == SDLK_1 || key == SDLK_KP_1) {
      this->SetZoom100();
      return true;
    } else if (key == SDLK_LEFT) {
      this->pan_x += 40.0f;
      this->fit_mode = false;
      return true;
    } else if (key == SDLK_RIGHT) {
      this->pan_x -= 40.0f;
      this->fit_mode = false;
      return true;
    } else if (key == SDLK_UP) {
      this->pan_y += 40.0f;
      this->fit_mode = false;
      return true;
    } else if (key == SDLK_DOWN) {
      this->pan_y -= 40.0f;
      this->fit_mode = false;
      return true;
    }
    return true; // swallow other keys
  }
  case SDL_EVENT_KEY_UP:
  case SDL_EVENT_TEXT_INPUT:
    return true;
  default:
    break;
  }
  return false;
}

auto ImageView::ZoomIn(Vector2f) -> void
{
  this->fit_mode = false;
  this->zoom = Math::Clamp(this->zoom * 1.25f, 0.05f, 50.0f);
}

auto ImageView::ZoomOut(Vector2f) -> void
{
  this->fit_mode = false;
  this->zoom = Math::Clamp(this->zoom / 1.25f, 0.05f, 50.0f);
}

auto ImageView::SetFitMode(bool fit) -> void
{
  this->fit_mode = fit;
  this->pan_x = 0;
  this->pan_y = 0;
}

auto ImageView::SetZoom100() -> void
{
  this->fit_mode = false;
  this->zoom = 1.0f;
  this->pan_x = 0;
  this->pan_y = 0;
}

auto ImageView::ResetView() -> void
{
  this->SetFitMode(true);
}
