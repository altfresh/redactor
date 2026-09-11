#pragma once

#include <SDL3/SDL.h>
#include <SDL3/SDL_gpu.h>
#include "Gfx/Graphics.hpp"

// Placeholder for the upcoming SDL_GPU backend
struct GpuRenderer
{
  SDL_GPUDevice *device;
  SDL_Window *window;
  
  static GpuRenderer Create(SDL_Window *window);
  void Resize();
  void Render(GfxBuffer *buffer, ResourcePack *res);
  void Destroy();
};
