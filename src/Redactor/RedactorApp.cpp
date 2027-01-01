#include "TerminalTab.hpp"
#include "Redactor/RedactorApp.hpp"
#include "UI/Theme.hpp"
#include "Basics/EditorConfig.hpp"
#include "Basics/QueryParam.hpp"
#include "Services/GitService.hpp"
#include "Ext/Notify.hpp"
#include "Basics/Paths.hpp"
#include "Redactor/RedactorWindow.hpp"
#include "Redactor/AgentFeature.hpp"
#include "Doctor/Doctor.hpp"
#include "Ext/TreeSitterExtension.hpp"
#include "Ext/UmkaExtension.hpp"
#include "Ext/Extension.hpp"
#include "Ext/UmkaHostApi.hpp"
#include "Ext/SqliteHostApi.hpp"
#include "Redactor/Redactor_Views.hpp"
#include "Gfx/FontFallback.hpp"
#include "SDL3/SDL.h"
#include "SDL3_ttf/SDL_ttf.h"
#include <cstdlib>
#include <filesystem>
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
  std::string target_path;
  std::string connect_url;
  // Env opt-in too, so it can be set without touching the launch command.
  if (const char *e = SDL_getenv("REDACTOR_RENDER_ON_DEMAND")) {
    render_on_demand = (e[0] != '\0' && e[0] != '0');
  }
  if (const char *e = SDL_getenv("REDACTOR_EINK")) {
    if (e[0] != '\0' && e[0] != '0') { eink = true; render_on_demand = true; }
  }
  for (UZ i = 1; i < args.size(); i++) {
    std::string_view a = args[i];
    if (a == "--embed") {
      embed = true;
    } else if (a == "--eink") {
      eink = true;
      render_on_demand = true;
    } else if (a == "--render-on-demand") {
      render_on_demand = true;
    } else if (a.rfind("--render-on-demand=", 0) == 0) {
      // Optional settle window in ms, e.g. --render-on-demand=400
      render_on_demand = true;
      int ms = SDL_atoi(std::string(a.substr(sizeof("--render-on-demand=") - 1)).c_str());
      if (ms > 0) render_settle_ms = (Uint64)ms;
    } else if (a == "--terminal") {
      terminal_only = true;
    } else if (a == "--desktop") {
      desktop_mode = true;
    } else if (a == "--agent") {
      agent_only = true;
    } else if (a == "--sqlite") {
      sqlite_mode = true;
      if (i + 1 < args.size() && args[i + 1][0] != '-' && !FS::IsDir(args[i + 1])) {
        sqlite_db_path = args[++i];
      }
    } else if (a.rfind("--sqlite=", 0) == 0) {
      sqlite_mode = true;
      sqlite_db_path = std::string(a.substr(9));
    } else if (a == "--smoke-test") {
      smoke_test_frames_remaining = 30;
    } else if (a.rfind("--smoke-test=", 0) == 0) {
      smoke_test_frames_remaining = std::atoi(std::string(a.substr(13)).c_str());
    } else if (a == "--connect" && i + 1 < args.size()) {
      connect_url = args[++i];
    } else if (a.rfind("--connect=", 0) == 0) {
      connect_url = std::string(a.substr(10));
    } else if (a == "--screenshot-and-exit" && i + 1 < args.size()) {
      screenshot_path = args[++i];
    } else if (a.rfind("--screenshot-and-exit=", 0) == 0) {
      screenshot_path = std::string(a.substr(22));
    } else if (a == "--command" && i + 1 < args.size()) {
      startup_commands.emplace_back(args[++i]);
    } else if (a.rfind("--command=", 0) == 0) {
      startup_commands.emplace_back(a.substr(10));
    } else if (!a.empty() && a[0] != '-') {
      target_path = a;
    }
  }

  // SDL initialization
  SDL_SetAppMetadata("Redactor", "1.0", "com.redactor.redactor");
  // SDL prefers X11 on a Wayland compositor without fifo-v1, and XWayland is
  // blurry on a scaled display. A desktop window asks for Wayland: it doesn't
  // need what X11 adds (placing windows). SDL_VIDEO_DRIVER still decides.
  const char *wayland = SDL_getenv("WAYLAND_DISPLAY");
  if (this->desktop_mode && wayland && *wayland && !SDL_GetHint(SDL_HINT_VIDEO_DRIVER)) {
    SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "wayland,x11");
  }
  AssertSDL(SDL_Init(SDL_INIT_VIDEO), "Couldn't initialize SDL");
  AssertSDL(TTF_Init(), "Couldn't initialize SDL_ttf");

  // Load config: the shipped defaults, then the user's settings over them.
  auto config_result = Config::Load(Paths::DefaultConfigFile());
  if (std::holds_alternative<Config::Error>(config_result)) {
    Doctor::LogWarning("Error loading config: %s. Using default config.",
                       std::get<Config::Error>(config_result).c_str());
    this->config_defaults = Config{};
  } else {
    this->config_defaults = std::move(std::get<Config>(config_result));
  }
  this->config = this->config_defaults;
  std::string user_config = Paths::UserConfigFile();
  std::error_code exists_ec;
  if (!user_config.empty() && std::filesystem::exists(user_config, exists_ec)) {
    if (std::optional<Config::Error> error = Config::LoadOver(this->config, user_config)) {
      Doctor::LogWarning("Error loading config: %s. Using the defaults.", error->c_str());
      this->config = this->config_defaults;
    }
  }
  // A value out of range keeps the rest of the file: it's moved into range,
  // with a warning in the log and, once the window is up, a toast.
  for (const Config::Error &problem : this->config.ClampToValid()) {
    Doctor::LogWarning("Config: %s", problem.c_str());
    this->config_warnings.push_back("redactor.toml: " + problem);
  }
  // E-ink display profile: force the paper (light) theme, snap scrolling and no
  // blinking cursor. Applied over the loaded config so it wins, but only for this
  // run — nothing is written back to the user's config file.
  if (this->eink) {
    this->config.theme = "light";
    this->config.terminal_cursor_blink = false;
  }
  // Set unconditionally so each app construction leaves the global in a known
  // state (off unless this app asked for e-ink).
  SetReduceMotion(this->eink);
  this->config.SetTheme(this->config.theme);

  Doctor::LogInfo("Resources: %s", Paths::ResourceRoot().empty() ? "(working directory)" : Paths::ResourceRoot().c_str());

  // Enable doctor contexts
  for (const auto &context : this->config.enabled_contexts) {
    Doctor::EnableContext(context);
  }

  // E-ink: remap syntax to grayscale by darkness, not hue. On a 16-level panel
  // the light theme's syntax colors collapse to similar grays; this spaces the
  // token classes across the ink range — comments lightest (recede), code
  // identifiers and keywords darkest (prominent), strings/numbers/punctuation as
  // distinct mids — so tokens stay distinguishable without color.
  if (this->eink) {
    static const std::pair<const char *, Rgba> kEinkSyntax[] = {
      {"editor.text", 0x242424FF},
      {"editor.scope.keyword", 0x161616FF},
      {"editor.scope.operator", 0x161616FF},
      {"editor.scope.tag", 0x161616FF},
      {"editor.scope.type", 0x2A2A2AFF},
      {"editor.scope.namespace", 0x2A2A2AFF},
      {"editor.scope.enum", 0x2A2A2AFF},
      {"editor.scope.function", 0x333333FF},
      {"editor.scope.macro", 0x333333FF},
      {"editor.scope.variable", 0x242424FF},
      {"editor.scope.parameter", 0x242424FF},
      {"editor.scope.property", 0x242424FF},
      {"editor.scope.attribute", 0x404040FF},
      {"editor.scope.constant", 0x404040FF},
      {"editor.scope.number", 0x404040FF},
      {"editor.scope.string", 0x565656FF},
      {"editor.scope.string.escape", 0x3A3A3AFF},
      {"editor.scope.text.literal", 0x565656FF},
      {"editor.scope.punctuation.delimiter", 0x6E6E6EFF},
      {"editor.scope.punctuation.bracket", 0x6E6E6EFF},
      {"editor.scope.punctuation.special", 0x565656FF},
      {"editor.scope.comment", 0x8C8C8CFF},
      {"editor.scope.text.title", 0x101010FF},
      {"editor.scope.text.strong", 0x1A1A1AFF},
      {"editor.scope.text.emphasis", 0x2A2A2AFF},
      {"editor.scope.text.uri", 0x565656FF},
      {"editor.scope.text.reference", 0x565656FF},
      {"editor.scope.tag.error", 0x555555FF},
    };
    for (const auto &[scope, gray] : kEinkSyntax) this->config.colorscheme[scope] = gray;
  }

  // Initialize highlight scopes
  this->hl = HighlightScopes(this->config.GetHighlightScopes());

  // E-ink: a second axis beyond darkness so token classes separate even where
  // their grays are close. Structure in bold (keywords, operators, types, tags),
  // prose set apart in italic (comments, doc emphasis, strings). The renderer
  // picks the matching code face; see TxtDrawSeg / the font.code.* variants.
  if (this->eink) {
    for (const char *s : {"editor.scope.keyword", "editor.scope.operator", "editor.scope.tag",
                          "editor.scope.type", "editor.scope.namespace", "editor.scope.enum",
                          "editor.scope.text.title", "editor.scope.text.strong"})
      this->hl.SetStyle(s, /*bold*/ true, /*italic*/ false);
    for (const char *s : {"editor.scope.comment", "editor.scope.string", "editor.scope.text.literal",
                          "editor.scope.text.emphasis"})
      this->hl.SetStyle(s, /*bold*/ false, /*italic*/ true);
  }

  // Initialize LSP service
  this->lsp_service = Box<LspService>::Make(LspLaunches(this->config.lsp));
  this->lsp_service->format_on_save = this->config.editor.format_on_save;
  // What a save from the user does to the text first: the settings, with the
  // file's .editorconfig over them, read when the file is saved so a change
  // in either takes effect at once.
  Editor::save_options_for = [this](const Editor &editor) {
    Editor::SaveOptions options;
    options.trim_trailing_whitespace = this->config.editor.trim_trailing_whitespace;
    options.insert_final_newline = this->config.editor.insert_final_newline;
    if (editor.file_target.is_file && FS::IsBackendLocal()) {
      EditorConfigProps props = EditorConfigFor(editor.file_target.filename);
      if (props.trim_trailing_whitespace) options.trim_trailing_whitespace = *props.trim_trailing_whitespace;
      if (props.insert_final_newline) options.insert_final_newline = *props.insert_final_newline;
      if (props.end_of_line) {
        options.line_ending = *props.end_of_line == "crlf" ? DocLineEndings::CRLF
                            : *props.end_of_line == "cr" ? DocLineEndings::CR : DocLineEndings::LF;
      }
    }
    return options;
  };
  // Every new editor starts with the editor settings: word wrap, auto-closing
  // pairs, whitespace marks and indent guides. (Settings changes reach the
  // editors already open; this reaches the ones opened after.)
  Editor::apply_default_settings = [this](Editor &editor) {
    editor.word_wrap = this->config.editor.word_wrap;
    editor.auto_close_pairs = this->config.editor.auto_close_pairs;
    editor.show_whitespace = this->config.editor.show_whitespace;
    editor.show_indent_guides = this->config.editor.indent_guides;
    editor.spellcheck = this->config.editor.spellcheck;
    editor.sticky_scroll = this->config.editor.sticky_scroll;
    editor.show_breadcrumbs = this->config.editor.breadcrumbs;
    editor.large_file_threshold = this->config.editor.large_file_threshold;
  };
  // The breadcrumbs' path starts at the project folder of a window showing
  // the file (the first window's otherwise).
  Editor::project_root_for = [this](const Editor &editor) -> std::string {
    std::string first;
    for (auto &window : this->windows) {
      std::string root = GetProjectRoot(*window);
      if (first.empty()) first = root;
      if (editor.file_target.filename.starts_with(root)) return root;
    }
    return first;
  };
  // Spellcheck: the user's words (next to redactor.toml) now; the system
  // dictionary only once an editor asks (SpellChecker::LoadLazily).
  if (std::string dictionary = Paths::UserStateFile("dictionary.txt"); !dictionary.empty()) {
    this->spellchecker.SetUserDictionary(dictionary);
  }
  Editor::spell_checker = &this->spellchecker;
  // A file's indentation and line endings: what .editorconfig says, over
  // what was detected in the text.
  Editor::doc_info_override = [this](std::string_view path, DocInfo &info) {
    if (!FS::IsBackendLocal()) return;
    EditorConfigProps props = EditorConfigFor(std::filesystem::path(std::string(path)));
    if (props.indent_tabs) info.indent_style = *props.indent_tabs ? DocIndentStyle::TABS : DocIndentStyle::SPACES;
    int columns = props.tab_width ? *props.tab_width : this->config.editor.tab_size;
    if (props.indent_size) info.indent_size = *props.indent_size == 0 ? columns : *props.indent_size;
    if (info.indent_style == DocIndentStyle::SPACES && info.indent_size == 0) info.indent_size = columns;
    if (props.end_of_line) {
      info.line_ending = *props.end_of_line == "crlf" ? DocLineEndings::CRLF
                       : *props.end_of_line == "cr" ? DocLineEndings::CR : DocLineEndings::LF;
    }
  };
  // Edits servers make when running a command (a code action's).
  this->lsp_service->apply_edit = [this](const LspWorkspaceEdit &edit) {
    bool applied = this->editor_controller.ApplyWorkspaceEdit(edit);
    this->FilesChanged();
    return applied;
  };

  // Plugins' notifyInfo/Warning/Error, and language servers exiting, show as
  // toasts in the window with the keyboard focus (else the first).
  auto toast_window = [this]() -> RedactorWindow * {
    if (this->windows.empty()) return nullptr;
    RedactorWindow *target = this->windows[0].get();
    SDL_Window *focused = SDL_GetKeyboardFocus();
    for (auto &win : this->windows) {
      if (win->sdl_window == focused) target = win.get();
    }
    return target;
  };
  ExtNotify::GetHook() = [toast_window](ExtNotify::Level level, const std::string &title, const std::string &message) {
    RedactorWindow *target = toast_window();
    if (!target) return;
    Toast::Level toast_level = level == ExtNotify::Level::FAILED ? Toast::Level::FAILED
                               : level == ExtNotify::Level::WARN ? Toast::Level::WARN : Toast::Level::INFO;
    target->ShowToast(title.empty() ? message : message.empty() ? title : title + ": " + message, toast_level);
  };
  this->lsp_service->on_notice = [toast_window](const std::string &text, bool failed) {
    if (RedactorWindow *target = toast_window()) {
      target->ShowToast(text, failed ? Toast::Level::FAILED : Toast::Level::WARN);
    }
  };

  // Register built-in language extensions
  RegisterTreeSitterExtensions(this->ext_registry);
  this->ext_registry.Register({".um"},
      Box<UmkaExtension>::Make());

  // Set extension registry on editor controller
  this->editor_controller.SetExtensionRegistry(this->ext_registry);

  // Load extensions
  this->ext_host.get_active_editor = [](RedactorWindow *w) { return w ? w->GetEditor() : nullptr; };
  this->ext_host.field_has_keys = [](RedactorWindow *w) { return w && (w->TextFieldHasKeys() || w->TerminalHasKeys()); };
  this->ext_host.show_plugin_modal = [](RedactorWindow *w, DeclarativeWidget widget,
      WeakRef<UmkaRunner> runner, std::string on_result_fn) {
    if (!w) return;
    w->plugin_modal.open = true;
    w->plugin_modal.ui_state.Clear();
    w->plugin_modal.widget = std::move(widget);
    w->plugin_modal.dispatch_result = [w, runner, on_result_fn](const std::string &id, const std::string &value) {
      w->app->ext_host.DispatchPluginModalResult(w, runner, on_result_fn, id, value);
    };
  };
  this->ext_host.show_lua_plugin_modal = [](RedactorWindow *w, DeclarativeWidget widget,
      WeakRef<LuaRunner> runner, std::string on_result_fn) {
    if (!w) return;
    w->plugin_modal.open = true;
    w->plugin_modal.ui_state.Clear();
    w->plugin_modal.widget = std::move(widget);
    w->plugin_modal.dispatch_result = [w, runner, on_result_fn](const std::string &id, const std::string &value) {
      w->app->ext_host.DispatchLuaPluginModalResult(w, runner, on_result_fn, id, value);
    };
  };
  this->ext_host.show_wasm_plugin_modal = [](RedactorWindow *w, DeclarativeWidget widget,
      std::string plugin, std::string on_result_fn) {
    if (!w) return;
    w->plugin_modal.open = true;
    w->plugin_modal.ui_state.Clear();
    w->plugin_modal.widget = std::move(widget);
    w->plugin_modal.dispatch_result = [w, plugin, on_result_fn](const std::string &id, const std::string &value) {
      w->app->ext_host.DispatchWasmModalResult(w, plugin, on_result_fn, id, value);
    };
  };
  this->ext_host.show_plugin_quick_pick = [](RedactorWindow *w, std::vector<ScriptHost::QuickPickItem> items,
      std::string placeholder, WeakRef<UmkaRunner> runner, std::string on_result_fn) {
    if (!w) return;
    if (w->plugin_quick_pick.open && w->plugin_quick_pick.on_select) {
      w->plugin_quick_pick.on_select(nullptr);
    }
    w->plugin_quick_pick.open = true;
    w->plugin_quick_pick.selected = 0;
    w->plugin_quick_pick.item_count = (IZ)items.size();
    w->plugin_quick_pick.execute = false;
    w->plugin_quick_pick.hovered = false;
    w->plugin_quick_pick.search.buf.clear();
    w->plugin_quick_pick.search.cursor = 0;
    w->plugin_quick_pick.search.sel_start = (size_t)-1;
    w->plugin_quick_pick.search.focused = true;  // typing filters the list
    w->plugin_quick_pick.placeholder = std::move(placeholder);
    w->plugin_quick_pick.items.clear();
    w->plugin_quick_pick.items.reserve(items.size());
    for (auto &item : items) {
      w->plugin_quick_pick.items.push_back({std::move(item.id), std::move(item.label), std::move(item.description)});
    }
    w->plugin_quick_pick.on_select = [w, runner, on_result_fn](const RedactorWindow::PluginQuickPickItem *item) {
      ScriptHost::QuickPickItem host_item;
      if (item) {
        host_item = {item->id, item->label, item->description};
      }
      w->app->ext_host.DispatchPluginQuickPickResult(w, runner, on_result_fn, item ? &host_item : nullptr);
    };
  };
  this->ext_host.show_lua_plugin_quick_pick = [](RedactorWindow *w, std::vector<ScriptHost::QuickPickItem> items,
      std::string placeholder, WeakRef<LuaRunner> runner, std::string on_result_fn) {
    if (!w) return;
    if (w->plugin_quick_pick.open && w->plugin_quick_pick.on_select) {
      w->plugin_quick_pick.on_select(nullptr);
    }
    w->plugin_quick_pick.open = true;
    w->plugin_quick_pick.selected = 0;
    w->plugin_quick_pick.item_count = (IZ)items.size();
    w->plugin_quick_pick.execute = false;
    w->plugin_quick_pick.hovered = false;
    w->plugin_quick_pick.search.buf.clear();
    w->plugin_quick_pick.search.cursor = 0;
    w->plugin_quick_pick.search.sel_start = (size_t)-1;
    w->plugin_quick_pick.search.focused = true;  // typing filters the list
    w->plugin_quick_pick.placeholder = std::move(placeholder);
    w->plugin_quick_pick.items.clear();
    w->plugin_quick_pick.items.reserve(items.size());
    for (auto &item : items) {
      w->plugin_quick_pick.items.push_back({std::move(item.id), std::move(item.label), std::move(item.description)});
    }
    w->plugin_quick_pick.on_select = [w, runner, on_result_fn](const RedactorWindow::PluginQuickPickItem *item) {
      ScriptHost::QuickPickItem host_item;
      if (item) {
        host_item = {item->id, item->label, item->description};
      }
      w->app->ext_host.DispatchLuaPluginQuickPickResult(w, runner, on_result_fn, item ? &host_item : nullptr);
    };
  };
  this->ext_host.close_plugin_modal = [](RedactorWindow *w) {
    if (w) w->plugin_modal.open = false;
  };
  this->ext_host.open_file_fn = [](RedactorWindow *w, std::string path) {
    if (w) TryOpenFile(*w, path);
  };
  this->ext_host.new_buffer_fn = [](RedactorWindow *w, std::string content) {
    if (w) TryOpenNewBuffer(*w, content);
  };
  this->ext_host.open_table_fn = [](RedactorWindow *w, std::string title, std::string csv) -> bool {
    if (!w || !w->app) return false;
    auto editor = Box<Editor>::Make(*w->app->lsp_service, w->app->hl, w->res.pack, w->app->ext_registry, title, csv);
    editor->read_only = true;
    editor->ShowAsTable(w->res.pack);
    w->app->editor_controller.LoadTableSettings(*editor);
    editor->Focus();
    w->app->editor_controller.editors.push_back(std::move(editor));
    EnsureEditorInTabs(*w, (int)w->app->editor_controller.editors.size() - 1);
    return true;
  };
  this->ext_host.get_zoom_fn = [](RedactorWindow *w, std::string target) -> double {
    return w ? (double)w->GetTargetZoom(target) : 1.0;
  };
  this->ext_host.set_zoom_fn = [](RedactorWindow *w, std::string target, double factor) -> bool {
    return w ? w->SetTargetZoom(target, (F32)factor) : false;
  };
  this->ext_host.get_project_root_fn = [](RedactorWindow *w) -> std::string {
    return w ? GetProjectRoot(*w) : "";
  };
  this->ext_host.get_open_files_fn = [](RedactorWindow *w) -> std::vector<std::string> {
    std::vector<std::string> files;
    if (w && w->app) {
      for (const auto &ed : w->app->editor_controller.editors) {
        if (ed && ed->file_target.is_file && !ed->file_target.filename.empty()) {
          files.push_back(ed->file_target.filename);
        }
      }
    }
    return files;
  };
  this->ext_host.find_files_fn = [](RedactorWindow *w, std::string pattern) -> std::vector<std::string> {
    std::vector<std::string> results;
    if (!w) return results;
    std::string root = GetProjectRoot(*w);
    if (root.empty()) return results;
    std::error_code ec;
    for (auto it = std::filesystem::recursive_directory_iterator(root, std::filesystem::directory_options::skip_permission_denied, ec);
         it != std::filesystem::recursive_directory_iterator(); it.increment(ec)) {
      if (ec) break;
      if (it->is_directory(ec)) {
        std::string name = it->path().filename().string();
        if (name == ".git" || name == "node_modules" || name == "build" || name == ".build" || name == "target" || name == ".cache") {
          it.disable_recursion_pending();
        }
        continue;
      }
      if (!it->is_regular_file(ec)) continue;
      std::string rel = std::filesystem::relative(it->path(), root, ec).generic_string();
      if (pattern.empty() || rel.find(pattern) != std::string::npos) {
        results.push_back(rel);
        if (results.size() >= 500) break;
      }
    }
    return results;
  };
  this->ext_host.get_window_width_fn = [](RedactorWindow *w) -> int {
    if (!w || !w->sdl_window) return 0;
    int ww = 0, wh = 0;
    SDL_GetWindowSize(w->sdl_window, &ww, &wh);
    return ww;
  };
  this->ext_host.get_window_height_fn = [](RedactorWindow *w) -> int {
    if (!w || !w->sdl_window) return 0;
    int ww = 0, wh = 0;
    SDL_GetWindowSize(w->sdl_window, &ww, &wh);
    return wh;
  };
  this->ext_host.is_window_focused_fn = [](RedactorWindow *w) -> bool {
    if (!w || !w->sdl_window) return false;
    return SDL_GetKeyboardFocus() == w->sdl_window;
  };
  ScriptHost::SetOpenDiffFn([](RedactorWindow *w, std::string title, std::string patch) {
    if (w) OpenDiffFromText(*w, patch, title);
  });
  ScriptHost::SetModalTextAccessors(
    [](RedactorWindow *w, const std::string &id) -> std::string {
      return w ? w->plugin_modal.ui_state.GetText(id) : "";
    },
    [](RedactorWindow *w, const std::string &id, const std::string &text) -> bool {
      if (!w) return false;
      w->plugin_modal.ui_state.SetText(id, text);
      return true;
    }
  );
  ScriptHost::SetDiagnosticsChangedFn([this](const std::string &file_path) {
    if (file_path.empty()) {
      for (auto &ed : this->editor_controller.editors) {
        if (ed) ed->ClearPluginDiagnostics();
      }
    } else {
      for (auto &ed : this->editor_controller.editors) {
        if (ed && ed->file_target.is_file && ed->IsFile(file_path)) {
          ed->SetPluginDiagnostics(ScriptHost::GetDiagnostics(file_path));
        }
      }
    }
  });
  ScriptHost::SetDecorationsChangedFn([this](const std::string &file_path) {
    if (file_path.empty()) {
      for (auto &ed : this->editor_controller.editors) {
        if (ed) ed->ClearPluginDecorations();
      }
    } else {
      for (auto &ed : this->editor_controller.editors) {
        if (ed && ed->file_target.is_file && ed->IsFile(file_path)) {
          ed->SetPluginDecorations(ScriptHost::GetDecorations(file_path));
        }
      }
    }
  });
  // Register built-in commands, then the extensions' (a plugin's command can
  // take a built-in's id over)
  RegisterBuiltinCommands(*this);
  for (const std::string &name : this->config.extensions_enabled) this->ext_host.enabled_overrides[name] = true;
  for (const std::string &name : this->config.extensions_disabled) this->ext_host.enabled_overrides[name] = false;
  this->ext_host.LoadDirectoryWithRegistry(Paths::Resource("extensions"), &this->commands);

  extern void WireClaudeBridge(RedactorApp &app);
  WireClaudeBridge(*this);
  extern void WireGithubHost(RedactorApp &app);
  WireGithubHost(*this);
  extern void WireGitHost(RedactorApp &app);
  WireGitHost(*this);
  // Until a window has a project: UpdateClaudeBridge then advertises the
  // active window's project root instead.
  if (this->config.claude_bridge) {
    this->claude_bridge.Start(Paths::ResourceRoot().empty() ? "." : Paths::ResourceRoot());
  }

#ifndef REDACTOR_WEB
  // New/close/move-to-window commands. The web build has one canvas, so a second
  // window can't exist, and closing the only window would leave a dead page.
  extern void RegisterWindowCommands(RedactorApp &app);
  RegisterWindowCommands(*this);
#endif

  // Before the window exists: it starts its first terminal as it's created, and
  // that happens before the folder is opened, so the shell's directory comes from
  // here. A relative path resolves against the launcher's cwd (the binary folder
  // for a desktop entry), so make it absolute first.
  if (!target_path.empty()) {
    std::error_code ec;
    std::filesystem::path dir = std::filesystem::absolute(target_path, ec).lexically_normal();
    if (!std::filesystem::is_directory(dir, ec)) dir = dir.parent_path();
    this->terminal_dir = dir.string();
    // (Normalizing "." leaves a trailing separator.)
    while (this->terminal_dir.size() > 1 && this->terminal_dir.back() == '/') this->terminal_dir.pop_back();
  }
  if (this->agent_only) {
    std::error_code ec;
    std::filesystem::path dir = std::filesystem::absolute(target_path.empty() ? "." : target_path, ec).lexically_normal();
    this->agent_dir = dir.string();
    // ACP wants an absolute path without a trailing separator.
    while (this->agent_dir.size() > 1 && (this->agent_dir.back() == '/' || this->agent_dir.back() == '\\')) this->agent_dir.pop_back();
  }

  // Create the initial window
  RedactorWindow *first_window = this->CreateWindow("redactor", 1280, 720);
  first_window->screenshot_and_exit_path = screenshot_path;
  for (const std::string &warning : this->config_warnings) first_window->ShowToast(warning, Toast::Level::WARN);
  if (this->embed) {
    first_window->minimap.show = false;
    // Embeds are small (the landing page hero is ~470 CSS px tall); a smaller
    // code font lets a whole short file fit without scrolling.
    first_window->font_scale = 0.75f;
  }
  
  if (!connect_url.empty()) {
    this->ConnectRemote(connect_url);
  }

  if (this->desktop_mode) {
    SDL_SetWindowTitle(first_window->sdl_window, "Redactor Desktop");
    SDL_SetWindowFullscreen(first_window->sdl_window, true);
    first_window->layout.show_sidebar = false;
    OpenTerminalTab(*first_window);
  }

  if (this->terminal_only) {
    SDL_SetWindowTitle(first_window->sdl_window, "Redactor Terminal");
    first_window->layout.show_term = true;
    first_window->GetActiveTerminal()->is_focused = true;
  } else if (this->agent_only) {
    SDL_SetWindowTitle(first_window->sdl_window, "Redactor Agent");
    StartAgent(*first_window);
    first_window->ActiveAgentView().prompt_input.focused = true;
  } else if (this->sqlite_mode) {
    std::string db_to_open = this->sqlite_db_path;
    if (!db_to_open.empty() && FS::IsDir(db_to_open)) {
      if (target_path.empty()) {
        target_path = db_to_open;
      }
      db_to_open.clear();
    }
    if (db_to_open.empty() && !target_path.empty() && !FS::IsDir(target_path)) {
      db_to_open = target_path;
    }
    if (!target_path.empty() && FS::IsDir(target_path)) {
      first_window->open_file_que.Send({(U8*)target_path.data(), target_path.size()});
    } else {
      this->session_storage.Init(".");
    }

    OpenSqliteDatabase(*first_window, db_to_open);
  } else if (this->desktop_mode && !target_path.empty() && FS::IsDir(target_path)) {
    // Where the shells start, not a project to open: that reads the whole tree
    // before the first frame, and this is usually the home folder.
    this->session_storage.Init(this->terminal_dir);
  } else if (!target_path.empty()) {
    first_window->open_file_que.Send({(U8*)target_path.data(), target_path.size()});
  } else {
    this->session_storage.Init(".");
  }
}

#if defined(REDACTOR_WEB)
// Where the web build shows a server's folder (see ConnectRemote).
static constexpr const char *kWebRemoteMount = "/remote";
#endif

bool RedactorApp::ConnectRemote(const std::string &url)
{
  std::string u = url;
  // Parse ws://host:port/?token=... or http://... or host:port
  bool secure = false;
  if (u.rfind("ws://", 0) == 0) {
    u = u.substr(5);
  } else if (u.rfind("wss://", 0) == 0) {
    u = u.substr(6);
    secure = true;
  } else if (u.rfind("http://", 0) == 0) {
    u = u.substr(7);
  } else if (u.rfind("https://", 0) == 0) {
    u = u.substr(8);
    secure = true;
  }

  std::string host_port = u;
  std::string token;
  auto qpos = u.find('?');
  if (qpos != std::string::npos) {
    host_port = u.substr(0, qpos);
    if (auto t = QueryParam(u, "token")) token = std::string(*t);
  }

  // Remove trailing slashes from host_port
  while (!host_port.empty() && host_port.back() == '/') {
    host_port.pop_back();
  }

  std::string host = "127.0.0.1";
  int port = secure ? 443 : 8080;
  auto cpos = host_port.rfind(':');
  if (cpos != std::string::npos) {
    host = host_port.substr(0, cpos);
    port = std::atoi(host_port.substr(cpos + 1).c_str());
  } else if (!host_port.empty()) {
    host = host_port;
  }

  Doctor::LogInfo("Connecting to remote server: %s:%d (token: %s)", host.c_str(), port, token.empty() ? "(none)" : "provided");

  this->remote_client = Box<RemoteClient>::Make();
  this->remote_vfs = Box<RemoteVfs>::Make(this->remote_client.get());
#if defined(REDACTOR_WEB)
  // The browser has no folder of its own to keep apart from the served one,
  // and the file tree's paths are absolute: the served folder is mounted on
  // an empty directory, which becomes the working directory, so "." and the
  // absolute paths made from it both mean the served folder.
  {
    std::error_code ec;
    std::filesystem::create_directories(kWebRemoteMount, ec);
    std::filesystem::current_path(kWebRemoteMount, ec);
    this->remote_vfs->SetMount(kWebRemoteMount);
  }
#endif

  // Both come on the socket's thread: queued for the main thread.
  this->remote_client->on_term_output = [this](const std::string &session_id, const std::string &bytes) {
    this->PostRemoteTermOutput(session_id, bytes);
  };
  this->remote_client->on_term_exit = [this](const std::string &session_id, int exit_code) {
    this->PostRemoteTermExit(session_id, exit_code);
  };

  // Connect only starts the connection. What was read before it is up (the
  // file tree, git status) came back empty, so read it again once it is, and
  // after every reconnect. On the socket's thread, or this one.
  this->remote_client->on_state_change = [this](RemoteConnectionState state) {
    if (state != RemoteConnectionState::Connected) return;
    this->main_inbox.Post([this] {
      this->FilesChanged();
      for (auto &window : this->windows) window->MoveIdleTerminalsToRemote();
    });
  };

  bool ok = this->remote_client->Connect(host, port, token, secure);
  if (ok) {
    FS::SetBackend(this->remote_vfs.get());
    GitService::SetRemoteClient(this->remote_client.get());
    if (this->lsp_service) this->lsp_service->SetRemoteClient(this->remote_client.get());
    this->dap.SetRemoteClient(this->remote_client.get());
    this->FilesChanged();
  } else {
    Doctor::LogWarning("Failed to connect to remote server at %s:%d", host.c_str(), port);
  }
  return ok;
}

// Main thread: the terminals of every window attached to `session_id`.
static void ForRemoteTerminals(RedactorApp &app, const std::string &session_id,
                               const std::function<void(TerminalUI &)> &fn)
{
  for (auto &win : app.windows) {
    for (Box<TerminalUI> *term : win->AllTerminals()) {
      if (*term && (*term)->remote_session_id == session_id) fn(**term);
    }
  }
}

void RedactorApp::PostRemoteTermOutput(const std::string &session_id, const std::string &bytes)
{
  this->main_inbox.Post([this, session_id, bytes] {
    ForRemoteTerminals(*this, session_id, [&](TerminalUI &term) { term.OnRemoteOutput(bytes); });
  });
}

void RedactorApp::PostRemoteTermExit(const std::string &session_id, int exit_code)
{
  this->main_inbox.Post([this, session_id, exit_code] {
    ForRemoteTerminals(*this, session_id, [&](TerminalUI &term) { term.OnRemoteExit(exit_code); });
  });
}

RedactorApp::~RedactorApp()
{
  if (SqliteHostApi::consent == &this->ext_host.consent) SqliteHostApi::consent = nullptr;
  // What's still waiting would run against what's being torn down; posts
  // from threads that haven't stopped yet go nowhere from here on.
  this->main_inbox.Close();
  // The LSP bridges' threads, which call through the remote client: stopped
  // while it's still connected, so they can close their server sessions.
  if (this->lsp_service) this->lsp_service->SetRemoteClient(nullptr);
  // Then the connection, so a call a job-pool task is waiting on fails now
  // instead of at its timeout (and later ones fail at once).
  if (this->remote_client) this->remote_client->Disconnect();
  // Then the pool's workers: a task still running (a git poll, a PR fetch)
  // may be inside RemoteClient::Call or reading through the remote FS
  // backend, and both are freed below, while the member's own destructor
  // would join only after this body. Queued tasks are dropped, never started.
  // (The inbox they may Post to is the first member: it outlives them anyway.)
  this->job_pool.Stop();
  Editor::save_options_for = nullptr;  // they hold this app
  Editor::doc_info_override = nullptr;
  Editor::apply_default_settings = nullptr;
  Editor::spell_checker = nullptr;
  Editor::project_root_for = nullptr;
  this->dap.SetRemoteClient(nullptr);
  GitService::SetRemoteClient(nullptr);
  FS::ResetBackend();
  this->remote_vfs = Box<RemoteVfs>();
  this->remote_client = Box<RemoteClient>();

  // Editors hold references to window ResourcePacks and LspService.
  // Destroy them first while those are still alive.
  this->editor_controller.editors.clear();

  // Now destroy windows (frees ResourcePacks, renderers, etc.), each taken out
  // of the list first: a window's destructor looks through app->windows, and
  // clear() would leave the ones it already freed in there.
  while (!this->windows.empty()) {
    Box<RedactorWindow> closing = std::move(this->windows.back());
    this->windows.pop_back();
  }

  // Clean up LSP service (safe — no editors reference it anymore)
  this->lsp_service = Box<LspService>();
  // And the debugger's adapter, before SDL_Quit: its process and I/O thread
  // are SDL objects, and once SDL_Quit has invalidated them, waiting for and
  // freeing them silently does nothing (they leaked).
  this->dap.StopDebugging();

  // Quit SDL subsystems
  TTF_Quit();
  SDL_Quit();
}

RedactorWindow* RedactorApp::CreateWindow(const char* title, int w, int h)
{
  auto window = Box<RedactorWindow>::Make(this, title, w, h);
  RedactorWindow *ptr = window.get();
  this->windows.push_back(std::move(window));
  // A new window must paint its first frames (render-on-demand); no-op otherwise.
  this->RequestFrame();
  return ptr;
}

auto RedactorApp::FontFamilies() -> const std::vector<FontFamily> *
{
  FontCatalog &catalog = this->font_catalog;
  if (catalog.state == FontCatalog::State::NOT_SCANNED) {
    catalog.state = FontCatalog::State::SCANNING;
    this->job_pool.Enqueue(
      [&catalog] { catalog.scanned = ScanFontFamilies(SystemFontDirs()); },
      [&catalog] {
        catalog.families = std::move(catalog.scanned);
        catalog.state = FontCatalog::State::SCANNED;
      });
  }
  return catalog.state == FontCatalog::State::SCANNED ? &catalog.families : nullptr;
}

void RedactorApp::ApplyFonts()
{
  for (auto &window : this->windows) {
    window->ApplyFonts();
  }
  // Widths measured in the old fonts. They're kept by font pointer, and a
  // new font can be opened where an old one was.
  for (auto &editor : this->editor_controller.editors) {
    editor->max_line_width_cache.valid = false;
    for (BufferLine &line : editor->buffer.lines) line.width = -1;
  }
}

void RedactorApp::ApplyTerminalColors()
{
  auto colors = this->config.GetTermColorscheme();
  if (!std::holds_alternative<TermColorscheme>(colors)) return;
  for (auto &window : this->windows) {
    for (Box<TerminalUI> *term : window->AllTerminals()) (*term)->colorscheme = std::get<TermColorscheme>(colors);
  }
}

void RedactorApp::SaveConfig()
{
  std::string path = Paths::UserConfigFile();
  if (path.empty()) {
    Doctor::LogWarning("Settings not saved: no home folder for the config file.");
    return;
  }
  if (!this->config.Save(path, this->config_defaults)) {
    Doctor::LogWarning("Couldn't save settings to %s", path.c_str());
  }
}

auto RedactorApp::UserConfigForEditing() -> std::string
{
  std::string path = Paths::UserConfigFile();
  if (path.empty()) return Paths::DefaultConfigFile();
  std::error_code ec;
  if (!std::filesystem::exists(path, ec)) this->SaveConfig();
  return path;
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

void RedactorApp::DrainEditorEvents()
{
  // Index loops: handling an event can open a tab or window.
  for (size_t e = 0; e < this->editor_controller.editors.size(); e++) {
    Editor *editor = this->editor_controller.editors[e].get();
    if (editor->events.empty()) continue;
    std::vector<EditorEvent> events = std::move(editor->events);
    editor->events.clear();

    // The window that acts on it: the focused one showing this editor as its
    // active tab, else any window with it active. An editor that is no
    // window's active tab (a background tab) has its window requests dropped.
    RedactorWindow *target = nullptr;
    for (auto &win : this->windows) {
      if (win->GetEditor() != editor) continue;
      if (!target || SDL_GetKeyboardFocus() == win->sdl_window) target = win.get();
    }

    for (auto &event : events) {
      if (event.kind == EditorEvent::Kind::CreatedFile) {
        this->FilesChanged(); // every window's file tree
      } else if (event.kind == EditorEvent::Kind::Saved) {
        AgentNoteSave(*this, event.path, std::move(event.saved));
      } else if (target) {
        target->HandleEditorEvent(event);
      }
    }
  }
}

void RedactorApp::CheckFilesOnDisk(Uint64 now)
{
  if (!this->disk_check_due && now - this->last_disk_check_time < DISK_CHECK_INTERVAL_MS) return;
  this->disk_check_due = false;
  this->last_disk_check_time = now;
  for (auto &editor : this->editor_controller.editors) {
    editor->CheckDisk();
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
