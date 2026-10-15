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
#include "Redactor/RedactorServer.hpp"
#include "Doctor/Doctor.hpp"
#include <string>
#include <string_view>
#include <cstdlib>

// SDL_AppInit only gets one void* to carry forward, and --serve mode runs
// a wholly different loop (no windows, no rendering) from the normal one —
// see doc/server-prd.md. Both branches are threaded through every callback
// below rather than only Init, since RedactorApp's constructor unconditionally
// calls SDL_Init(SDL_INIT_VIDEO) and opens a window; --serve must never reach
// that (real headless environments have no display to open).
struct BootState
{
  bool serve_mode = false;
  Box<RedactorApp> app;            // normal mode
  Box<RedactorServer> server;      // --serve mode
};

SDL_AppResult SDL_AppInit(void **appstate, int argc, char *argv[])
{
  setlocale(LC_ALL, "en_US.UTF-8");
  Doctor::Init();

  bool serve_mode = false;
  int serve_port = 0;
  std::string serve_workspace;
  for (int i = 1; i < argc; i++) {
    std::string_view a = argv[i];
    if (a == "--serve") {
      serve_mode = true;
    } else if (a.rfind("--serve=", 0) == 0) {
      serve_mode = true;
      serve_port = std::atoi(std::string(a.substr(8)).c_str());
    } else if (a.rfind("--workspace=", 0) == 0) {
      serve_workspace = std::string(a.substr(12));
    }
  }

  // Owned by SDL's callbacks until SDL_AppQuit takes it back.
  BootState *state = Box<BootState>::Make().Release();
  *appstate = state;

  if (serve_mode) {
    state->serve_mode = true;
    // No SDL_INIT_VIDEO here on purpose: --serve opens no window and must
    // work on a machine with no display server at all. SDL_INIT_EVENTS is
    // enough to keep SDL_main's callback loop (and SDL_Delay) running.
    SDL_Init(SDL_INIT_EVENTS);

    state->server = Box<RedactorServer>::Make();
    if (!state->server->Start(serve_workspace, serve_port)) {
      Doctor::LogError("redactor --serve: failed to start");
      return SDL_APP_FAILURE;
    }
    Doctor::LogInfo("redactor --serve: listening on 127.0.0.1:%d, workspace=%s",
                     state->server->port, state->server->workspace_dir.c_str());
    return SDL_APP_CONTINUE;
  }

  SDL_SetHint(SDL_HINT_WINDOWS_RAW_KEYBOARD, "1");
  SDL_SetHint(SDL_HINT_QUIT_ON_LAST_WINDOW_CLOSE, "0");
  state->app = Box<RedactorApp>::Make(std::span<char *>{argv, (UZ)argc});

  return SDL_APP_CONTINUE;
}

SDL_AppResult SDL_AppEvent(void *appstate, SDL_Event *event)
{
  BootState *state = (BootState*)appstate;
  if (state->serve_mode) {
    if (event->type == SDL_EVENT_QUIT) return SDL_APP_SUCCESS;
    return SDL_APP_CONTINUE;
  }
  RedactorApp *app = state->app.get();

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
  } else if (event->type == SDL_EVENT_DROP_FILE ||
             event->type == SDL_EVENT_DROP_POSITION ||
             event->type == SDL_EVENT_DROP_BEGIN ||
             event->type == SDL_EVENT_DROP_COMPLETE) {
    // Drop file/position - route to window with mouse focus or drop windowID
    SDL_WindowID id = event->drop.windowID;
    RedactorWindow *window = id ? app->GetWindowByID(id) : nullptr;
    if (!window) {
      SDL_Window *focused = SDL_GetMouseFocus();
      if (focused) {
        window = app->GetWindowByID(SDL_GetWindowID(focused));
      }
    }
    if (window) {
      return window->Event(*event);
    }
  } else if (event->type == SDL_EVENT_WILL_ENTER_BACKGROUND ||
             event->type == SDL_EVENT_DID_ENTER_BACKGROUND) {
    // Mobile lifecycle suspend: auto-save dirty buffers
    app->crash_recovery.SaveDirtyBuffers(app->editor_controller);
  } else if (event->type == SDL_EVENT_WILL_ENTER_FOREGROUND ||
             event->type == SDL_EVENT_DID_ENTER_FOREGROUND) {
    // Mobile lifecycle resume: refresh files and reconnect remote client if needed
    app->FilesChanged();
    if (app->remote_client && !app->remote_client->IsConnected() && app->remote_client->port > 0) {
      app->remote_client->Connect(app->remote_client->host, app->remote_client->port, app->remote_client->token);
    }
  }

  return SDL_APP_CONTINUE;
}

SDL_AppResult SDL_AppIterate(void *appstate)
{
  BootState *state = (BootState*)appstate;
  if (state->serve_mode) {
    // The WebSocket server itself runs on ixwebsocket's own thread(s) (see
    // RedactorServer::Start); this loop drains LSP responses/diagnostics
    // and sweeps timed-out lsp.* sessions (RedactorServer::PumpSessions),
    // then idles until the next tick.
    state->server->PumpSessions();
    SDL_Delay(50);
    return state->server->running ? SDL_APP_CONTINUE : SDL_APP_SUCCESS;
  }
  RedactorApp *app = state->app.get();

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

  // A save that made a new file (Save As, or a buffer whose file was
  // deleted) shows it in every window's file tree.
  for (auto &editor : app->editor_controller.editors) {
    if (editor->created_file) app->FilesChanged();
    editor->created_file = false;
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

void SDL_AppQuit(void *appstate, SDL_AppResult /*result*/)
{
  {
    Box<BootState> state((BootState*)appstate);
    if (state->serve_mode) {
      state->server->Stop();
      SDL_Quit();
    }
  }  // the app or the server goes here, before Doctor does

  Doctor::Deinit();
}
