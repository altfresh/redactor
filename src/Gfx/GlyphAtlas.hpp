#pragma once
#include <SDL3/SDL.h>
#include <SDL3/SDL_gpu.h>
#include <unordered_map>
#include <vector>

struct GlyphInfo {
    float u0, v0, u1, v1; // Texture coordinates
    float x0, y0, x1, y1; // Quad bounds relative to baseline
    float advance;
};

struct GlyphAtlas {
    SDL_GPUTexture *texture;
    SDL_GPUSampler *sampler;
    std::unordered_map<int, GlyphInfo> glyphs;
    float font_size;
    float ascent;
    float descent;
    float line_gap;
    
    // Generates the atlas CPU-side and uploads it to SDL_GPU
    static GlyphAtlas* Create(SDL_GPUDevice *device, SDL_Window *window, const char* ttf_path, float size);
    void Destroy(SDL_GPUDevice *device);
};
