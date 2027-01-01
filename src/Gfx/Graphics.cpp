#include "Graphics.hpp"
#include "Gfx/ResourcePack.hpp"
#include "SDL3_ttf/SDL_ttf.h"
#include <stdio.h>
#include <assert.h>
#include "Basics/Fnv64.hpp"

#define INITIAL_BUFFER_SIZE (1<<16)

void GfxBuffer::Reset()
{
  if (commands.capacity() == 0) {
    commands.reserve(INITIAL_BUFFER_SIZE);
    text_buffer = StrBuf::Create(INITIAL_BUFFER_SIZE);
  }
  commands.clear(); // keeps the capacity, so frames don't reallocate
  text_buffer.Reset();
}

static void AddGraphicsCommand(GfxBuffer *buffer, GfxCmd command)
{
  buffer->commands.push_back(command);
}

GfxBuilder GfxBuilder::Begin(GfxBuffer *buffer)
{
  GfxBuilder builder = {};
  builder.buffer = buffer;
  builder.buffer->Reset();
  return builder;
}

void GfxBuilder::End()
{
}

void GfxBuilder::AddText(std::string_view font, std::string_view text, Rgba color, Rect rect)
{
  GfxCmd cmd = {};
  cmd.type = GfxCmd::Type::TEXT;
  cmd.color = color;
  cmd.rect = rect;
  cmd.text = buffer->text_buffer.AddStr(text);
  cmd.resource_path = buffer->text_buffer.AddStr(font);
  AddGraphicsCommand(buffer, cmd);
}

void GfxBuilder::AddRect(Rgba color, Rect rect)
{
  GfxCmd command = {};
  command.type = GfxCmd::Type::RECT;
  command.color = color;
  command.rect = rect;
  AddGraphicsCommand(buffer, command);
}

void GfxBuilder::AddRectLine(Rgba color, Rect rect)
{
  GfxCmd command = {};
  command.type = GfxCmd::Type::RECT_LINE;
  command.color = color;
  command.rect = rect;
  AddGraphicsCommand(buffer, command);
}

void GfxBuilder::AddImage(std::string_view resource_path, Rect dest_rect, Rgba color)
{
  GfxCmd command = {};
  command.type = GfxCmd::Type::IMAGE;
  command.color = color;
  command.rect = dest_rect;
  command.resource_path = buffer->text_buffer.AddStr(resource_path);
  AddGraphicsCommand(buffer, command);
}

void GfxBuilder::BeginClip(Rect rect)
{
  GfxCmd command = {};
  command.type = GfxCmd::Type::CLIP;
  command.rect = rect;
  AddGraphicsCommand(buffer, command);
}

void GfxBuilder::EndClip()
{
  GfxCmd command = {};
  command.type = GfxCmd::Type::UNCLIP;
  AddGraphicsCommand(buffer, command);
}

GfxRenderer GfxRenderer::Create(SDL_Renderer *sdl_renderer, SDL_Window *window, TTF_TextEngine *text_engine)
{
  GfxRenderer renderer = {};
  renderer.renderer = sdl_renderer;
  renderer.window = window;
  renderer.text_engine = text_engine;
  int width, height;
  SDL_GetRenderOutputSize(sdl_renderer, &width, &height);
  renderer.target.Reset(SDL_CreateTexture(sdl_renderer, SDL_PIXELFORMAT_RGBA8888, SDL_TEXTUREACCESS_TARGET, width, height));
  renderer.target_w = width;
  renderer.target_h = height;
  renderer.cache = ScreenCache::Create((F32)width, (F32)height);
  return renderer;
}

void GfxRenderer::Resize()
{
  target.Reset();
  int width, height;
  SDL_GetRenderOutputSize(renderer, &width, &height);
  target.Reset(SDL_CreateTexture(renderer, SDL_PIXELFORMAT_RGBA8888, SDL_TEXTUREACCESS_TARGET, width, height));
  target_w = width;
  target_h = height;
  cache.Resize((F32)width, (F32)height);
}

void GfxRenderer::Release()
{
  texts.Clear();
  target.Reset();
}

static void _DrawRegion(GfxRenderer *gfx, GfxBuffer *buffer, ResourcePack *res, Rect region)
{
  SDL_Renderer *renderer = gfx->renderer;
  TTF_TextEngine *TextEngine = gfx->text_engine;

  SDL_Rect region_clip_rect = {(int)region.x, (int)region.y, (int)region.w, (int)region.h};
  SDL_SetRenderClipRect(renderer, &region_clip_rect);
  // Not every pixel is drawn over (the gaps between panes): what an earlier
  // frame left there must go.
  SDL_SetRenderDrawColor(renderer, 0, 0, 0, 255);
  SDL_RenderFillRect(renderer, &region);

  // True while inside a clip that doesn't overlap this region at all.
  bool clipped_out = false;

  for (UZ i = 0; i < buffer->commands.size(); i++) {
    GfxCmd *command = &buffer->commands[i];
    U8 r = command->color>>24;
    U8 g = command->color>>16;
    U8 b = command->color>>8;
    U8 a = command->color;

    bool is_intersect = !SDL_HasRectIntersectionFloat(&command->rect, &region);

    if (is_intersect && !(command->type == GfxCmd::Type::CLIP || command->type == GfxCmd::Type::UNCLIP)) {
      continue;
    }

    // An empty SDL clip rect doesn't clip anything: the draw goes through unclipped.
    // So when a clip misses this region entirely, draw nothing until it ends. Text
    // that starts outside a view but whose rect reaches into this region (a long
    // line scrolled sideways, say) would otherwise paint over the neighbouring panel.
    if (clipped_out && !(command->type == GfxCmd::Type::CLIP || command->type == GfxCmd::Type::UNCLIP)) {
      continue;
    }
    
    switch (command->type) {
    case GfxCmd::Type::NONE:
      break;
    case GfxCmd::Type::TEXT:
      {
        TTF_Font *font = res->GetFont(command->resource_path);
        // GetFont() returns NULL for an id the pack doesn't have; skip the text like Render() does.
        if (font == nullptr) {
          break;
        }

        TTF_Text *text = gfx->texts.Get(font, command->text, [&] {
          return Owned<TTF_Text *, TTF_DestroyText>(TTF_CreateText(TextEngine, font, command->text.data(), command->text.size()));
        });
        if (text) {
          TTF_SetTextColor(text, r, g, b, a);
          TTF_DrawRendererText(text, command->rect.x, command->rect.y);
        }
      }
      break;
    case GfxCmd::Type::RECT:
      {
        SDL_SetRenderDrawColor(renderer, r, g, b, a);
        SDL_RenderFillRect(renderer, &command->rect);
      }
      break;
    case GfxCmd::Type::RECT_LINE:
      {
        SDL_SetRenderDrawColor(renderer, r, g, b, a);
        SDL_RenderRect(renderer, &command->rect);
      }
      break;
    case GfxCmd::Type::IMAGE:
      {
        ResourceImage *image = res->GetImage(command->resource_path);
        // Same for an image id that isn't in the pack (a thumbnail removed by RemoveTexture(), say).
        if (image == nullptr || image->texture == nullptr) {
          break;
        }

        SDL_SetTextureColorMod(image->texture, r, g, b);
        SDL_SetTextureAlphaMod(image->texture, a);

        if (image->trim) {
          SDL_RenderTexture(renderer, image->texture, &image->clip_rect, &command->rect);
        } else {
          SDL_RenderTexture(renderer, image->texture, NULL, &command->rect);
        }
      }
      break;
    case GfxCmd::Type::CLIP:
      {
        SDL_Rect clip_rect = {(int)command->rect.x, (int)command->rect.y, (int)command->rect.w, (int)command->rect.h};
        SDL_Rect intersection;
        if (SDL_GetRectIntersection(&clip_rect, &region_clip_rect, &intersection)) {
          SDL_SetRenderClipRect(renderer, &intersection);
          clipped_out = false;
        } else {
          SDL_SetRenderClipRect(renderer, &region_clip_rect);
          clipped_out = true;
        }
      }
      break;
    case GfxCmd::Type::UNCLIP:
      {
        SDL_SetRenderClipRect(renderer, &region_clip_rect);
        clipped_out = false;
      }
      break;
    }
  }

  SDL_SetRenderClipRect(renderer, NULL);
}

void GfxRenderer::Render(GfxBuffer *buffer, ResourcePack *Res)
{
  for (UZ i = 0; i < buffer->commands.size(); i++) {
    GfxCmd *command = &buffer->commands[i];
    if (command->type == GfxCmd::Type::TEXT) {
      TTF_Font *font = Res->GetFont(command->resource_path);
      if (font != nullptr) {
        int w = Res->MeasureWidth(font, command->text);
        if (command->rect.w <= 0.0f || (F32)w > command->rect.w) {
          command->rect.w = (F32)w;
        }
        if (command->rect.h <= 0.0f) {
          command->rect.h = (F32)TTF_GetFontHeight(font);
        }
      }
    }

    if (command->type == GfxCmd::Type::CLIP) {
      U64 hash = Fnv64::HashInit();
      hash = Fnv64::Hash(hash, command->type);
      hash = Fnv64::Hash(hash, command->rect.x);
      hash = Fnv64::Hash(hash, command->rect.y);
      hash = Fnv64::Hash(hash, command->rect.w);
      hash = Fnv64::Hash(hash, command->rect.h);
      cache.AddCommand(hash, {0, 0, (F32)cache.cells_x * 256.0f, (F32)cache.cells_y * 256.0f});
    } else if (command->type == GfxCmd::Type::UNCLIP) {
      U64 hash = Fnv64::HashInit();
      hash = Fnv64::Hash(hash, command->type);
      cache.AddCommand(hash, {0, 0, (F32)cache.cells_x * 256.0f, (F32)cache.cells_y * 256.0f});
    } else {
      U64 hash = Fnv64::HashInit();
      hash = Fnv64::Hash(hash, command->type);
      hash = Fnv64::Hash(hash, command->color);
      hash = Fnv64::Hash(hash, command->rect.x);
      hash = Fnv64::Hash(hash, command->rect.y);
      hash = Fnv64::Hash(hash, command->rect.w);
      hash = Fnv64::Hash(hash, command->rect.h);
      if (command->type == GfxCmd::Type::IMAGE) {
        hash = Fnv64::HashStr(hash, command->resource_path);
      } else if (command->type == GfxCmd::Type::TEXT) {
        hash = Fnv64::HashStr(hash, command->text);
      }
      cache.AddCommand(hash, command->rect);
    }
  }

  SDL_SetRenderTarget(renderer, target);
  cache.Swap([&](U64 /*hash*/, Rect rect){
    _DrawRegion(this, buffer, Res, rect);
  });
  SDL_SetRenderTarget(renderer, NULL);
  SDL_RenderTexture(renderer, target, NULL, NULL);
  texts.EndFrame();
  Res->text_widths.EndFrame();
}
