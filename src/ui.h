#ifndef RED_UI_H
#define RED_UI_H
#include <stdint.h>
#include <stdbool.h>
#include <SDL3/SDL.h>
#include <SDL3_ttf/SDL_ttf.h>

enum ui_cut_dir
{
    UI_CUT_DIR_LEFT,
    UI_CUT_DIR_RIGHT,
    UI_CUT_DIR_TOP,
    UI_CUT_DIR_BOTTOM,
};

enum ui_flags
{
    UI_FLAG_TEXT_ALIGN_LEFT = 1<<0,
};

struct ui_rect
{
    float x, y, w, h;
};

struct ui_element
{
    struct ui_rect rect;
};

struct ui_pass
{
    char text_buffer[1024];
    int text_buffer_len;

    SDL_Window *window;
    SDL_Renderer *renderer;
    TTF_TextEngine *text_engine;

    struct ui_element elements[2048];
    int elements_count;

    struct ui_rect rects[8];
    int rects_depth;
};

struct ui_rect ui_cut_rect_px(
    struct ui_rect *r,
    enum ui_cut_dir dir,
    float amount
);

struct ui_pass ui_pass_init(SDL_Window *window, SDL_Renderer *renderer, TTF_TextEngine *text_engine);
void ui_pass_cut_rect(struct ui_pass *pass, enum ui_cut_dir dir, float amount);
void ui_pass_pad_rect(struct ui_pass *pass, enum ui_cut_dir dir, float amount);

void ui_pass_draw_text(struct ui_pass *pass, TTF_Font *font, const char *text, uint32_t color, bool align_left);
void ui_pass_draw_icon(struct ui_pass *pass, TTF_Font *font, uint32_t icon, uint32_t color);
void ui_pass_draw_border(struct ui_pass *pass, enum ui_cut_dir side, float width);
void ui_pass_fill_rect(struct ui_pass *pass, uint32_t color);

void ui_scroll_y(struct ui_pass *pass, float amount);

void ui_clip(struct ui_pass *pass);
void ui_unclip(struct ui_pass *pass);

void ui_pass_set_rect(struct ui_pass *pass, struct ui_rect rect);
void ui_pass_pop_rect(struct ui_pass *pass);

void ui_measure_text(struct ui_pass *pass, TTF_Font *font, const char *text, bool align_left, struct ui_rect *dest);

void ui_pass_draw(struct ui_pass *pass);

#endif