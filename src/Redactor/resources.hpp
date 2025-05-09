#ifndef RED_RESOURCES_H
#define RED_RESOURCES_H

#include <SDL3_ttf/SDL_ttf.h>   
#include <SDL3/SDL_render.h>
#include "config.hpp"

typedef struct {
    TTF_Font *font_ui;
    TTF_Font *font_mono;
    TTF_Font *font_mono_big;
    SDL_Texture *icons;
} resources_t;

resources_t resources_init(config_t *config, SDL_Renderer *renderer);
void resources_destroy(resources_t *resources);

#endif

