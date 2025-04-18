#ifndef RED_TEXT_EDITOR_UI_H
#define RED_TEXT_EDITOR_UI_H
#include "SDL3/SDL_rect.h"
#include "SDL3_ttf/SDL_ttf.h"
#include "../buffer.h"
#include "../gfx.h"

struct text_editor_colorscheme {
    uint32_t background;
    uint32_t text;
    uint32_t line_numbers;
    uint32_t cursor;
    uint32_t border;
    uint32_t selection;
    uint32_t tint;
};

struct text_editor_ui_data {
    bool show_lines;

    float line_height;
    SDL_FPoint scroll;
    SDL_FRect dest;

    struct buffer *buffer;
    struct buffer_range range;

    struct gfx_state *gfx;
    TTF_Font *font;

    struct text_editor_colorscheme colorscheme;
};

struct scroll_underscan {
    float vertical;
    float horizontal;
};

struct buffer_marker text_editor_ui_map_point(struct text_editor_ui_data *data, SDL_FPoint point);
void text_editor_set_scroll(struct text_editor_ui_data *data, SDL_FPoint scroll);
void text_editor_ui_adjust_scroll(struct text_editor_ui_data *data, struct scroll_underscan underscan, SDL_FPoint *scroll);
void text_editor_ui_draw(struct text_editor_ui_data *data);

#endif