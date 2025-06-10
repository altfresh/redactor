#ifndef REDACTOR_GRAPHICS_HPP
#define REDACTOR_GRAPHICS_HPP

#include "ResourcePack.hpp"
#include "Basics/Defines.hpp"
#include "Basics/StrBuf.hpp"
#include "ScreenCache.hpp"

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
  Str text;
  Str resource_path;
  I32 font_size;
};

struct GfxBuffer
{
  StrBuf text_buffer;
  GfxCmd *commands;
  UZ size;
  UZ capacity;
};

struct GfxBuilder
{
  GfxBuffer buffer;

  static GfxBuilder Begin();
  GfxBuffer *End();
  void Free();

  void AddText(Str font, Str text, Rgba color, Rect rect);
  void AddRect(Rgba color, Rect rect);
  void AddRectLine(Rgba color, Rect rect);
  void AddImage(Str resource_path, Rect dest_rect, Rgba color = 0xFFFFFFFF);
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

  static GfxRenderer Create(SDL_Renderer *renderer, SDL_Window *window, TTF_TextEngine *text_engine);
  void Resize();
  void Render(GfxBuffer *buffer, ResourcePack *res);
};

#endif