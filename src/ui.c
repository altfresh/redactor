#include "ui.h"
#include "SDL3/SDL_stdinc.h"
#include "logging.h"
#include <assert.h>
#include <stdio.h>

static SDL_FRect ui_rect_to_rect(struct ui_rect *rect)
{
    SDL_FRect r = { rect->x, rect->y, rect->w, rect->h };
    return r;
}

static struct ui_rect ui_rect_from_rect(SDL_FRect *rect)
{
    struct ui_rect r = { rect->x, rect->y, rect->w, rect->h };
    return r;
}

struct ui_rect ui_cut_rect_px(
    struct ui_rect *rect,
    enum ui_cut_dir dir,
    float amount
)
{
    struct ui_rect rect_out = *rect;

    switch (dir)
    {
    case UI_CUT_DIR_LEFT:
        rect_out.x = rect->x;
        rect_out.w = amount;
        rect->x += amount;
        rect->w -= amount;
        break;
    case UI_CUT_DIR_RIGHT:
        rect->w -= amount;
        rect_out.x = rect->x + rect->w;
        rect_out.w = amount;
        break;
    case UI_CUT_DIR_TOP:
        rect_out.y = rect->y;
        rect_out.h = amount;
        rect->y += amount;
        rect->h -= amount;
        break;
    case UI_CUT_DIR_BOTTOM:
        rect->h -= amount;
        rect_out.y = rect->y + rect->h;
        rect_out.h = amount;
        break;
    }

    return rect_out;
}

static const char *ui_pass_add_text(struct ui_pass *pass, const char *text)
{
    int len = strlen(text);
    if (pass->text_buffer_len + len >= 1024)
    {
        log_error("ui_pass_add_text: text buffer overflow");
        return NULL;
    }

    strcpy(pass->text_buffer + pass->text_buffer_len, text);
    const char *result = pass->text_buffer + pass->text_buffer_len;
    pass->text_buffer_len += len + 1;
    return result;
}

struct ui_pass ui_pass_init(SDL_Window *window, SDL_Renderer *renderer, TTF_TextEngine *text_engine)
{
    struct ui_pass pass = { 0 };
    pass.window = window;
    pass.renderer = renderer;
    pass.text_engine = text_engine;

    int w, h;
    SDL_GetWindowSize(window, &w, &h);
    struct ui_rect rect = { 0, 0, w, h };

    ui_pass_set_rect(&pass, rect);
    return pass;
}

void ui_pass_cut_rect(struct ui_pass *pass, enum ui_cut_dir dir, float amount)
{
    assert(pass->rects_depth > 0);
    struct ui_rect *rect = &pass->rects[pass->rects_depth-1];
    struct ui_rect rect_out = ui_cut_rect_px(rect, dir, amount);
    ui_pass_set_rect(pass, rect_out);
}

void ui_pass_pop_rect(struct ui_pass *pass)
{
    assert(pass->rects_depth > 0);
    pass->rects_depth--;
}

void ui_pass_set_rect(struct ui_pass *pass, struct ui_rect rect)
{
    assert(pass->rects_depth < 8);
    assert(pass->elements_count < 2048);
    pass->rects[pass->rects_depth++] = rect;
    struct ui_element new = { 0 };
    new.rect = rect;
    pass->elements[pass->elements_count++] = new;
}

void ui_measure_text(struct ui_pass *pass, TTF_Font *font, const char *text, bool align_left, struct ui_rect *dest)
{
    assert(pass->rects_depth > 0);
    struct ui_rect rect = pass->rects[pass->rects_depth-1];

    int measured_width;
    size_t measured_length;

    TTF_MeasureString(font, text, strlen(text), rect.w, &measured_width, &measured_length);

    dest->x = rect.x;
    dest->y = rect.y;
    dest->w = measured_width;
    dest->h = TTF_GetFontHeight(font);
}

void ui_pass_draw_text(struct ui_pass *pass, TTF_Font *font, const char *text, uint32_t color, bool align_left)
{
    assert(pass->rects_depth > 0);
    struct ui_rect rect = pass->rects[pass->rects_depth-1];

    SDL_FRect r = ui_rect_to_rect(&rect);

    TTF_Text *ttf_text = TTF_CreateText(pass->text_engine, font, text, 0);

    struct ui_rect measured;
    ui_measure_text(pass, font, text, align_left, &measured);

    int x = r.x+(r.w-measured.w)/2;
    int y = r.y+(r.h-measured.h)/2;
    if (align_left) x = r.x;

    TTF_SetTextColor(ttf_text, color>>24, color>>16, color>>8, color);
    TTF_DrawRendererText(ttf_text, x, y);
   
    TTF_DestroyText(ttf_text);
}

void ui_scroll_y(struct ui_pass *pass, float amount)
{
    assert(pass->rects_depth > 0);
    struct ui_rect *rect = &pass->rects[pass->rects_depth-1];

    rect->y -= amount;
}
void ui_clip(struct ui_pass *pass)
{
    assert(pass->rects_depth > 0);
    struct ui_rect rect = pass->rects[pass->rects_depth-1];
    SDL_FRect r = ui_rect_to_rect(&rect);
    SDL_Rect r2 = {r.x, r.y, r.w, r.h};

    SDL_SetRenderClipRect(pass->renderer, &r2);
}

void ui_unclip(struct ui_pass *pass)
{
    SDL_SetRenderClipRect(pass->renderer, NULL);
}

void ui_pass_fill_rect(struct ui_pass *pass, uint32_t color)
{
    assert(pass->rects_depth > 0);
    struct ui_rect rect = pass->rects[pass->rects_depth-1];

    SDL_FRect r = ui_rect_to_rect(&rect);

    SDL_SetRenderDrawColor(pass->renderer, color>>24, color>>16, color>>8, color);
    SDL_RenderFillRect(pass->renderer, &r);
}

void ui_pass_pad_rect(struct ui_pass *pass, enum ui_cut_dir dir, float amount)
{
    assert(pass->rects_depth > 0);
    struct ui_rect *rect = &pass->rects[pass->rects_depth-1];
    struct ui_rect rect_out = ui_cut_rect_px(rect, dir, amount);
}

void ui_pass_draw_icon(struct ui_pass *pass, TTF_Font *font, uint32_t icon, uint32_t color)
{
    assert(pass->rects_depth > 0);
    struct ui_rect rect = pass->rects[pass->rects_depth-1];

    SDL_FRect r = ui_rect_to_rect(&rect);

    char icon_str[5] = { 0 }; // Up to 4 bytes for UTF-8, plus null terminator
    SDL_UCS4ToUTF8(icon, icon_str);
    TTF_Text *text = TTF_CreateText(pass->text_engine, font, icon_str, 0);

    struct ui_rect measured;
    ui_measure_text(pass, font, icon_str, false, &measured);

    int x = r.x+(r.w-measured.w)/2;
    int y = r.y+(r.h-measured.h)/2;

    TTF_SetTextColor(text, color>>24, color>>16, color>>8, color);
    TTF_DrawRendererText(text, x, y);

    TTF_DestroyText(text);
}

void ui_pass_draw_border(struct ui_pass *pass, enum ui_cut_dir side, float width)
{
    assert(pass->rects_depth > 0);
    struct ui_rect rect = pass->rects[pass->rects_depth-1];
    
    struct ui_rect border = ui_cut_rect_px(&rect, side, width);

    SDL_FRect r = ui_rect_to_rect(&border);

    SDL_SetRenderDrawColor(pass->renderer, 0x44, 0x44, 0x44, 0xFF); // TODO: Remove hardcoded color
    SDL_RenderFillRect(pass->renderer, &r);
}


