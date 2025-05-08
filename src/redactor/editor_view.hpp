#ifndef RED_EDITOR_VIEW_H
#define RED_EDITOR_VIEW_H

#include <SDL3/SDL_rect.h>
#include <SDL3_ttf/SDL_ttf.h>
#include "editor.hpp"
#include "config.hpp"
#include "resources.hpp"
#include "redactor/Graphics.hpp"

struct editor_view {
    SDL_FPoint scroll;
    SDL_FRect dest;
    resources_t resources;
    bool show_lines;
    struct editor editor;
    bool focused;
    bool hovered;
    config_t config;
};

struct editor_view editor_view_init(const char *initial_text, resources_t resources, config_t config);
// Returns true if the event was handled
bool editor_view_handle_event(struct editor_view *view, SDL_Event *event);
void editor_view_draw(struct editor_view *view, graphics_builder *builder);
void editor_view_deinit(struct editor_view *view);

#endif // RED_EDITOR_VIEW_H 
