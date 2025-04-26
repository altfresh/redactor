#ifndef RED_TEXT_EDITOR_UI_H
#define RED_TEXT_EDITOR_UI_H
#include "SDL3/SDL_rect.h"
#include "SDL3_ttf/SDL_ttf.h"
#include "../buffer.h"
#include "../gfx.h"
#include "../config.h"

typedef struct
{
    bool show_lines;

    float line_height;
    SDL_FPoint scroll;
    SDL_FRect dest;

    struct buffer *buffer;
    struct buffer_range range;

    struct gfx_state *gfx;
    TTF_Font *font;
    TTF_Font *font_big;
    
    config_colorscheme_t colorscheme;
} text_editor_ui_data_t;

typedef struct
{
    struct buffer_range range;
    TTF_Font *font;
    rgba_t color;
} text_layout_segment_t;

// TODO: Arena allocator.
typedef struct
{
    text_layout_segment_t *segments;
    int count;
    float height;
} text_layout_line_t;

typedef struct
{
    text_editor_ui_data_t data;
    text_layout_line_t *lines;
    int count;
} text_layout_data_t;

typedef struct
{
    float vertical;
    float horizontal;
} scroll_underscan_t;

text_layout_data_t text_layout_data_generate(text_editor_ui_data_t data);
void text_layout_data_free(text_layout_data_t *data);
void text_layout_data_draw(text_layout_data_t data, struct gfx_state *gfx, struct buffer *buffer);
struct buffer_marker text_layout_map_point(text_layout_data_t data, SDL_FPoint point);
void text_layout_set_scroll(text_layout_data_t *data, SDL_FPoint scroll);

// struct buffer_marker text_editor_ui_map_point(struct text_editor_ui_data *data, SDL_FPoint point);
// void text_editor_set_scroll(struct text_editor_ui_data *data, SDL_FPoint scroll);
// void text_editor_ui_adjust_scroll(struct text_editor_ui_data *data, struct scroll_underscan underscan, SDL_FPoint *scroll);
// void text_editor_ui_draw(struct text_editor_ui_data *data);

#endif