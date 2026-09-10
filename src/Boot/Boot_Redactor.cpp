#include <cassert>
#include <clocale>

#define SDL_MAIN_USE_CALLBACKS 1
#include <SDL3/SDL_messagebox.h>
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>

#include "Redactor/RedactorApp.hpp"
#include "Redactor/RedactorWindow.hpp"
#include "Doctor/Doctor.hpp"

SDL_AppResult SDL_AppInit(void **appstate, int argc, char *argv[])
{
  setlocale(LC_ALL, "en_US.UTF-8");
  SDL_SetHint(SDL_HINT_WINDOWS_RAW_KEYBOARD, "1");
  Doctor::Init();

  *appstate = new RedactorApp({argv, (UZ)argc});

  return SDL_APP_CONTINUE;
}

SDL_AppResult SDL_AppEvent(void *appstate, SDL_Event *event)
{
  RedactorApp *app = (RedactorApp*)appstate;

  // Route event to the appropriate window
  if (event->type == SDL_EVENT_WINDOW_CLOSE_REQUESTED ||
      event->type == SDL_EVENT_WINDOW_RESIZED ||
      event->type == SDL_EVENT_WINDOW_FOCUS_GAINED ||
      event->type == SDL_EVENT_WINDOW_FOCUS_LOST ||
      event->type == SDL_EVENT_WINDOW_MINIMIZED ||
      event->type == SDL_EVENT_WINDOW_RESTORED) {
    // Window events have a window ID
    RedactorWindow *window = app->GetWindowByID(event->window.windowID);
    if (window) {
      return window->Event(*event);
    }
  } else if (event->type == SDL_EVENT_MOUSE_MOTION ||
             event->type == SDL_EVENT_MOUSE_BUTTON_DOWN ||
             event->type == SDL_EVENT_MOUSE_BUTTON_UP ||
             event->type == SDL_EVENT_MOUSE_WHEEL) {
    // Mouse events - find window with mouse focus
    SDL_Window *focused = SDL_GetMouseFocus();
    if (focused) {
      SDL_WindowID id = SDL_GetWindowID(focused);
      RedactorWindow *window = app->GetWindowByID(id);
      if (window) {
        return window->Event(*event);
      }
    }
  } else if (event->type == SDL_EVENT_KEY_DOWN ||
             event->type == SDL_EVENT_KEY_UP ||
             event->type == SDL_EVENT_TEXT_INPUT) {
    // Keyboard events - find window with keyboard focus
    SDL_Window *focused = SDL_GetKeyboardFocus();
    if (focused) {
      SDL_WindowID id = SDL_GetWindowID(focused);
      RedactorWindow *window = app->GetWindowByID(id);
      if (window) {
        return window->Event(*event);
      }
    }
  } else if (event->type == SDL_EVENT_QUIT) {
    // On Linux, closing a window can generate both WINDOW_CLOSE_REQUESTED
    // and QUIT. If a window is already being closed (pending_close), the
    // QUIT is a platform side-effect — ignore it. The iterate loop handles
    // app termination when windows.empty().
    bool any_closing = false;
    for (auto &w : app->windows) {
      if (w->pending_close) { any_closing = true; break; }
    }
    if (!any_closing) {
      app->quit = true;
    }
  } else if (event->type == SDL_EVENT_DROP_FILE) {
    // Drop file - route to window with mouse focus
    SDL_Window *focused = SDL_GetMouseFocus();
    if (focused) {
      SDL_WindowID id = SDL_GetWindowID(focused);
      RedactorWindow *window = app->GetWindowByID(id);
      if (window) {
        return window->Event(*event);
      }
    }
  }

  return SDL_APP_CONTINUE;
}

SDL_AppResult SDL_AppIterate(void *appstate)
{
  RedactorApp *app = (RedactorApp*)appstate;

  // Check if quit was requested
  if (app->quit || app->windows.empty()) {
    return SDL_APP_SUCCESS;
  }

  // Iterate through all windows and call Frame() on each
  for (auto &window : app->windows) {
    SDL_AppResult result = window->Frame();
    if (result != SDL_APP_CONTINUE) {
      return result;
    }
  }

  // Close windows that were marked for closing during this frame
  for (auto it = app->windows.begin(); it != app->windows.end(); ) {
    if ((*it)->pending_close) {
      it = app->windows.erase(it);
    } else {
      ++it;
    }
  }

  if (app->windows.empty()) {
    return SDL_APP_SUCCESS;
  }

  return SDL_APP_CONTINUE;
}

void SDL_AppQuit(void *appstate, SDL_AppResult result)
{
  delete ((RedactorApp*)appstate);

  Doctor::Deinit();
}
