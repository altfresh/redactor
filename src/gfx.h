#ifndef RED_GFX_H
#define RED_GFX_H

#include "SDL3/SDL_render.h"
#include "SDL3_ttf/SDL_ttf.h"

struct gfx_state {
    SDL_Window *window;
    SDL_Renderer *renderer;
    TTF_TextEngine *text_engine;
};

struct gfx_state gfx_start(SDL_Window *window, SDL_Renderer *renderer, TTF_TextEngine *text_engine);
void gfx_fill_rect(struct gfx_state *gfx, SDL_FRect rect, Uint32 color);
void gfx_draw_rect(struct gfx_state *gfx, SDL_FRect rect, Uint32 color);
void gfx_draw_text(struct gfx_state *gfx, TTF_Font *font, const char *text, SDL_FPoint point, Uint32 color);
void gfx_draw_char(struct gfx_state *gfx, TTF_Font *font, int c, SDL_FPoint point, Uint32 color);
void gfx_begin_clipping(struct gfx_state *gfx, SDL_FRect rect);
void gfx_end_clipping(struct gfx_state *gfx);
void gfx_draw_aligned_text(struct gfx_state *gfx, TTF_Font *font, SDL_FRect dest, const char *text, float align_x, float align_y, uint32_t color);
void gfx_draw_aligned_text_scaled(struct gfx_state *gfx, TTF_Font *font, SDL_FRect dest, const char *text, float align_x, float align_y, uint32_t color, float scale);
SDL_FPoint gfx_measure_text(struct gfx_state *gfx, TTF_Font *font, const char *text);

#endif // RED_GFX_H