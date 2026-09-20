#include <cassert>
#include <clocale>

#define SDL_MAIN_USE_CALLBACKS 1
#include <SDL3/SDL_messagebox.h>
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>
#ifdef REDACTOR_WEB
#include <emscripten.h>
#endif

#include "Redactor/RedactorApp.hpp"
#include "Redactor/RedactorWindow.hpp"
#include "Doctor/Doctor.hpp"

SDL_AppResult SDL_AppInit(void **appstate, int argc, char *argv[])
{
  setlocale(LC_ALL, "en_US.UTF-8");
  SDL_SetHint(SDL_HINT_WINDOWS_RAW_KEYBOARD, "1");
  SDL_SetHint(SDL_HINT_QUIT_ON_LAST_WINDOW_CLOSE, "0");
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
    // Mouse events - dispatch directly to the event's target windowID, falling back to mouse focus
    RedactorWindow *window = nullptr;
    if (event->type == SDL_EVENT_MOUSE_WHEEL && event->wheel.windowID != 0) {
      window = app->GetWindowByID(event->wheel.windowID);
    } else if (event->type == SDL_EVENT_MOUSE_MOTION && event->motion.windowID != 0) {
      window = app->GetWindowByID(event->motion.windowID);
    } else if ((event->type == SDL_EVENT_MOUSE_BUTTON_DOWN || event->type == SDL_EVENT_MOUSE_BUTTON_UP) && event->button.windowID != 0) {
      window = app->GetWindowByID(event->button.windowID);
    }
    if (!window) {
      SDL_Window *focused = SDL_GetMouseFocus();
      if (focused) {
        SDL_WindowID id = SDL_GetWindowID(focused);
        window = app->GetWindowByID(id);
      }
    }
    if (window) {
      return window->Event(*event);
    }
  } else if (event->type == SDL_EVENT_KEY_DOWN ||
             event->type == SDL_EVENT_KEY_UP ||
             event->type == SDL_EVENT_TEXT_INPUT) {
    // Keyboard events - dispatch directly to target windowID, falling back to keyboard focus
    RedactorWindow *window = nullptr;
    if ((event->type == SDL_EVENT_KEY_DOWN || event->type == SDL_EVENT_KEY_UP) && event->key.windowID != 0) {
      window = app->GetWindowByID(event->key.windowID);
    } else if (event->type == SDL_EVENT_TEXT_INPUT && event->text.windowID != 0) {
      window = app->GetWindowByID(event->text.windowID);
    }
    if (!window) {
      SDL_Window *focused = SDL_GetKeyboardFocus();
      if (focused) {
        SDL_WindowID id = SDL_GetWindowID(focused);
        window = app->GetWindowByID(id);
      }
    }
    if (window) {
      return window->Event(*event);
    }
  } else if (event->type == SDL_EVENT_QUIT) {
    // Genuine quit (SIGTERM, platform quit menu, etc.)
    // SDL_HINT_QUIT_ON_LAST_WINDOW_CLOSE is disabled — we handle
    // last-window termination ourselves via windows.empty() in iterate.
    app->quit = true;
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

#ifdef REDACTOR_WEB
  // Pace the loop with requestAnimationFrame directly. SDL's own handling of
  // renderer vsync on Emscripten is a trap: vsync on can't be confirmed, so SDL
  // emulates it by busy-waiting inside SDL_RenderPresent (87% of each frame's CPU
  // in a profile), and vsync off moves the loop onto setTimeout. So the renderer's
  // vsync is left alone (see RedactorWindow) and the loop timing is set here, once
  // the main loop exists.
  static bool loop_timing_set = false;
  if (!loop_timing_set) {
    emscripten_set_main_loop_timing(EM_TIMING_RAF, 1);
    loop_timing_set = true;
  }
#endif

  // --smoke-test: render a fixed number of frames, then exit cleanly —
  // used by CI to check the real windowed app starts and runs without
  // crashing, without needing a user to close the window.
  if (app->smoke_test_frames_remaining == 0) {
    return SDL_APP_SUCCESS;
  }
  if (app->smoke_test_frames_remaining > 0) {
    app->smoke_test_frames_remaining--;
  }

  // Check if quit was requested
  if (app->quit || app->windows.empty()) {
    return SDL_APP_SUCCESS;
  }

  // Reload plugin scripts whose files changed on disk. Throttled — this
  // runs once per frame otherwise, and a plugin's mtime doesn't need
  // checking that often.
  Uint64 now = SDL_GetTicks();
  if (now - app->last_plugin_poll_time > 1000) {
    app->ext_host.PollForChanges();
    app->last_plugin_poll_time = now;
  }

  // Iterate by index — Frame() may call CreateWindow() which push_back's
  // to the vector, invalidating range-for iterators. Index-based loop is
  // safe because we re-index into the (possibly reallocated) vector.
  // Only iterate windows that existed at the start of this frame.
  size_t window_count = app->windows.size();
  for (size_t i = 0; i < window_count; i++) {
    SDL_AppResult result = app->windows[i]->Frame();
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
