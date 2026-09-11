#pragma once

#include <SDL3/SDL.h>
#include <SDL3/SDL_gpu.h>
#include "Gfx/Graphics.hpp"
#include "GlyphAtlas.hpp"
#include <vector>

struct Vertex {
    float x, y;
    float u, v;
    uint8_t r, g, b, a;
};

// Placeholder for the upcoming SDL_GPU backend
struct GpuRenderer
{
  SDL_GPUDevice *device;
  SDL_Window *window;
  
  SDL_GPUShader *vertex_shader;
  SDL_GPUShader *fragment_shader;
  SDL_GPUGraphicsPipeline *pipeline;
  GlyphAtlas *atlas;
  SDL_GPUSampler *sampler;
  
  SDL_GPUBuffer *vertex_buffer;
  SDL_GPUTransferBuffer *vertex_transfer_buffer;
  uint32_t vertex_capacity;
  
  static GpuRenderer Create(SDL_Window *window, const char *font_path);
  void Resize();
  void Render(GfxBuffer *buffer, ResourcePack *res);
  void Destroy();
};
