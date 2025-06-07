#include "ResourcePack.hpp"
#include "Doctor/Doctor.hpp"
#include <SDL3_image/SDL_image.h>
#include <stdio.h>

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
  exit(1);
}

static void *GetFileFromPack(ResourcePack *pack, Str id, ResPackFile::Type type)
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
  for (UZ i = 0; i < pack.file_count; i++) {
    ResPackFile *file = &pack.files[i];
    switch (file->type) {
    case ResPackFile::Type::NONE:
      break;
    case ResPackFile::Type::IMAGE:
      {
        ResourceImage *image = (ResourceImage*)file->data;
        // Original image
        if (!image->trim) {
          SDL_DestroyTexture(image->texture);
        }

        free(image);
      }
      break;
    case ResPackFile::Type::FONT:
      TTF_CloseFont((TTF_Font *)file->data);
      break;
    }
  }
}

void ResLoader::AddImage(ConstCStr id, ConstCStr path)
{
  ResPackFile file = {};
  file.type = ResPackFile::Type::IMAGE;
  file.id = pack.str_buf.AddCstr(id);
  file.path = pack.str_buf.AddCstr(path);
  AddFileToPack(&pack, file);
}

void ResLoader::AddSubImage(ConstCStr id, ConstCStr ref_id, rect clip_rect)
{
  ResPackFile file = {};
  file.type = ResPackFile::Type::IMAGE;
  file.id = pack.str_buf.AddCstr(id);
  file.is_sub_image = true;
  file.ref_id = pack.str_buf.AddCstr(ref_id);
  file.clip_rect = clip_rect;
  AddFileToPack(&pack, file);
}

void ResLoader::AddFont(ConstCStr id, ConstCStr path, F32 size)
{
  ResPackFile file = {};
  Doctor::LogInfo("loading: %s from %s\n", id, path);
  file.type = ResPackFile::Type::FONT;
  file.id = pack.str_buf.AddCstr(id);
  file.path = pack.str_buf.AddCstr(path);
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
          image->texture = IMG_LoadTexture(renderer, (char*)file->path.data);
          if (image->texture)
          {
            file->data = image;
          }
        }
      }
      break;
    case ResPackFile::Type::FONT:
      file->data = TTF_OpenFont((char*)file->path.data, (int)file->size);
      break;
    }

    if (!file->data) {
      DisplayLoadErrorAndExit();
    }
  }
}

ResourceImage *ResourcePack::GetImage(Str id)
{
  return (ResourceImage *)GetFileFromPack(this, id, ResPackFile::Type::IMAGE);
}

TTF_Font *ResourcePack::GetFont(Str id)
{
  return (TTF_Font *)GetFileFromPack(this, id, ResPackFile::Type::IMAGE);
}
