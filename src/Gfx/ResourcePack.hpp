#pragma once

#include <SDL3/SDL.h>
#include <SDL3_ttf/SDL_ttf.h>
#include <string>
#include <string_view>
#include <vector>

#include "Basics/Types.hpp"
#include "Basics/Math.hpp"
#include "Basics/StrBuf.hpp"
#include "Basics/Box.hpp"
#include "Basics/Owned.hpp"
#include "Gfx/FileImages.hpp"
#include "Gfx/TextCache.hpp"

using TtfFont = Owned<TTF_Font *, TTF_CloseFont>;

struct ResourceImage
{
  SDL_Texture *texture;
  bool trim;
  Rect clip_rect;
};

// Which size fonts report: UI layout is built in fixed base units (size 20),
// drawing happens in display pixels (size scaled by the UI scale and DPI).
enum class FontPhase
{
  LAYOUT,
  RENDER,
};

struct ResPackFile 
{
  enum class Type
  {
    NONE,
    IMAGE,
    FONT,
  };

  bool is_sub_image;
  Rect clip_rect;
  Type type;
  std::string_view id;
  std::string_view ref_id;
  std::string_view path;
  F32 size;
  U32 style; // TTF_STYLE_* flags: bold and italic variants of a font share its file
  U64 hash;
  
  // Use Box for images, bare pointer for fonts
  Box<ResourceImage> image;

  // Fonts come in two handles onto the same file: `font` is the RENDER handle,
  // resized for the display scale, and `layout_font` is fixed at the size given
  // to AddFont. They are separate because resizing a TTF_Font flushes its glyph
  // cache, and a single handle flipped between the two sizes every frame made
  // SDL_ttf re-rasterize and re-upload every glyph on screen, twice per frame.
  TtfFont font;
  TtfFont layout_font;

  // For the glyphs the font doesn't have, tried in order (see FontFallback.hpp).
  // Each handle above has its own copies, at its size and style.
  std::vector<std::string_view> fallback_paths;
  std::vector<TtfFont> fallbacks;
  std::vector<TtfFont> layout_fallbacks;
};

struct ResourcePack
{
  SDL_Renderer *renderer = nullptr;
  StrBuf str_buf;
  std::vector<ResPackFile> files;
  FontPhase font_phase = FontPhase::RENDER;
  bool ligatures = true;
  // Visual columns a tab spans at most (editor.tab_size). Text views expand
  // tabs to this when they draw and measure buffer text.
  I32 tab_width = 4;
  // MeasureWidth's results.
  TextCache<int> text_widths;
  // Images from files that markdown shows; their textures are in `files`.
  FileImages file_images;

  ~ResourcePack();
  ResourcePack() = default;
  ResourcePack(ResourcePack &&other) noexcept;
  ResourcePack &operator=(ResourcePack &&other) noexcept;
  ResourcePack(const ResourcePack &) = delete;
  ResourcePack &operator=(const ResourcePack &) = delete;

  // The handle for the current phase; layout and render code both call this and
  // get the metrics they expect without any size ever changing.
  TTF_Font *GetFont(std::string_view id);
  void SetFontPhase(FontPhase phase);
  // Resizes the RENDER handle. A no-op when the size is unchanged.
  void SetRenderFontSize(std::string_view id, F32 size);
  // Resizes the LAYOUT handle. A no-op when the size is unchanged.
  void SetLayoutFontSize(std::string_view id, F32 size);
  // How wide `text` is in `font` (TTF_MeasureString with no limit), from
  // text_widths when it was measured lately.
  int MeasureWidth(TTF_Font *font, std::string_view text);
  ResourceImage *GetImage(std::string_view id);
  // An image made while running (a decoded thumbnail, say); the pack owns the
  // texture from now on. RemoveTexture frees it again.
  void AddTexture(std::string_view id, SDL_Texture *texture);
  void RemoveTexture(std::string_view id);
  SDL_Texture *LoadTexture(std::string_view path);
  void SetLigatures(bool enable);
  // Opens font `id` from another file in place, at its size: what draws with
  // it changes at once. False, and the font as it was, if the file won't open.
  auto ReplaceFont(std::string_view id, std::string_view path, U32 style = TTF_STYLE_NORMAL,
                   const std::vector<std::string> &fallbacks = {}) -> bool;
};

// Switches the pack to a font phase for a scope and puts the previous one back.
struct ScopedFontPhase
{
  ResourcePack &pack;
  FontPhase saved;

  ScopedFontPhase(ResourcePack &p, FontPhase phase) : pack(p), saved(p.font_phase) { p.SetFontPhase(phase); }
  ~ScopedFontPhase() { pack.SetFontPhase(saved); }
  ScopedFontPhase(const ScopedFontPhase &) = delete;
  ScopedFontPhase &operator=(const ScopedFontPhase &) = delete;
};

// Decodes PNG/JPEG/GIF/WebP bytes into a texture; null if they can't be (or,
// in the web build, which has no SDL_image, always).
SDL_Texture *LoadTextureFromMemory(SDL_Renderer *renderer, const void *data, size_t size);

struct ResLoader
{
  ResourcePack pack;

  static ResLoader Create();
  void Destroy();

  void AddImage(std::string_view id, std::string_view path);
  void AddSubImage(std::string_view id, std::string_view ref_id, Rect clip_rect);
  // `fallbacks`: font files for the characters this one lacks, in order.
  void AddFont(std::string_view id, std::string_view path, F32 size, U32 style = TTF_STYLE_NORMAL,
               const std::vector<std::string> &fallbacks = {});

  void Load(SDL_Renderer *renderer);
};

// How big `text` is in the font `font_id`: its width, and the font's size.
Vector2f GetTextSize(ResourcePack &resources, std::string_view font_id, std::string_view text);
