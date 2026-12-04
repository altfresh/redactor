#pragma once
#include <string>
#include <vector>
#include <string_view>
#include <optional>
#include <map>
#include <unordered_map>
#include <unordered_set>
#include <functional>
#include <filesystem>
#include "Basics/RefCnt.hpp"
#include "Capability.hpp"
#include "WasmRunner.hpp"
#include "GithubHost.hpp"
#include "GitHost.hpp"
#include "TaskHost.hpp"
#include "UI/DeclarativeUi.hpp"
#include "LuaRunner.hpp"
#include "LuaHostApi.hpp"
#include "UmkaHostApi.hpp"
#if REDACTOR_QUICKJS
#include "QuickJsRunner.hpp"
#endif

struct UmkaRunner;
struct LuaRunner;

// A sidebar view a plugin adds: `[[panels]]` in its manifest. The plugin's
// `render` function builds the view with ui.um's widget builders and hands
// the root to panel.um's setRoot; clicks come back to `onPanelEvent`.
struct PluginPanel
{
  std::string id;
  std::string title;
  std::string render_fn;
  std::string icon; // activity bar icon, "img.icons." + icon; empty = generic
};
struct DeclarativeWidget;

struct PluginCommand
{
  std::string id;
  std::string title;
  std::string category = "Plugin";
  std::string shortcut = "";
  std::string script_entry = "";
};

struct PluginConfigItem
{
  std::string name;
  std::string title;
  std::string type = "string"; // "string", "boolean", "integer", "number"
  std::string default_value;
  std::string description;
};

struct PluginManifest
{
  std::string name;
  std::string version = "1.0.0";
  std::string description = "";
  std::string author = "";
  std::string main_script = "";
  bool enabled = true;
  // What the plugin asks to be allowed beyond editing text (`permissions = [...]`), parsed
  // once. Names the host doesn't know are dropped with a warning. Git, GitHub, tasks and
  // SQLite also need the user's consent at first use (see ConsentGate).
  CapabilitySet capabilities;
  std::vector<PluginCommand> commands;
  std::vector<PluginPanel> panels;
  std::vector<PluginConfigItem> configuration;
};

struct Ext
{
  std::string name;
  std::string path;
  bool is_enabled = true;
  PluginManifest manifest;
  std::filesystem::file_time_type last_modified;
  // The script didn't come up at the last load or reload: the plugin is listed as disabled.
  bool load_failed = false;
  // ActivatePlugin ran for it. A plugin that is off at load is only listed: its
  // script first runs when it is turned on (SetPluginEnabled).
  bool started = false;
};

struct CommandRegistry;
struct RedactorWindow;
struct Editor;

struct ExtHost
{
  std::vector<Ext> extensions;
  std::unordered_map<std::string, std::function<bool()>> script_bindings;
#if REDACTOR_QUICKJS
  // The live QuickJS runner of each JavaScript plugin, by plugin name. Kept
  // here so the runner outlives the load call; a reload replaces it.
  std::unordered_map<std::string, RefCnt<QuickJsRunner>> js_runners;
#endif
  WasmRunner wasm_runner;
  // The user's answers to "plugin X wants to use <capability>", for the capabilities that ask
  // (tasks and SQLite use this one; Git and GitHub keep their own queues of waiting requests).
  ConsentGate consent;
  // What github.um reaches (see GithubHost.hpp); the app fills in its hooks.
  GithubHost github;
  // What git.um reaches (see GitHost.hpp); the app fills in its hooks.
  GitHost git;
  // What tasks.um reaches (see TaskHost.hpp); the app fills in its hooks.
  TaskHost tasks;

  // Resolves the active editor for a command invocation, so plugin
  // commands' editor.* host API calls (see ScriptHost) see the right
  // buffer. Set by RedactorApp at startup — left null in contexts (e.g.
  // unit tests) that never construct a real RedactorWindow, in which
  // case editor.* calls just see no active buffer. Not called directly
  // from Extension.cpp so this file — which unit_tests does link —
  // doesn't need RedactorWindow's full (SDL-heavy, test-target-excluded)
  // definition.
  std::function<Editor*(RedactorWindow*)> get_active_editor;
  // Whether a text field (find box, REPL, picker...) or the terminal has the
  // window's keys: then a plugin command's shortcut leaves the key to it
  // instead of acting on the editor behind. Set by RedactorApp; null (unit
  // tests): never.
  std::function<bool(RedactorWindow*)> field_has_keys;

  // Actually shows a widget tree as a modal dialog on a window — set by
  // RedactorApp at startup, invoked by ScriptHost's ui::showModal
  // (via ScriptHost::SetActiveWindow) when a plugin command calls it.
  // Left null in contexts without a real window (e.g. unit tests), in
  // which case ui::showModal just reports it couldn't show anything.
  std::function<void(RedactorWindow*, DeclarativeWidget, WeakRef<UmkaRunner>, std::string)> show_plugin_modal;
  std::function<void(RedactorWindow*, DeclarativeWidget, WeakRef<LuaRunner>, std::string)> show_lua_plugin_modal;
  // A WASM plugin's modal: its result goes to the plugin's export named by the string.
  std::function<void(RedactorWindow*, DeclarativeWidget, std::string, std::string)> show_wasm_plugin_modal;
  std::function<void(RedactorWindow*, std::vector<ScriptHost::QuickPickItem>, std::string, WeakRef<UmkaRunner>, std::string)> show_plugin_quick_pick;
  std::function<void(RedactorWindow*, std::vector<ScriptHost::QuickPickItem>, std::string, WeakRef<LuaRunner>, std::string)> show_lua_plugin_quick_pick;
  std::function<void(RedactorWindow*)> close_plugin_modal;
  std::function<void(RedactorWindow*, std::string)> open_file_fn;
  std::function<void(RedactorWindow*, std::string)> new_buffer_fn;
  std::function<bool(RedactorWindow*, std::string, std::string)> open_table_fn;
  std::function<double(RedactorWindow*, std::string)> get_zoom_fn;
  std::function<bool(RedactorWindow*, std::string, double)> set_zoom_fn;
  std::function<std::string(RedactorWindow*)> get_project_root_fn;
  std::function<std::vector<std::string>(RedactorWindow*)> get_open_files_fn;
  std::function<std::vector<std::string>(RedactorWindow*, std::string)> find_files_fn;
  std::function<int(RedactorWindow*)> get_window_width_fn;
  std::function<int(RedactorWindow*)> get_window_height_fn;
  std::function<bool(RedactorWindow*)> is_window_focused_fn;

  ExtHost();
  void Destroy();
  void LoadDirectory(std::string_view path);
  void LoadDirectoryWithRegistry(std::string_view path, CommandRegistry *reg);
  void PollForChanges();
  bool ExecuteCommand(const std::string &command_id);
  void RegisterScriptFunction(const std::string &command_id, std::function<bool()> fn);

  // Calls `on_result_fn(id, value)` on `runner` with editor.*/ui.* host
  // context set up as if this were a normal command invocation on
  // `window` — used when a plugin modal's button is clicked, which
  // happens on a later frame, well outside the original ExecuteCommand
  // call that opened it. No-op (logs and returns) if the runner is gone
  // (e.g. the plugin was hot-reloaded or its window closed while the
  // modal was open) or the named function isn't found.
  void DispatchPluginModalResult(RedactorWindow *window, WeakRef<UmkaRunner> runner,
      const std::string &on_result_fn, const std::string &id, const std::string &value);

  void DispatchLuaPluginModalResult(RedactorWindow *window, WeakRef<LuaRunner> runner,
      const std::string &on_result_fn, const std::string &id, const std::string &value);

  // The WASM counterpart: calls the plugin's export `on_result_fn(id, value)`, found by plugin name.
  void DispatchWasmModalResult(RedactorWindow *window, const std::string &plugin,
      const std::string &on_result_fn, const std::string &id, const std::string &value);

  void DispatchPluginQuickPickResult(RedactorWindow *window, WeakRef<UmkaRunner> runner,
      const std::string &on_result_fn, const ScriptHost::QuickPickItem *item);

  void DispatchLuaPluginQuickPickResult(RedactorWindow *window, WeakRef<LuaRunner> runner,
      const std::string &on_result_fn, const ScriptHost::QuickPickItem *item);

  // A plugin was reloaded: the host answers its old script asked for are dropped
  // (github, git and tasks). Call it on every reload, for every language.
  void ReloadHosts(const std::string &plugin);
  // A reload of `ext` succeeded: reloads its hosts, and a plugin whose first load failed
  // is enabled and gets its commands.
  void ReloadSucceeded(Ext &ext);
  // Registers the commands of a plugin in the app's command registry.
  void RegisterCommands(const PluginManifest &manifest, CommandRegistry *reg);
  // The registry LoadDirectoryWithRegistry was given, for plugins that load later.
  CommandRegistry *command_registry = nullptr;
  // A window is closing: the host answers waiting for it are dropped.
  void ForgetWindow(void *window);
  // The user's answer to a ConsentGate prompt: what waited for it goes ahead or is refused.
  void AnswerConsent(const std::string &plugin, Capability cap, bool granted);

  // Delivers the GitHub answers waiting for `window` to the plugins that asked,
  // as calls to their `onGithubResult`. Once per frame, main thread.
  void PumpGithub(RedactorWindow *window);

  // Delivers the Git answers waiting for `window` to the plugins that asked,
  // as calls to their `onGitResult`. Once per frame, main thread.
  void PumpGit(RedactorWindow *window);
  // Delivers the task answers waiting for `window` to the plugins that asked,
  // as calls to their `onTaskResult` (and Lua callbacks). Once per frame, main thread.
  void PumpTasks(RedactorWindow *window);
  void DispatchDocumentEvent(ScriptHost::DocumentEventKind kind, const std::string &path);
  // Runs a plugin callback with the context a command has on `window` (its active editor,
  // hooks and runner), and clears it after. Used by the delivery of plugin answers.
  void CallUmkaOnWindow(RedactorWindow *window, const RefCnt<UmkaRunner> &runner, const std::function<void()> &call);
  void CallLuaOnWindow(RedactorWindow *window, const RefCnt<LuaRunner> &runner, const std::function<void()> &call);

  // Binds what the host functions see for one call into a plugin: `window`,
  // its active editor and this host's hooks there (nothing for a null
  // window), with no runner and no widgets yet. Whatever was bound before
  // comes back when the scope ends, so a call made from inside another (a
  // modal's result handled while a command still runs) leaves the outer
  // call's window, editor, runner and widget handles as they were.
  class CallScope
  {
  public:
    CallScope(ExtHost &host, RedactorWindow *window);
    ~CallScope();
    CallScope(const CallScope &) = delete;
    CallScope &operator=(const CallScope &) = delete;

  private:
    ScriptHost::CallState umka;
    LuaHostApi::CallState lua;
  };

  // Plugin sidebar panels, keyed "<plugin>/<panel id>". A panel is re-rendered
  // when it has never been rendered, when its plugin was reloaded, and after
  // each click on it; RenderShownPanel does that once per frame per window,
  // main thread.
  struct PanelState
  {
    PluginPanel decl;
    std::string plugin;
    // Strong: a plugin with panels but no commands has no other holder.
    RefCnt<UmkaRunner> runner;
    // The same for a plugin written in Lua: exactly one of the two is set.
    RefCnt<LuaRunner> lua_runner;
    // A WASM plugin's panel: rendered through wasm_runner, by plugin name.
    bool wasm = false;
    DeclarativeWidget root;
    DeclarativeUiState ui_state;
    bool has_root = false;
    bool needs_render = true;
  };
  std::map<std::string, PanelState> panels;
  // Every panel is drawn again the next time it is on screen: for what a panel
  // can show that no event of its own announces, such as the project folder.
  void InvalidatePanels() { for (auto &[key, state] : panels) state.needs_render = true; }
  uint64_t seen_document_events = 0; // see ScriptHost::DocumentEventCount
  bool HandlePanelInputEvent(const std::string &panel_key, SDL_Event &event);
  bool HasPanelFocus(const std::string &panel_key) const;
  std::string GetPanelInputText(const std::string &panel_key, const std::string &input_id) const;
  void SetPanelInputText(const std::string &panel_key, const std::string &input_id, const std::string &text);
  // A GitHub answer for `plugin` arrived: its panels show data that has just
  // changed, so they are rendered again on their next frame.
  static void MarkPanelsStale(std::map<std::string, PanelState> &panels, const std::string &plugin);
  // The panel each window showed last frame ("" for none): a panel is rendered
  // again each time it comes on screen, since the folder may have changed.
  std::unordered_map<const RedactorWindow *, std::string> shown_panel;
  // The active editor's file when the shown panel last rendered: a panel may show it.
  std::unordered_map<const RedactorWindow *, std::string> shown_file;
  // WASM plugins already logged as lacking on_panel_event (logged once each).
  std::unordered_set<std::string> wasm_without_panel_events;
  // `shown` is the panel on screen in `window`, or "" for none.
  // PumpPanelEvents then RenderShownPanel, for a host with one window.
  void PumpPanels(RedactorWindow *window, const std::string &shown);
  // Hands the panel clicks queued since the last call (from any window) to
  // their plugins, run with `window`'s context, and marks panels stale after
  // document events. Once per frame for the whole app.
  void PumpPanelEvents(RedactorWindow *window);
  // Renders `shown`, the panel on screen in `window`, if it needs it. Once
  // per frame per window.
  void RenderShownPanel(RedactorWindow *window, const std::string &shown);
  void RegisterPanels(const PluginManifest &manifest, const RefCnt<UmkaRunner> &runner);
  void RegisterPanels(const PluginManifest &manifest, const RefCnt<LuaRunner> &runner);
  // How a plugin came up: NO_RUNTIME for one without a script in a language there is a
  // runtime for (nothing to run), FAILED when its script didn't come up.
  enum class Activation { NO_RUNTIME, FAILED, ACTIVE };
  // The one way a plugin's script comes up, at load (`reload` false) and at each reload,
  // in every language: through its runtime's row (Extension.cpp), the script is started
  // and its runner and panels registered, then its config defaults are set and its
  // commands bound. A plugin that comes up for the first time gets its commands in the
  // registry. A failed load leaves `ext` disabled and marked load_failed; a failed reload
  // leaves the version that was running as it was.
  Activation ActivatePlugin(Ext &ext, bool reload);
  // The runtime a plugin's main script runs in ("WASM", "Umka", "Lua", "JavaScript"),
  // or "" for none.
  static std::string_view PluginRuntimeName(const PluginManifest &manifest);

  bool IsPluginEnabled(const std::string &plugin_name) const;
  // The user's choice for a plugin, over its manifest's `enabled`. Set before
  // LoadDirectory (from extensions_enabled / extensions_disabled in the config).
  std::unordered_map<std::string, bool> enabled_overrides;
  // Turns a plugin on or off. Turning on one that hasn't run yet starts its
  // script and registers its commands. Returns whether it is on afterwards
  // (false for one whose script fails to load, or an unknown name).
  bool SetPluginEnabled(const std::string &plugin_name, bool enabled);

  static std::optional<PluginManifest> ParseManifest(const std::string &toml_content);
};

