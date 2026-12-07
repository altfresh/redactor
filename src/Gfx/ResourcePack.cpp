#include "ResourcePack.hpp"
#include "Doctor/Doctor.hpp"
#include "Basics/Fnv64.hpp"
#include "Basics/Paths.hpp"
#include "Basics/Defer.hpp"
#include "Basics/Owned.hpp"
#ifdef REDACTOR_WEB
#include <emscripten.h>
#else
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

Vector2f GetTextSize(ResourcePack &res, std::string_view font_id, std::string_view text)
{
  TTF_Font *font = res.GetFont(font_id);
  if (!font) {
    return {(float)(text.size() * 8), 16.0f};
  }

  if (text.size() == 0) {
    return {0, TTF_GetFontSize(font)};
  }

  return {(float)res.MeasureWidth(font, text), TTF_GetFontSize(font)};
}

static void InitResourcePack(ResourcePack *pack)
{
  pack->str_buf = StrBuf::Create(1<<16);
}

static void AddFileToPack(ResourcePack *pack, ResPackFile& file)
{
  file.hash = Fnv64::HashStr(Fnv64::HashInit(), file.id);
  pack->files.push_back(std::move(file));
}

static void DisplayLoadErrorAndExit(const char* filepath)
{
  SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "Failed to load resource '%s': %s", filepath, SDL_GetError());
#ifndef __EMSCRIPTEN__
  exit(1);
#endif
}

static ResPackFile *GetFileFromPack(ResourcePack *pack, std::string_view id, ResPackFile::Type type)
{
  U64 hash = Fnv64::HashStr(Fnv64::HashInit(), id);
  for (UZ i = 0; i < pack->files.size(); i++) {
    ResPackFile *file = &pack->files[i];
    if (file->hash == hash && file->type == type) {
      return file;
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
  file.path = pack.str_buf.AddStr(Paths::Resource(path));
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

void ResLoader::AddFont(std::string_view id, std::string_view path, F32 size, U32 style,
                        const std::vector<std::string> &fallbacks)
{
  ResPackFile file = {};
  std::string resolved = Paths::Resource(path);
  Doctor::LogInfo("loading: %.*s from %s\n", (int)id.size(), id.data(), resolved.c_str());
  file.type = ResPackFile::Type::FONT;
  file.id = pack.str_buf.AddStr(id);
  file.path = pack.str_buf.AddStr(resolved);
  file.size = size;
  file.style = style;
  for (const std::string &fallback : fallbacks) {
    file.fallback_paths.push_back(pack.str_buf.AddStr(Paths::Resource(fallback)));
  }
  AddFileToPack(&pack, file);
}

// Light hinting (vertical only) keeps each glyph's advance unrounded, so text
// measures in proportion to its size: layout (at a fixed size) and drawing (at
// the display scale) agree on how wide it is. Full hinting rounds every
// advance to whole pixels, and a line of code drew up to 4% wider than laid out.
static void _SetUpFont(TTF_Font *font, U32 style)
{
  TTF_SetFontStyle(font, style);
  TTF_SetFontHinting(font, TTF_HINTING_LIGHT);
  TTF_SetFontDirection(font, TTF_DIRECTION_LTR);
  TTF_SetFontScript(font, TTF_StringToTag("Latn"));
}

static void _AddFallbacks(ResPackFile *file)
{
  for (std::string_view fallback_path : file->fallback_paths) {
    std::string path{fallback_path};
    TtfFont fallback(TTF_OpenFont(path.c_str(), file->size));
    if (!fallback) {
      Doctor::LogWarning("Couldn't open fallback font %s: %s", path.c_str(), SDL_GetError());
      continue;
    }
    // A bitmap-only font (color emoji) comes at its own fixed size.
    if (!TTF_FontIsScalable(fallback)) continue;
    _SetUpFont(fallback, file->style);
    TTF_AddFallbackFont(file->font, fallback);
    if (file->layout_font) {
      TtfFont layout(TTF_CopyFont(fallback));
      if (layout) {
        _SetUpFont(layout, file->style);
        TTF_AddFallbackFont(file->layout_font, layout);
        file->layout_fallbacks.push_back(std::move(layout));
      }
    }
    file->fallbacks.push_back(std::move(fallback));
  }
}

// Opens the font's handles (see ResPackFile); `font` stays null when its file
// can't be opened.
static void _OpenFont(ResPackFile *file)
{
  std::string path{file->path};
  file->font.Reset(TTF_OpenFont(path.c_str(), (int)file->size));
  if (file->font) {
    _SetUpFont(file->font, file->style);

    // The layout handle shares the font file and starts at the same size,
    // but has its own glyph cache and is never resized (see ResPackFile).
    file->layout_font.Reset(TTF_CopyFont(file->font));
    if (file->layout_font) {
      _SetUpFont(file->layout_font, file->style);
    } else {
      Doctor::LogWarning("Couldn't create a layout handle for a font (%s); layout will use the render handle", SDL_GetError());
    }
    _AddFallbacks(file);
  }
}

// The handles close in this order: the fonts, then the fallbacks they use.
static void _CloseFont(ResPackFile *file)
{
  file->layout_font.Reset();
  file->font.Reset();
  file->fallbacks.clear();
  file->layout_fallbacks.clear();
}

void ResLoader::Load(SDL_Renderer *renderer)
{
  pack.renderer = renderer;
  for (UZ i = 0; i < pack.files.size(); i++) {
    ResPackFile *file = &pack.files[i];
    switch (file->type) {
    case ResPackFile::Type::NONE:
      break;
    case ResPackFile::Type::IMAGE:
      {
        Box<ResourceImage> image = Box<ResourceImage>::Make();
        if (file->is_sub_image) {
          image->texture = pack.GetImage(file->ref_id)->texture;
          image->trim = true;
          image->clip_rect = file->clip_rect;
          file->image = std::move(image);
        } else {
          std::string path{file->path};
#ifdef REDACTOR_WEB
          // The web build has no SDL_image and SDL3 itself only decodes BMP,
          // so PNGs are decoded by the browser at preload time
          // (--use-preload-plugins) and fetched here as raw RGBA.
          int width = 0, height = 0;
          Owned<char *, [](char *p) { free(p); }> pixels(emscripten_get_preloaded_image_data(path.c_str(), &width, &height));
          if (pixels) {
            SDL_Surface *surface = SDL_CreateSurfaceFrom(width, height, SDL_PIXELFORMAT_RGBA32, pixels.get(), width * 4);
            if (surface) {
              Defer free_surface([&] { SDL_DestroySurface(surface); });
              image->texture = SDL_CreateTextureFromSurface(renderer, surface);
            }
          }
          if (!image->texture) {
            SDL_Surface *surface = SDL_LoadBMP(path.c_str());
            if (surface) {
              Defer free_surface([&] { SDL_DestroySurface(surface); });
              image->texture = SDL_CreateTextureFromSurface(renderer, surface);
            }
          }
#else
          image->texture = IMG_LoadTexture(renderer, path.c_str());
#endif
          if (image->texture)
          {
            file->image = std::move(image);
          }
        }
      }
      break;
    case ResPackFile::Type::FONT:
      _OpenFont(file);
      break;
    }

    if ((file->type == ResPackFile::Type::IMAGE && !file->image) ||
        (file->type == ResPackFile::Type::FONT && !file->font)) {
      std::string path{file->path};
      DisplayLoadErrorAndExit(path.c_str());
    }
  }
}

ResourcePack::ResourcePack(ResourcePack &&other) noexcept
  : renderer(other.renderer), str_buf(std::move(other.str_buf)), files(std::move(other.files)), font_phase(other.font_phase), ligatures(other.ligatures), tab_width(other.tab_width),
    text_widths(std::move(other.text_widths)), file_images(std::move(other.file_images))
{
  other.renderer = nullptr;
  other.str_buf.data = nullptr;
  other.str_buf.size = 0;
  other.str_buf.capacity = 0;
}

// Destroys the textures and closes the fonts the pack's files hold.
static void _CloseFiles(std::vector<ResPackFile> &files)
{
  for (UZ i = 0; i < files.size(); i++) {
    ResPackFile *file = &files[i];
    switch (file->type) {
    case ResPackFile::Type::NONE:
      break;
    case ResPackFile::Type::IMAGE:
      {
        if (file->image) {
          if (!file->image->trim) {
            SDL_DestroyTexture(file->image->texture);
          }
        }
      }
      break;
    case ResPackFile::Type::FONT:
      _CloseFont(file);
      break;
    }
  }
  files.clear();
}

ResourcePack &ResourcePack::operator=(ResourcePack &&other) noexcept
{
  if (this != &other) {
    _CloseFiles(files);
    if (str_buf.data) {
      str_buf.Destroy();
    }
    renderer = other.renderer;
    str_buf = std::move(other.str_buf);
    files = std::move(other.files);
    font_phase = other.font_phase;
    ligatures = other.ligatures;
    tab_width = other.tab_width;
    text_widths = std::move(other.text_widths);
    file_images = std::move(other.file_images);
    other.renderer = nullptr;
    other.str_buf.data = nullptr;
    other.str_buf.size = 0;
    other.str_buf.capacity = 0;
  }
  return *this;
}

ResourcePack::~ResourcePack()
{
  _CloseFiles(files);
  // str_buf is cleaned up by ~StrBuf() (implicit member destructor)
}

void ResourcePack::AddTexture(std::string_view id, SDL_Texture *texture)
{
  this->RemoveTexture(id);
  ResPackFile file = {};
  file.type = ResPackFile::Type::IMAGE;
  file.id = this->str_buf.AddStr(id);
  file.image = Box<ResourceImage>::Make();
  file.image->texture = texture;
  file.image->trim = false;
  AddFileToPack(this, file);
}

void ResourcePack::RemoveTexture(std::string_view id)
{
  ResPackFile *file = GetFileFromPack(this, id, ResPackFile::Type::IMAGE);
  if (!file) return;
  if (file->image && !file->image->trim) SDL_DestroyTexture(file->image->texture);
  file->image = Box<ResourceImage>();
  file->type = ResPackFile::Type::NONE; // its slot (and name) stay; lookups skip it
}

SDL_Texture *LoadTextureFromMemory(SDL_Renderer *renderer, const void *data, size_t size)
{
#ifdef REDACTOR_WEB
  (void)renderer; (void)data; (void)size;
  return nullptr;
#else
  if (!renderer || !data || size == 0) return nullptr;
  SDL_IOStream *io = SDL_IOFromConstMem(data, size);
  return io ? IMG_LoadTexture_IO(renderer, io, true) : nullptr;
#endif
}

SDL_Texture *ResourcePack::LoadTexture(std::string_view path)
{
  if (!this->renderer) return nullptr;
#ifdef REDACTOR_WEB
  (void)path;
  return nullptr;
#else
  std::string p(path);
  return IMG_LoadTexture(this->renderer, p.c_str());
#endif
}

ResourceImage *ResourcePack::GetImage(std::string_view id)
{
  auto* file = GetFileFromPack(this, id, ResPackFile::Type::IMAGE);
  return file ? file->image.get() : nullptr;
}

TTF_Font *ResourcePack::GetFont(std::string_view id)
{
  auto* file = GetFileFromPack(this, id, ResPackFile::Type::FONT);
  if (!file) return nullptr;
  if (font_phase == FontPhase::LAYOUT && file->layout_font) return file->layout_font.get();
  return file->font.get();
}

int ResourcePack::MeasureWidth(TTF_Font *font, std::string_view text)
{
  if (!font || text.empty()) return 0;
  return text_widths.Get(font, text, [&] {
    int w = 0;
    TTF_MeasureString(font, text.data(), text.size(), 0, &w, nullptr);
    return w;
  });
}

void ResourcePack::SetFontPhase(FontPhase phase)
{
  font_phase = phase;
}

void ResourcePack::SetRenderFontSize(std::string_view id, F32 size)
{
  auto* file = GetFileFromPack(this, id, ResPackFile::Type::FONT);
  if (!file || !file->font) return;
  if (TTF_GetFontSize(file->font) == size) return;
  // Fallbacks first: each resize of the font re-lays out its texts.
  for (TTF_Font *fallback : file->fallbacks) TTF_SetFontSize(fallback, size);
  TTF_SetFontSize(file->font, size);
}

void ResourcePack::SetLayoutFontSize(std::string_view id, F32 size)
{
  auto* file = GetFileFromPack(this, id, ResPackFile::Type::FONT);
  if (!file || !file->layout_font) return;
  if (TTF_GetFontSize(file->layout_font) == size) return;
  for (TTF_Font *fallback : file->layout_fallbacks) TTF_SetFontSize(fallback, size);
  TTF_SetFontSize(file->layout_font, size);
}

auto ResourcePack::ReplaceFont(std::string_view id, std::string_view path, U32 style,
                               const std::vector<std::string> &fallbacks) -> bool
{
  ResPackFile *file = GetFileFromPack(this, id, ResPackFile::Type::FONT);
  if (!file) return false;

  ResPackFile replacement = {};
  replacement.type = ResPackFile::Type::FONT;
  replacement.id = file->id;
  replacement.path = str_buf.AddStr(Paths::Resource(path));
  replacement.size = file->size;
  replacement.style = style;
  for (const std::string &fallback : fallbacks) {
    replacement.fallback_paths.push_back(str_buf.AddStr(Paths::Resource(fallback)));
  }
  _OpenFont(&replacement);
  if (!replacement.font) {
    Doctor::LogError("Couldn't open font %.*s: %s", (int)replacement.path.size(), replacement.path.data(), SDL_GetError());
    return false;
  }

  // Drawn at the size the old one was (the UI scale, the editor's zoom).
  F32 render_size = file->font ? TTF_GetFontSize(file->font) : file->size;
  _CloseFont(file);
  file->path = replacement.path;
  file->style = replacement.style;
  file->fallback_paths = std::move(replacement.fallback_paths);
  file->font = std::move(replacement.font);
  file->layout_font = std::move(replacement.layout_font);
  file->fallbacks = std::move(replacement.fallbacks);
  file->layout_fallbacks = std::move(replacement.layout_fallbacks);
  text_widths.Clear();
  SetRenderFontSize(id, render_size);
  if (!ligatures) SetLigatures(false);
  return true;
}

void ResourcePack::SetLigatures(bool enable)
{
  ligatures = enable;
  // Direction and script don't change a font's generation.
  text_widths.Clear();
  for (UZ i = 0; i < files.size(); i++) {
    if (files[i].type != ResPackFile::Type::FONT) continue;
    std::vector<TTF_Font *> fonts = {files[i].font.get(), files[i].layout_font.get()};
    for (const TtfFont &fallback : files[i].fallbacks) fonts.push_back(fallback.get());
    for (const TtfFont &fallback : files[i].layout_fallbacks) fonts.push_back(fallback.get());
    for (TTF_Font *font : fonts) {
      if (!font) continue;
      if (enable) {
        TTF_SetFontDirection(font, TTF_DIRECTION_LTR);
        TTF_SetFontScript(font, TTF_StringToTag("Latn"));
      } else {
        TTF_SetFontDirection(font, TTF_DIRECTION_INVALID);
      }
    }
  }
}

