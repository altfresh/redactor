#include "gfx.h"
#include "SDL3_ttf/SDL_ttf.h"

struct gfx_state gfx_start(SDL_Window *window, SDL_Renderer *renderer, TTF_TextEngine *text_engine)
{
    struct gfx_state gfx = {
        .window = window,
        .renderer = renderer,
        .text_engine = text_engine
    };
    return gfx;
}

void gfx_fill_rect(struct gfx_state *gfx, SDL_FRect rect, Uint32 color)
{
    SDL_SetRenderDrawColor(gfx->renderer, color >> 24, color >> 16, color >> 8, color);
    SDL_RenderFillRect(gfx->renderer, &rect);
}

void gfx_draw_rect(struct gfx_state *gfx, SDL_FRect rect, Uint32 color)
{
    SDL_SetRenderDrawColor(gfx->renderer, color >> 24, color >> 16, color >> 8, color);
    SDL_RenderRect(gfx->renderer, &rect);
}

void gfx_draw_text(struct gfx_state *gfx, TTF_Font *font, const char *text, SDL_FPoint point, Uint32 color)
{
    TTF_Text *ttf_text = TTF_CreateText(gfx->text_engine, font, text, 0);

    TTF_SetTextColor(ttf_text, color>>24, color>>16, color>>8, color);
    TTF_DrawRendererText(ttf_text, point.x, point.y);

    TTF_DestroyText(ttf_text);
}

void gfx_draw_aligned_text(struct gfx_state *gfx, TTF_Font *font, SDL_FRect dest, const char *text, float align_x, float align_y, uint32_t color)
{
    SDL_FPoint size = gfx_measure_text(gfx, font, text);

    float x = dest.x + (dest.w - size.x)*align_x;
    float y = dest.y + (dest.h - size.y)*align_y;

    gfx_draw_text(gfx, font, text, (SDL_FPoint){x, y}, color);
}

SDL_FPoint gfx_measure_text(struct gfx_state *gfx, TTF_Font *font, const char *text)
{
    SDL_FPoint point;
    int measured_width;
    size_t measured_length;

    TTF_MeasureString(font, text, 0, 0, &measured_width, &measured_length);

    point.x = (float)measured_width;
    point.y = (float)TTF_GetFontHeight(font);
    return point;
}

void gfx_begin_clipping(struct gfx_state *gfx, SDL_FRect rect)
{
    SDL_Rect clip_rect = { (int)rect.x, (int)rect.y, (int)rect.w, (int)rect.h };
    SDL_SetRenderClipRect(gfx->renderer, &clip_rect);
}

void gfx_end_clipping(struct gfx_state *gfx)
{
    SDL_SetRenderClipRect(gfx->renderer, NULL);
}
