#include <SDL3/SDL_video.h>
#include "resources.hpp"
#include <locale.h>
#define SDL_MAIN_USE_CALLBACKS 1
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>
#include <SDL3_ttf/SDL_ttf.h>
#include <SDL3_image/SDL_image.h>
#include "red.hpp"
#include "config.hpp"
#include <stdlib.h>

void default_sdl_error_assert(bool test, const char *message)
{
    if (!test)
    {
        SDL_Log("%s: %s", message, SDL_GetError());
        exit(1);
    }
}

SDL_Renderer *renderer;

SDL_AppResult SDL_AppInit(void **appstate, int argc, char *argv[])
{
    setlocale(LC_ALL, "en_US.UTF-8");
    config_t config = get_default_config();

    SDL_SetAppMetadata("Redactor", "1.0", "com.redactor.redactor");
    
    SDL_Window *window;
    TTF_TextEngine *text_engine;

    default_sdl_error_assert(SDL_Init(SDL_INIT_VIDEO), "Couldn't initialize SDL");
    default_sdl_error_assert(SDL_CreateWindowAndRenderer("redactor", 1280, 720, SDL_WINDOW_MOUSE_FOCUS|SDL_WINDOW_BORDERLESS|SDL_WINDOW_RESIZABLE, &window, &renderer), "Couldn't create window/renderer");
    default_sdl_error_assert(TTF_Init(), "Couldn't initialize SDL_ttf");
    text_engine = TTF_CreateRendererTextEngine(renderer);
    default_sdl_error_assert(text_engine, "Couldn't create text engine");
    SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_BLEND);
    SDL_StartTextInput(window);
    SDL_SetWindowMinimumSize(window, 400, 200);
    
    resources_t resources = resources_init(&config, renderer);
    red_init(window, renderer, text_engine, resources, config, argc, argv);

    return SDL_APP_CONTINUE;
}

SDL_AppResult SDL_AppEvent(void *appstate, SDL_Event *event)
{
    if (event->type == SDL_EVENT_QUIT)
    {
        return SDL_APP_SUCCESS;
    }
    
    red_event(event);
 
    return SDL_APP_CONTINUE;
}

SDL_AppResult SDL_AppIterate(void *appstate)
{
    SDL_SetRenderDrawColorFloat(renderer, 0, 0, 0, 1.0f);
    SDL_RenderClear(renderer);
    red_draw();
    SDL_RenderPresent(renderer);
    return SDL_APP_CONTINUE;
}

void SDL_AppQuit(void *appstate, SDL_AppResult result)
{
    red_destroy();
}

