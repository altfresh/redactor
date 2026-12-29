#pragma once

// A real RedactorApp, its window on SDL's "dummy" video driver (software
// rendering, no display needed), driven through the same HandleEvent and
// Iterate as the app's main loop. The runner gives each test its own process
// and HOME, so the app's globals and settings start fresh every time.

#include "test_common.hpp"
#include "Basics/Box.hpp"
#include "Basics/Paths.hpp"
#include "Redactor/RedactorApp.hpp"
#include "Redactor/RedactorWindow.hpp"
#include "TextEngine/Editor.hpp"
#include "SDL3/SDL.h"

#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

struct TestApp
{
  std::filesystem::path workspace;
  Box<RedactorApp> app;

  using Files = std::vector<std::pair<std::string, std::string>>;  // path, text

  // Writes `files` into a fresh workspace dir, starts the app on that folder,
  // then opens `open` (a file in it) if given.
  //
  // The workspace is always the project: with no folder open the app falls
  // back to the working directory, the source checkout, and its git commands
  // would stash and pop the developer's own changes.
  //
  // `reuse` starts the app on an existing workspace as it is (a restart of an
  // earlier TestApp, which must be gone): nothing is wiped or written.
  explicit TestApp(const Files &files = {}, const std::string &open = "", std::vector<std::string> extra_args = {},
                   const std::filesystem::path &reuse = {})
  {
    this->workspace = reuse.empty() ? std::filesystem::canonical(TestTempDir("workspace")) : reuse;
    for (const auto &[rel, text] : files) {
      std::filesystem::create_directories((this->workspace / rel).parent_path());
      std::ofstream(this->workspace / rel, std::ios::binary) << text;
    }
    SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "dummy");
    // No native file dialogs (the desktop portal, zenity): SDL reports them
    // failed at once instead.
    SDL_SetHint(SDL_HINT_FILE_DIALOG_DRIVER, "none");
    SDL_SetHint(SDL_HINT_QUIT_ON_LAST_WINDOW_CLOSE, "0");
    std::vector<std::string> args = {"redactor"};
    for (std::string &a : extra_args) args.push_back(std::move(a));
    args.push_back(this->workspace.string());
    this->argv_storage = args;
    for (std::string &a : this->argv_storage) this->argv.push_back(a.data());
    this->app = Box<RedactorApp>::Make(std::span<char *>{this->argv.data(), this->argv.size()});

    // (--terminal and --agent windows open no folder: they have no project,
    // so git is refused there. An app that has already quit, as
    // --screenshot-and-exit does, runs nothing more.)
    bool single_panel = this->app->terminal_only || this->app->agent_only;
    bool is_project = single_panel || this->FramesUntil([&] {
      return this->app->windows.empty() || GetProjectRoot(this->Window()) == this->workspace.string();
    });
    if (!is_project) printf("project root: %s\n", GetProjectRoot(this->Window()).c_str());
    assert(is_project && "the app must work in the scratch workspace, never the checkout");
    if (!open.empty()) OpenFile(this->Window(), (this->workspace / open).string());
  }

  // Writes the user's redactor.toml (in the test's own HOME) for the next
  // TestApp to load, e.g. to turn on a feature or plugin that is off by default:
  // "agent_enabled = true" or "extensions_enabled = [\"sqlite\"]".
  static void UserConfig(const std::string &toml)
  {
    std::filesystem::path config = Paths::UserConfigFile();
    std::filesystem::create_directories(config.parent_path());
    std::ofstream(config, std::ios::binary) << toml << "\n";
  }

  RedactorWindow &Window(size_t index = 0)
  {
    assert(index < this->app->windows.size());
    return *this->app->windows[index];
  }

  SDL_WindowID WindowID(size_t index = 0) { return SDL_GetWindowID(this->Window(index).sdl_window); }

  // Runs `n` frames of the main loop; returns what the last one said.
  SDL_AppResult Frames(int n = 1)
  {
    SDL_AppResult result = SDL_APP_CONTINUE;
    for (int i = 0; i < n && result == SDL_APP_CONTINUE; i++) result = this->app->Iterate();
    return result;
  }

  // Runs frames until `done` or `max_frames` pass; whether `done` came true.
  template <typename Done>
  bool FramesUntil(Done done, int max_frames = 300)
  {
    for (int i = 0; i < max_frames; i++) {
      if (done()) return true;
      if (this->app->Iterate() != SDL_APP_CONTINUE) return done();
      SDL_Delay(1);
    }
    return done();
  }

  SDL_AppResult Send(SDL_Event event) { return this->app->HandleEvent(event); }

  // A key press and release, as SDL delivers them, then a frame.
  void Key(SDL_Keycode key, SDL_Keymod mod = SDL_KMOD_NONE)
  {
    for (bool down : {true, false}) {
      SDL_Event e{};
      e.type = down ? SDL_EVENT_KEY_DOWN : SDL_EVENT_KEY_UP;
      e.key.windowID = this->WindowID();
      e.key.key = key;
      e.key.scancode = SDL_GetScancodeFromKey(key, nullptr);
      e.key.mod = mod;
      e.key.down = down;
      this->Send(e);
    }
    this->Frames(1);
  }

  // Typed text, as one text-input event, then a frame.
  void Type(const std::string &text)
  {
    SDL_Event e{};
    e.type = SDL_EVENT_TEXT_INPUT;
    e.text.windowID = this->WindowID();
    e.text.text = text.c_str();
    this->Send(e);
    this->Frames(1);
  }

  // An IME composition update (preedit), as one text-editing event, then a
  // frame. An empty string ends the composition, as SDL delivers it.
  void Compose(const std::string &text)
  {
    SDL_Event e{};
    e.type = SDL_EVENT_TEXT_EDITING;
    e.edit.windowID = this->WindowID();
    e.edit.text = text.c_str();
    e.edit.start = 0;
    e.edit.length = (Sint32)text.size();
    this->Send(e);
    this->Frames(1);
  }

  // A left click at window coordinates (`clicks` 2 for a double click), then
  // a frame. The pointer moves there a frame before, as a real one would: what
  // it's over is worked out while drawing.
  void Click(float x, float y, int clicks = 1)
  {
    SDL_Event move{};
    move.type = SDL_EVENT_MOUSE_MOTION;
    move.motion.windowID = this->WindowID();
    move.motion.x = x;
    move.motion.y = y;
    this->Send(move);
    this->Frames(1);
    for (bool down : {true, false}) {
      SDL_Event e{};
      e.type = down ? SDL_EVENT_MOUSE_BUTTON_DOWN : SDL_EVENT_MOUSE_BUTTON_UP;
      e.button.windowID = this->WindowID();
      e.button.button = SDL_BUTTON_LEFT;
      e.button.down = down;
      e.button.clicks = (Uint8)clicks;
      e.button.x = x;
      e.button.y = y;
      this->Send(e);
    }
    this->Frames(1);
  }

  // Runs a registered command against the first window, as the palette does,
  // then `frames` frames (0 to see what the command itself did).
  bool Command(std::string_view id, int frames = 1)
  {
    CommandContext ctx(this->Window());
    bool ran = this->app->commands.Execute(id, ctx);
    this->Frames(frames);
    return ran;
  }

  Editor *ActiveEditor() { return this->Window().GetEditor(); }

  static std::string Text(const Editor &editor)
  {
    return editor.buffer.GetRange(editor.buffer.GetWholeRange());
  }

  static std::string ReadFile(const std::filesystem::path &path)
  {
    std::ifstream in(path, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(in), {});
  }

  // The last frame drawn, as RGBA pixels (free with SDL_DestroySurface).
  SDL_Surface *Screenshot(size_t index = 0)
  {
    SDL_Surface *shot = SDL_RenderReadPixels(this->Window(index).sdl_renderer, nullptr);
    assert(shot);
    SDL_Surface *rgba = SDL_ConvertSurface(shot, SDL_PIXELFORMAT_RGBA32);
    SDL_DestroySurface(shot);
    assert(rgba);
    return rgba;
  }

private:
  std::vector<std::string> argv_storage;
  std::vector<char *> argv;
};
