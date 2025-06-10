#ifndef REDACTOR_RESOURCE_PACK_HPP
#define REDACTOR_RESOURCE_PACK_HPP

#include <SDL3/SDL.h>
#include <SDL3_ttf/SDL_ttf.h>

#include "Basics/Defines.hpp"
#include "Basics/StrBuf.hpp"
#include "Basics/Fnv64.hpp"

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
  Str id;
  Str ref_id;
  Str path;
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
  ResPackFile *files;
  UZ file_count;

  TTF_Font *GetFont(Str id);
  ResourceImage *GetImage(Str id);
};

struct ResLoader
{
  ResourcePack pack;

  static ResLoader Create();
  void Destroy();

  void AddImage(ConstCStr id, ConstCStr path);
  void AddSubImage(ConstCStr id, ConstCStr ref_id, Rect clip_rect);
  void AddFont(ConstCStr id, ConstCStr path, F32 size);

  void Load(SDL_Renderer *renderer);
};

#endif
