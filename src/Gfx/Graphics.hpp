#pragma once

#include "ResourcePack.hpp"
#include "Basics/StrBuf.hpp"
#include "ScreenCache.hpp"
#include <string_view>

struct GfxCmd
{
  enum class Type
  {
    NONE,
    TEXT,
    RECT,
    RECT_LINE,
    IMAGE,
    CLIP,
    UNCLIP
  };
  Type type;
  Rgba color;
  Rect rect;
  std::string_view text;
  std::string_view resource_path;
  I32 font_size;
};

struct GfxBuffer
{
  StrBuf text_buffer;
  GfxCmd *commands;
  UZ size;
  UZ capacity;

  void Reset();
  void Destroy();
};

struct GfxBuilder
{
  GfxBuffer *buffer;

  static GfxBuilder Begin(GfxBuffer *buffer);
  void End();

  void AddText(std::string_view font, std::string_view text, Rgba color, Rect rect);
  void AddRect(Rgba color, Rect rect);
  void AddRectLine(Rgba color, Rect rect);
  void AddImage(std::string_view res, Rect dest_rect, Rgba color = 0xFFFFFFFF);
  void BeginClip(Rect rect);
  void EndClip();
};

struct GfxRenderer
{
  SDL_Renderer *renderer;
  SDL_Window *window;
  TTF_TextEngine *text_engine;
  ScreenCache cache;
  SDL_Texture *target;
  int target_w = 0, target_h = 0;

  static GfxRenderer Create(SDL_Renderer *renderer, SDL_Window *window, TTF_TextEngine *text_engine);
  void Resize();
  void Render(GfxBuffer *buffer, ResourcePack *res);
};
