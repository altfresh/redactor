#include "Redactor/RedactorApp.hpp"
#include "Basics/Paths.hpp"
#include "Redactor/RedactorWindow.hpp"
#include "Doctor/Doctor.hpp"
#include "Ext/TreeSitterExtension.hpp"
#include "Ext/UmkaExtension.hpp"
#include "Ext/Extension.hpp"
#include "Redactor/SqliteView.hpp"
#include "SDL3/SDL.h"
#include "SDL3_ttf/SDL_ttf.h"
#include <cstdlib>
#include <string>
#include <string_view>

// Forward declaration
void RegisterBuiltinCommands(RedactorApp &app);

namespace RedactorApp_ns {
  void AssertSDL(bool test, const char *message)
  {
    if (!test) {
      SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "SDL Error", message, nullptr);
      SDL_Log("SDL Error: %s", message);
      SDL_Log("SDL_GetError: %s", SDL_GetError());
      exit(1);
    }
  }
}
using RedactorApp_ns::AssertSDL;

RedactorApp::RedactorApp(std::span<char*> args)
{
  // --screenshot-and-exit <path> (or =<path>): render the first frame, save it as
  // a BMP and quit; used by the visual-regression workflow.
  std::string screenshot_path;
  for (UZ i = 0; i < args.size(); i++) {
    std::string_view a = args[i];
    if (a == "--smoke-test") {
      smoke_test_frames_remaining = 30;
    } else if (a.rfind("--smoke-test=", 0) == 0) {
      smoke_test_frames_remaining = std::atoi(std::string(a.substr(13)).c_str());
    } else if (a == "--screenshot-and-exit" && i + 1 < args.size()) {
      screenshot_path = args[++i];
    } else if (a.rfind("--screenshot-and-exit=", 0) == 0) {
      screenshot_path = std::string(a.substr(22));
    }
  }

  // SDL initialization
  SDL_SetAppMetadata("Redactor", "1.0", "com.redactor.redactor");
  AssertSDL(SDL_Init(SDL_INIT_VIDEO), "Couldn't initialize SDL");
  AssertSDL(TTF_Init(), "Couldn't initialize SDL_ttf");

  // Load config
  auto config_result = Config::Load(Paths::ConfigFile());
  if (std::holds_alternative<Config::Error>(config_result)) {
    Doctor::LogWarning("Error loading config: %s. Using default config.",
                       std::get<Config::Error>(config_result).c_str());
    this->config = Config{};
  } else {
    this->config = std::move(std::get<Config>(config_result));
  }

  Doctor::LogInfo("Resources: %s", Paths::ResourceRoot().empty() ? "(working directory)" : Paths::ResourceRoot().c_str());

  // Enable doctor contexts
  for (const auto &context : this->config.enabled_contexts) {
    Doctor::EnableContext(context);
  }

  // Initialize highlight scopes
  this->hl = HighlightScopes(this->config.GetHighlightScopes());

  // Initialize LSP service
  this->lsp_service = new LspService({
    {"clangd",
      {{".c", "c"}, {".cpp", "cpp"}, {".h", "cpp"}, {".hpp", "cpp"}, {".cxx", "cpp"}, {".cc", "cpp"}},
      {"clangd"}},
    {"vtsls",
      {{".ts", "typescript"}, {".tsx", "typescriptreact"}, {".js", "javascript"}, {".jsx", "javascriptreact"}},
  #ifdef _WIN32
      {"cmd", "/C", "vtsls", "--stdio"}},
  #else
      {"vtsls", "--stdio"}},
  #endif
  });

  // Register built-in language extensions
  this->ext_registry.Register({".cpp", ".c", ".h", ".hpp", ".cxx", ".cc"},
      std::make_unique<TreeSitterExtension>(TreeSitter::Language::CPP));
  this->ext_registry.Register({".ts", ".js", ".tsx", ".jsx", ".mts", ".mjs"},
      std::make_unique<TreeSitterExtension>(TreeSitter::Language::JSTS));
  this->ext_registry.Register({".html", ".htm"},
      std::make_unique<TreeSitterExtension>(TreeSitter::Language::HTML));
  this->ext_registry.Register({".py", ".pyw", ".pyi"},
      std::make_unique<TreeSitterExtension>(TreeSitter::Language::PYTHON));
  this->ext_registry.Register({".php", ".phtml", ".php3", ".php4", ".php5", ".php7", ".php8", ".phps"},
      std::make_unique<TreeSitterExtension>(TreeSitter::Language::PHP));
  this->ext_registry.Register({".sql"},
      std::make_unique<TreeSitterExtension>(TreeSitter::Language::SQL));
  this->ext_registry.Register({".json", ".jsonc"},
      std::make_unique<TreeSitterExtension>(TreeSitter::Language::JSON));
  this->ext_registry.Register({".toml"},
      std::make_unique<TreeSitterExtension>(TreeSitter::Language::TOML));
  this->ext_registry.Register({".astro"},
      std::make_unique<TreeSitterExtension>(TreeSitter::Language::ASTRO));
  this->ext_registry.Register({".css"},
      std::make_unique<TreeSitterExtension>(TreeSitter::Language::CSS));
  this->ext_registry.Register({".scss"},
      std::make_unique<TreeSitterExtension>(TreeSitter::Language::SCSS));
  this->ext_registry.Register({".um"},
      std::make_unique<UmkaExtension>());
  this->ext_registry.Register({".md", ".markdown"},
      std::make_unique<TreeSitterExtension>(TreeSitter::Language::MARKDOWN, true));

  // Set extension registry on editor controller
  this->editor_controller.SetExtensionRegistry(this->ext_registry);

  // Load extensions
  this->ext_host.get_active_editor = [](RedactorWindow *w) { return w ? w->GetEditor() : nullptr; };
  this->ext_host.show_plugin_modal = [](RedactorWindow *w, DeclarativeWidget widget,
      std::weak_ptr<UmkaRunner> runner, std::string on_result_fn) {
    if (!w) return;
    w->plugin_modal.open = true;
    w->plugin_modal.widget = std::move(widget);
    w->plugin_modal.dispatch_result = [w, runner, on_result_fn](const std::string &id, const std::string &value) {
      w->app->ext_host.DispatchPluginModalResult(w, runner, on_result_fn, id, value);
    };
  };
  this->ext_host.close_plugin_modal = [](RedactorWindow *w) {
    if (w) w->plugin_modal.open = false;
  };
  this->ext_host.LoadDirectoryWithRegistry(Paths::Resource("extensions"), &this->commands);

  // Register built-in commands
  RegisterBuiltinCommands(*this);

#ifndef REDACTOR_WEB
  // New/close/move-to-window commands. The web build has one canvas, so a second
  // window can't exist, and closing the only window would leave a dead page.
  extern void RegisterWindowCommands(RedactorApp &app);
  RegisterWindowCommands(*this);
#endif

  // Create the initial window
  RedactorWindow *first_window = this->CreateWindow("redactor", 1280, 720);
  first_window->screenshot_and_exit_path = screenshot_path;
}

RedactorApp::~RedactorApp()
{
  // Editors hold references to window ResourcePacks and LspService.
  // Destroy them first while those are still alive.
  this->editor_controller.editors.clear();

  // Now destroy windows (frees ResourcePacks, renderers, etc.)
  this->windows.clear();

  // Clean up LSP service (safe — no editors reference it anymore)
  delete this->lsp_service;

  // Quit SDL subsystems
  TTF_Quit();
  SDL_Quit();
}

RedactorWindow* RedactorApp::CreateWindow(const char* title, int w, int h)
{
  auto window = std::make_unique<RedactorWindow>(this, title, w, h);
  RedactorWindow *ptr = window.get();
  this->windows.push_back(std::move(window));
  return ptr;
}

void RedactorApp::CloseWindow(SDL_WindowID window_id)
{
  auto it = std::remove_if(this->windows.begin(), this->windows.end(),
    [window_id](const auto &win) {
      return SDL_GetWindowID(win->sdl_window) == window_id;
    });
  this->windows.erase(it, this->windows.end());

  if (this->windows.empty()) {
    this->quit = true;
  }
}

RedactorWindow* RedactorApp::GetWindowByID(SDL_WindowID window_id)
{
  for (auto &win : this->windows) {
    if (SDL_GetWindowID(win->sdl_window) == window_id) {
      return win.get();
    }
  }
  return nullptr;
}

RedactorWindow* RedactorApp::FindWindowAtGlobal(float gx, float gy)
{
  for (auto &win : this->windows) {
    int wx, wy, ww, wh;
    SDL_GetWindowPosition(win->sdl_window, &wx, &wy);
    SDL_GetWindowSize(win->sdl_window, &ww, &wh);
    if (gx >= wx && gx < wx + ww && gy >= wy && gy < wy + wh) {
      return win.get();
    }
  }
  return nullptr;
}
