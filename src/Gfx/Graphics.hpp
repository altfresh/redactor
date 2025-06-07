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
  rgba color;
  rect rect;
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

  void AddText(Str font, Str text, rgba color, rect rect);
  void AddRect(rgba color, rect rect);
  void AddRectLine(rgba color, rect Rect);
  void AddImage(Str resource_path, rect dest_rect, rgba color = 0xFFFFFFFF);
  void BeginClip(rect rect);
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