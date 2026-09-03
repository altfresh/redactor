#include "ResourcePack.hpp"
#include "Doctor/Doctor.hpp"
#include "Basics/Fnv64.hpp"
#ifndef REDACTOR_WEB
#if __has_include(<SDL3_image/SDL_image.h>)
#include <SDL3_image/SDL_image.h>
#elif __has_include(<SDL3/SDL_image.h>)
#include <SDL3/SDL_image.h>
#else
#include <SDL_image.h>
#endif
#endif
#include <string>

#define MAX_FILES 1024

static void InitResourcePack(ResourcePack *pack)
{
  pack->str_buf = StrBuf::Create(1<<16);
  pack->files = (ResPackFile *)malloc(MAX_FILES * sizeof(ResPackFile));
  pack->file_count = 0;
}

static void AddFileToPack(ResourcePack *pack, ResPackFile file)
{
  if (pack->file_count >= MAX_FILES) {
    return;
  }

  file.hash = Fnv64::HashStr(Fnv64::HashInit(), file.id);
  pack->files[pack->file_count++] = file;
}

static void DisplayLoadErrorAndExit()
{
  SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "Failed to load resource: %s", SDL_GetError());
#ifndef __EMSCRIPTEN__
  exit(1);
#endif
}

static void *GetFileFromPack(ResourcePack *pack, std::string_view id, ResPackFile::Type type)
{
  U64 hash = Fnv64::HashStr(Fnv64::HashInit(), id);
  for (UZ i = 0; i < pack->file_count; i++) {
    ResPackFile *file = &pack->files[i];
    if (file->hash == hash && file->type == type) {
      return file->data;
    }
  }
  return nullptr;
}

ResLoader ResLoader::Create()
{
  ResLoader loader = {};
  InitResourcePack(&loader.pack);
  return loader;
}

void ResLoader::Destroy()
{
  // Move pack into a temporary — its destructor handles all cleanup
  ResourcePack tmp = std::move(pack);
}

void ResLoader::AddImage(std::string_view id, std::string_view path)
{
  ResPackFile file = {};
  file.type = ResPackFile::Type::IMAGE;
  file.id = pack.str_buf.AddStr(id);
  file.path = pack.str_buf.AddStr(path);
  AddFileToPack(&pack, file);
}

void ResLoader::AddSubImage(std::string_view id, std::string_view ref_id, Rect clip_rect)
{
  ResPackFile file = {};
  file.type = ResPackFile::Type::IMAGE;
  file.id = pack.str_buf.AddStr(id);
  file.is_sub_image = true;
  file.ref_id = pack.str_buf.AddStr(ref_id);
  file.clip_rect = clip_rect;
  AddFileToPack(&pack, file);
}

void ResLoader::AddFont(std::string_view id, std::string_view path, F32 size)
{
  ResPackFile file = {};
  Doctor::LogInfo("loading: %.*s from %.*s\n", (int)id.size(), id.data(), (int)path.size(), path.data());
  file.type = ResPackFile::Type::FONT;
  file.id = pack.str_buf.AddStr(id);
  file.path = pack.str_buf.AddStr(path);
  file.size = size;
  AddFileToPack(&pack, file);
}

void ResLoader::Load(SDL_Renderer *renderer)
{
  for (UZ i = 0; i < pack.file_count; i++) {
    ResPackFile *file = &pack.files[i];
    switch (file->type) {
    case ResPackFile::Type::NONE:
      break;
    case ResPackFile::Type::IMAGE:
      {
        ResourceImage *image = (ResourceImage*)malloc(sizeof(ResourceImage));
        *image = {};
        if (file->is_sub_image) {
          image->texture = pack.GetImage(file->ref_id)->texture;
          image->trim = true;
          image->clip_rect = file->clip_rect;
          file->data = image;
        } else {
          std::string path{file->path};
#ifdef REDACTOR_WEB
          SDL_Surface *surface = SDL_LoadBMP(path.c_str());
          if (surface) {
            image->texture = SDL_CreateTextureFromSurface(renderer, surface);
            SDL_DestroySurface(surface);
          }
#else
          image->texture = IMG_LoadTexture(renderer, path.c_str());
#endif
          if (image->texture)
          {
            file->data = image;
          } else {
            free(image);
          }
        }
      }
      break;
    case ResPackFile::Type::FONT:
      {
        std::string path{file->path};
        TTF_Font *font = TTF_OpenFont(path.c_str(), (int)file->size);
        if (font) {
          TTF_SetFontDirection(font, TTF_DIRECTION_LTR);
          TTF_SetFontScript(font, TTF_StringToTag("Latn"));
        }
        file->data = font;
      }
      break;
    }

    if (!file->data) {
      DisplayLoadErrorAndExit();
    }
  }
}

ResourcePack::~ResourcePack()
{
  if (files) {
    for (UZ i = 0; i < file_count; i++) {
      ResPackFile *file = &files[i];
      switch (file->type) {
      case ResPackFile::Type::NONE:
        break;
      case ResPackFile::Type::IMAGE:
        {
          ResourceImage *image = (ResourceImage*)file->data;
          if (image) {
            if (!image->trim) {
              SDL_DestroyTexture(image->texture);
            }
            free(image);
          }
        }
        break;
      case ResPackFile::Type::FONT:
        if (file->data) TTF_CloseFont((TTF_Font *)file->data);
        break;
      }
    }
    free(files);
  }
  if (str_buf.data) {
    str_buf.Destroy();
  }
}

ResourcePack::ResourcePack(ResourcePack &&other)
  : str_buf(other.str_buf), files(other.files), file_count(other.file_count)
{
  other.files = nullptr;
  other.file_count = 0;
  other.str_buf = {};
}

ResourcePack &ResourcePack::operator=(ResourcePack &&other)
{
  if (this != &other) {
    free(files);
    str_buf.Destroy();
    str_buf = other.str_buf;
    files = other.files;
    file_count = other.file_count;
    other.files = nullptr;
    other.file_count = 0;
    other.str_buf = {};
  }
  return *this;
}

ResourceImage *ResourcePack::GetImage(std::string_view id)
{
  return (ResourceImage *)GetFileFromPack(this, id, ResPackFile::Type::IMAGE);
}

TTF_Font *ResourcePack::GetFont(std::string_view id)
{
  return (TTF_Font *)GetFileFromPack(this, id, ResPackFile::Type::FONT);
}

void ResourcePack::SetLigatures(bool enable)
{
  for (UZ i = 0; i < file_count; i++) {
    if (files[i].type == ResPackFile::Type::FONT && files[i].data) {
      TTF_Font *font = (TTF_Font *)files[i].data;
      if (enable) {
        TTF_SetFontDirection(font, TTF_DIRECTION_LTR);
        TTF_SetFontScript(font, TTF_StringToTag("Latn"));
      } else {
        TTF_SetFontDirection(font, TTF_DIRECTION_INVALID);
      }
    }
  }
}

