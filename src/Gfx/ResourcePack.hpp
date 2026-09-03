#pragma once

#include <SDL3/SDL.h>
#include <SDL3_ttf/SDL_ttf.h>
#include <string_view>

#include "Basics/Types.hpp"
#include "Basics/Math.hpp"
#include "Basics/StrBuf.hpp"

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
  void *data;
};

struct ResourceImage
{
  SDL_Texture *texture;
  bool trim;
  Rect clip_rect;
};

struct ResourcePack
{
  StrBuf str_buf;
  ResPackFile *files = nullptr;
  UZ file_count = 0;

  ~ResourcePack();
  ResourcePack() = default;
  ResourcePack(ResourcePack &&other);
  ResourcePack &operator=(ResourcePack &&other);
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

  void Load(SDL_Renderer *renderer);
};
