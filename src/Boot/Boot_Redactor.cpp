#include <cassert>
#include <clocale>
#include <cstdlib>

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
  std::string serve_host = RedactorServer::kLoopbackHost;
  std::string serve_token_file;
  std::vector<std::string> serve_origins; // --allow-origin, comma-separated, repeatable
  bool serve_origins_given = false;
  for (int i = 1; i < argc; i++) {
    std::string_view a = argv[i];
    if (a == "--serve") {
      serve_mode = true;
    } else if (a.rfind("--serve=", 0) == 0) {
      serve_mode = true;
      serve_port = std::atoi(std::string(a.substr(8)).c_str());
    } else if (a.rfind("--workspace=", 0) == 0) {
      serve_workspace = std::string(a.substr(12));
    } else if (a.rfind("--host=", 0) == 0) {
      serve_host = std::string(a.substr(7));
    } else if (a.rfind("--token-file=", 0) == 0) {
      serve_token_file = std::string(a.substr(13));
    } else if (a.rfind("--allow-origin=", 0) == 0) {
      serve_origins_given = true;
      serve_origins.push_back(std::string(a.substr(15)));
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
    // A token the deployment chose (--token-file, or the environment), so
    // whatever starts the server already knows it. One that was given but
    // can't be used stops the start: falling back to a random token would
    // leave a server nobody can log in to.
    std::string token_error;
    auto preset_token = RedactorServer::PresetToken(serve_token_file, token_error);
    if (!preset_token) {
      Doctor::LogError("redactor --serve: %s", token_error.c_str());
      return SDL_APP_FAILURE;
    }
    // Read once, then gone from the environment: every process the server
    // starts (terminals, git and its hooks, language servers, plugin tasks)
    // would inherit it. SDL keeps its own copy, which processes started
    // through SDL get, so it goes from there too. /proc/<pid>/environ still
    // shows the value the process started with: --token-file avoids that.
    SDL_unsetenv_unsafe(RedactorServer::kTokenEnv);  // no server threads yet
    SDL_UnsetEnvironmentVariable(SDL_GetEnvironment(), RedactorServer::kTokenEnv);
    // Browser pages allowed to connect: --allow-origin, else the environment,
    // else (none) pages served from this machine. A malformed one stops the
    // start, like a bad token: a typo would otherwise lock the page out.
    std::string origins_csv;
    if (serve_origins_given) {
      for (const std::string &o : serve_origins) origins_csv += o + ",";
    } else if (const char *env = getenv(RedactorServer::kAllowedOriginsEnv)) {
      origins_csv = env;
    }
    for (UZ start = 0; start <= origins_csv.size();) {
      UZ comma = origins_csv.find(',', start);
      if (comma == std::string::npos) comma = origins_csv.size();
      std::string origin = origins_csv.substr(start, comma - start);
      while (!origin.empty() && origin.front() == ' ') origin.erase(0, 1);
      while (!origin.empty() && origin.back() == ' ') origin.pop_back();
      if (!origin.empty()) {
        if (!RedactorServer::IsUsableOrigin(origin)) {
          Doctor::LogError("redactor --serve: \"%s\" isn't an origin like https://ide.example.com "
                           "(http or https, a host, an optional :port, no path)", origin.c_str());
          return SDL_APP_FAILURE;
        }
        state->server->allowed_origins.push_back(origin);
      }
      start = comma + 1;
    }
    if (!state->server->Start(serve_workspace, serve_port, serve_host, *preset_token)) {
      Doctor::LogError("redactor --serve: failed to start");
      return SDL_APP_FAILURE;
    }
    Doctor::LogInfo("redactor --serve: listening on %s:%d, workspace=%s",
                     state->server->host.c_str(), state->server->port, state->server->workspace_dir.c_str());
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
  return state->app->HandleEvent(*event);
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

  return app->Iterate();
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
