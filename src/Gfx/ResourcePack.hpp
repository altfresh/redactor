#pragma once

#include <SDL3/SDL.h>
#include <SDL3_ttf/SDL_ttf.h>
#include <string_view>
#include <vector>

#include "Basics/Types.hpp"
#include "Basics/Math.hpp"
#include "Basics/StrBuf.hpp"
#include "Basics/Box.hpp"

struct ResourceImage
{
  SDL_Texture *texture;
  bool trim;
  Rect clip_rect;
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
  U64 hash;
  
  // Use Box for images, bare pointer for fonts
  Box<ResourceImage> image;
  TTF_Font *font;
};

struct ResourcePack
{
  StrBuf str_buf;
  std::vector<ResPackFile> files;

  ~ResourcePack();
  ResourcePack() = default;
  ResourcePack(ResourcePack &&other) noexcept;
  ResourcePack &operator=(ResourcePack &&other) noexcept;
  ResourcePack(const ResourcePack &) = delete;
  ResourcePack &operator=(const ResourcePack &) = delete;

  TTF_Font *GetFont(std::string_view id);
  ResourceImage *GetImage(std::string_view id);
  void SetLigatures(bool enable);
};

struct ResLoader
{
  ResourcePack pack;

  static ResLoader Create();
  void Destroy();

  void AddImage(std::string_view id, std::string_view path);
  void AddSubImage(std::string_view id, std::string_view ref_id, Rect clip_rect);
  void AddFont(std::string_view id, std::string_view path, F32 size);

  // Register an externally-managed SDL_Texture. The caller retains ownership
  // and must keep the texture alive while the pack references it.
  // w,h specify the texture dimensions (used as the source clip rect).
  void AddRawTexture(std::string_view id, SDL_Texture *texture, int w, int h);
  // Update the texture pointer for an existing raw texture entry.
  void UpdateRawTexture(std::string_view id, SDL_Texture *texture, int w, int h);

  void Load(SDL_Renderer *renderer);
};
