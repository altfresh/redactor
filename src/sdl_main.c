#include "SDL3/SDL_video.h"
#include <locale.h>
#include <stdio.h>
#define SDL_MAIN_USE_CALLBACKS 1
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>
#include <SDL3_ttf/SDL_ttf.h>
#include <SDL3_image/SDL_image.h>
#include "red.h"
#include "config.h"
#include <stdlib.h>

struct app_state
{
    SDL_Window *window;
    SDL_Renderer *renderer;
    TTF_TextEngine *text_engine;
    TTF_Font *font_ui;
    TTF_Font *font_code;
};

void default_sdl_error_assert(bool test, const char *message)
{
    if (!test)
    {
        SDL_Log("%s: %s", message, SDL_GetError());
        exit(1);
    }
}

SDL_AppResult SDL_AppInit(void **appstate, int argc, char *argv[])
{
    setlocale(LC_ALL, "en_US.UTF-8");
    struct config config = get_default_config();

    SDL_SetAppMetadata("Redactor", "1.0", "com.redactor.redactor");
    
    *appstate = SDL_malloc(sizeof(struct app_state));
    default_sdl_error_assert(*appstate != NULL, "Couldn't allocate memory for app state");
    struct app_state *state = (struct app_state *)*appstate;
    default_sdl_error_assert(SDL_Init(SDL_INIT_VIDEO), "Couldn't initialize SDL");
    default_sdl_error_assert(SDL_CreateWindowAndRenderer("redactor", 1280, 720, SDL_WINDOW_MOUSE_FOCUS|SDL_WINDOW_BORDERLESS|SDL_WINDOW_RESIZABLE, &state->window, &state->renderer), "Couldn't create window/renderer");
    default_sdl_error_assert(TTF_Init(), "Couldn't initialize SDL_ttf");
    state->text_engine = TTF_CreateRendererTextEngine(state->renderer);
    default_sdl_error_assert(state->text_engine, "Couldn't create text engine");

    state->font_code = TTF_OpenFont(config.resources.font_mono, 22);
    default_sdl_error_assert(state->font_code, "Couldn't load font");
    state->font_ui = TTF_OpenFont(config.resources.font_ui, 22);
    default_sdl_error_assert(state->font_ui, "Couldn't load font");
    SDL_SetRenderDrawBlendMode(state->renderer, SDL_BLENDMODE_BLEND);
    SDL_StartTextInput(state->window);
    SDL_SetWindowMinimumSize(state->window, 400, 200);
    red_init(
        state->window, state->renderer, state->text_engine, state->font_ui, state->font_code, config, argc, argv
    );

    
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
    struct app_state *state = (struct app_state *)appstate;

    SDL_SetRenderDrawColorFloat(state->renderer, 0, 0, 0, SDL_ALPHA_OPAQUE_FLOAT);

    SDL_RenderClear(state->renderer);

    red_draw();

    SDL_RenderPresent(state->renderer);

    return SDL_APP_CONTINUE;
}

void SDL_AppQuit(void *appstate, SDL_AppResult result)
{
}

