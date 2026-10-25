#pragma once

#include "ResourcePack.hpp"
#include "Basics/StrBuf.hpp"
#include "ScreenCache.hpp"
#include <string_view>
#include <vector>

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

// One frame's draw commands; their strings live in text_buffer.
struct GfxBuffer
{
  StrBuf text_buffer;
  std::vector<GfxCmd> commands;

  void Reset();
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
  // The texts drawn lately, laid out once. They belong to text_engine: clear
  // them before destroying it.
  TextCache<Owned<TTF_Text *, TTF_DestroyText>> texts;
  // What the frame is drawn into. It belongs to renderer, which frees it
  // along with itself: Release() it first.
  Owned<SDL_Texture *, SDL_DestroyTexture> target;
  int target_w = 0, target_h = 0;

  static GfxRenderer Create(SDL_Renderer *renderer, SDL_Window *window, TTF_TextEngine *text_engine);
  void Resize();
  // Frees what belongs to the SDL renderer and the text engine (the target,
  // the cached texts). Call it before destroying them.
  void Release();
  void Render(GfxBuffer *buffer, ResourcePack *res);
};
