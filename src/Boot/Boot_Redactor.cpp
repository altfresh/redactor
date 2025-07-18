#include <cassert>
#include <clocale>

#define SDL_MAIN_USE_CALLBACKS 1
#include <SDL3/SDL_messagebox.h>
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>

#include "Redactor/Redactor.hpp"
#include "Doctor/Doctor.hpp"

SDL_AppResult SDL_AppInit(void **appstate, int argc, char *argv[])
{
  setlocale(LC_ALL, "en_US.UTF-8");
  SDL_SetHint(SDL_HINT_WINDOWS_RAW_KEYBOARD, "1");
  Doctor::Init();

  *appstate = new Redactor({argv, (UZ)argc});

  return SDL_APP_CONTINUE;
}

SDL_AppResult SDL_AppEvent(void *appstate, SDL_Event *event)
{
  return ((Redactor*)appstate)->Event(*event);
}

SDL_AppResult SDL_AppIterate(void *appstate)
{
  return ((Redactor*)appstate)->Frame();
}

void SDL_AppQuit(void *appstate, SDL_AppResult result)
{
  delete ((Redactor*)appstate);

  Doctor::Deinit();
}
