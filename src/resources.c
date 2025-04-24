#include "resources.h"
#include "SDL3/SDL_surface.h"
#include "SDL3_image/SDL_image.h"

resources_t resources_init(config_t *config, SDL_Renderer *renderer)
{
    resources_t resources = {0};
    resources.font_ui = TTF_OpenFont(config->resources.font_ui, 20);
    resources.font_mono = TTF_OpenFont(config->resources.font_mono, 20);
    resources.font_mono_big = TTF_OpenFont(config->resources.font_mono, 40);
    SDL_Surface *icons_surface = IMG_Load(config->resources.icons);
    resources.icons = SDL_CreateTextureFromSurface(renderer, icons_surface);
    SDL_DestroySurface(icons_surface);
    return resources;
}

void resources_destroy(resources_t *resources)
{
    TTF_CloseFont(resources->font_ui);
    TTF_CloseFont(resources->font_mono);
    TTF_CloseFont(resources->font_mono_big);
    SDL_DestroyTexture(resources->icons);
}