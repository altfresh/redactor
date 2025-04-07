#ifndef RED_TEXT_EDITOR_UI_H
#define RED_TEXT_EDITOR_UI_H
#include "SDL3/SDL_rect.h"
#include "SDL3_ttf/SDL_ttf.h"
#include "buffer.h"

struct text_editor_ui_data {
    bool show_lines;

    float line_height;
    SDL_FPoint scroll;
    SDL_FRect dest;

    struct buffer *buffer;
    struct buffer_marker marker;

    // TODO: Group them later, when I implement a cached renderer.
    TTF_TextEngine *text_engine;
    TTF_Font *font;
    SDL_Window *window;
    SDL_Renderer *renderer;
};


void text_editor_ui_adjust_scroll(struct text_editor_ui_data *data, SDL_FPoint *scroll);
void text_editor_ui_draw(struct text_editor_ui_data *data);

#endif