#ifndef RED_RED_H
#define RED_RED_H
#include "config.hpp"
#include <SDL3/SDL.h>
#include <SDL3_ttf/SDL_ttf.h>
#include "resources.hpp"

void red_init(
    SDL_Window *window,
    SDL_Renderer *renderer,
    TTF_TextEngine *text_engine,
    resources_t resources,
    config_t config,
    int argc,
    char **argv
);

void red_event(SDL_Event *event);
void red_draw();
void red_destroy();

#endif