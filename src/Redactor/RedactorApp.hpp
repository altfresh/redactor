#pragma once

#include "Acp/AcpClient.hpp"
#include "Basics/AsyncJobPool.hpp"
#include "Basics/Box.hpp"
#include "Basics/MainInbox.hpp"
#include "Basics/Types.hpp"
#include "DAP/DapService.hpp"
#include "Ext/Extension.hpp"
#include "Ext/ExtensionRegistry.hpp"
#include "Services/LspService.hpp"
#include "Redactor/AutoSave.hpp"
#include "Redactor/ClaudeBridge.hpp"
#include "Services/CommandRegistry.hpp"
#include "Redactor/Config.hpp"
#include "Redactor/SessionStorage.hpp"
#include "Redactor/CrashRecovery.hpp"
#include "Redactor/EditorController.hpp"
#include "Redactor/LlmService.hpp"
#include "Services/RemoteClient.hpp"
#include "Redactor/RemoteVfs.hpp"
#include "Ext/HighlightScopes.hpp"
#include "Gfx/SystemFonts.hpp"
#include "TextEngine/SpellChecker.hpp"
#include "SDL3/SDL_events.h"
#include "SDL3/SDL_init.h"
#include "SDL3/SDL_video.h"
#include <functional>
#include <span>
#include <string>
#include <vector>

struct RedactorWindow;

// RedactorApp::open_url and pick_save_path as the app has them (Print.cpp).
bool SystemOpenUrl(const std::string &url);
void SystemPickSavePath(RedactorWindow &window, std::string suggested_name,
                        std::function<void(std::string path)> done);

// The fonts installed, for choosing the UI and code fonts: scanned on a
// worker the first time they're asked for (RedactorApp::FontFamilies).
struct FontCatalog
{
  enum class State { NOT_SCANNED, SCANNING, SCANNED };
  State state = State::NOT_SCANNED;
  std::vector<FontFamily> families;
  std::vector<FontFamily> scanned; // the worker's, until handed over on the main thread
};

// Global application state shared across all windows
struct RedactorApp
{
  // Where background work hands its results to the main thread: drained
  // once a frame at the top of Iterate, before any window's Frame, so no
  // window is "current" then (editor_controller still has the last frame's
  // ResourcePack): a task that needs a window looks it up itself. Closed
  // first thing in ~RedactorApp, so nothing posted runs once teardown has
  // begun. First member: it's destroyed last, after the job pool's workers
  // and the remote client's socket thread, which may still Post to it.
  // No wake hook: SDL's callback loop iterates every vsync, it never sleeps.
  MainInbox main_inbox;

  // Shared services and resources
  // The shipped settings (Paths::DefaultConfigFile) with the user's own
  // (Paths::UserConfigFile) over them.
  Config config;
  // The shipped settings alone: SaveConfig writes what differs from them.
  Config config_defaults;
  // What Config::ClampToValid changed in the loaded settings, shown as
  // toasts when the first window opens.
  std::vector<std::string> config_warnings;
  ExtHost ext_host;
  ExtensionRegistry ext_registry;
  CommandRegistry commands;
  EditorController editor_controller;
  Box<LspService> lsp_service;
  // Before job_pool: a scan still running when the app closes writes to it
  // until the pool's workers are joined.
  FontCatalog font_catalog;
  // Before job_pool too: its retriever indexes the workspace on a worker
  // (RedactorWindow::IndexWorkspaceForAi). Its answers come back through
  // main_inbox, declared before it so it outlives the service's worker.
  LlmService llm_service{main_inbox};
  AsyncJobPool job_pool{main_inbox};
  ClaudeBridge claude_bridge{&main_inbox};  // its messages are handled at main_inbox's Drain
  // The agent last chosen (AgentChoice::name): new sessions start with it.
  // The sessions themselves live on each window (agent_views).
  std::string agent_choice;
  // Config picks (model, mode, effort) by "agent/option id": a new session of that agent starts with them.
  std::map<std::string, std::string> agent_option_prefs;
  DapService dap;
  HighlightScopes hl;
  // What editors spellcheck against (Editor::spell_checker): the system
  // dictionary, read once an editor first needs it, and the user's own.
  SpellChecker spellchecker;
  CrashRecovery crash_recovery;
  Sessions::SessionStorage session_storage;

  // Window management
  std::vector<Box<RedactorWindow>> windows;
  bool quit = false;

  // Set by "--smoke-test[=N]" (used by the CI GUI smoke test, which needs
  // the app to render a handful of frames under Xvfb and then exit cleanly
  // on its own rather than hang waiting for a real user to close a window).
  // -1 means disabled; counts down to 0 in SDL_AppIterate, then quits.
  int smoke_test_frames_remaining = -1;

  // Set by "--embed": show only the text editor, without the title bar,
  // sidebar, tabs, status bar or minimap. Used by the web build to embed a
  // single live file in a page (see misc/shell_web.html).
  bool embed = false;

  // Set by "--terminal [dir]": the window is only the terminal, its tab bar
  // doubling as the title bar. Shells start in `terminal_dir` (else the
  // working directory), and the window closes with its last shell.
  bool terminal_only = false;
  std::string terminal_dir;

  // Set by "--desktop [dir]": a fullscreen window without a title bar that
  // starts on a shell in a pane, to be split into more shells and files. For
  // running as the home screen on top of a window manager.
  bool desktop_mode = false;
  std::vector<std::string> startup_commands;

  // Set by "--agent [dir]": the window is only the agent panel, its tab bar
  // doubling as the title bar. Every agent runs in `agent_dir` (else the
  // working directory), and the window closes with its last agent tab.
  bool agent_only = false;
  std::string agent_dir;

  // Set by "--sqlite [path]": the window launches in SQLite database explorer
  // mode, connected to `sqlite_db_path` if given (else discovering in the working
  // directory) and opens a new query tab.
  bool sqlite_mode = false;
  std::string sqlite_db_path;

  // Opens a URL in the system's app (a browser for a page). Tests replace it.
  std::function<bool(const std::string &url)> open_url = SystemOpenUrl;
  // Asks where to save a file, suggesting `suggested_name`: `done` gets the
  // path on the main thread, or "" when cancelled. Tests replace it.
  std::function<void(RedactorWindow &, std::string suggested_name, std::function<void(std::string path)> done)>
    pick_save_path = SystemPickSavePath;

  // Remote editing support
  // Remote terminal output and exits. RemoteClient reports them on its
  // socket's thread; these post them to main_inbox, which hands them to the
  // terminals with that session id on the main thread. Any thread.
  void PostRemoteTermOutput(const std::string &session_id, const std::string &bytes);
  void PostRemoteTermExit(const std::string &session_id, int exit_code);
  Box<RemoteClient> remote_client;
  Box<RemoteVfs> remote_vfs;
  bool ConnectRemote(const std::string &url);

  // Crash-recovery snapshots (global)
  Uint64 last_autosave_time = 0;
  // Files written without being asked: the `autosave` setting
  AutoSaver autosaver;

  // Plugin hot-reload polling (global) — see ExtHost::PollForChanges
  Uint64 last_plugin_poll_time = 0;

  // Bumped by FilesChanged(); a window whose file tree was read at an older
  // one re-reads it at its next frame.
  U64 files_generation = 0;

  // --- Render-on-demand (e-ink / low-power), opt-in via --render-on-demand ---
  // Off by default (the loop presents every vsync tick, as always). When on,
  // Iterate presents a frame only after input, during animation, or while async
  // work is pending; when nothing is happening it sleeps and presents nothing,
  // so an e-ink panel holds its last image at zero refresh. See RequestFrame().
  bool render_on_demand = false;
  // --eink: a display profile for electronic paper. Implies render_on_demand and,
  // at startup, forces the light (paper) theme, reduce-motion (snap scrolling)
  // and no blinking terminal cursor. See ApplyEinkProfile in the constructor.
  bool eink = false;
  // Keep drawing for this long after the last wake, so interaction-driven async
  // (completions, hover, diagnostics for the edit just made) and layout settle.
  Uint64 render_settle_ms = 750;
  // While idle in render-on-demand, sleep this long between polls (also the
  // upper bound on input-to-draw latency). 16 ms ≈ the old 60 Hz poll cadence.
  Uint64 render_idle_poll_ms = 16;
  // Draw while SDL_GetTicks() < this. Bumped by RequestFrame().
  Uint64 render_wake_until = 0;
  // Count of ticks that actually drew (presented). Lets tests and profiling see
  // render-on-demand quiescing; monotonic, wraps are not a concern.
  U64 frames_drawn = 0;
  // Wake the renderer now and extend the settle window. Cheap; call it from any
  // code path that changes something visible (input, async results, a11y).
  void RequestFrame();
  // Should this tick draw? True when not in render-on-demand, inside the settle
  // window, or any window is animating (smooth scroll, a visible toast).
  bool WantsFrameNow(Uint64 now);

  // Constructor
  RedactorApp(std::span<char*> args);
  ~RedactorApp();

  // The main loop, shared by Boot's SDL callbacks and the tests that drive a
  // real app (RedactorApp_Loop.cpp).
  // Routes an event to the window it's for.
  auto HandleEvent(SDL_Event &event) -> SDL_AppResult;
  // One frame: reloads changed plugins, looks at open files on disk, carries
  // out the editors' requests, draws every window, then drops the closed
  // ones. SDL_APP_SUCCESS once quit was asked for or no window is left.
  auto Iterate() -> SDL_AppResult;

  // Window management methods
  RedactorWindow* CreateWindow(const char* title, int w, int h);
  void CloseWindow(SDL_WindowID window_id);
  RedactorWindow* GetWindowByID(SDL_WindowID window_id);
  // The window the user works in: the last one to gain keyboard focus that
  // is still open (it stays the one while the user is in another program,
  // e.g. a terminal running Claude Code), else the first. Null with none.
  RedactorWindow* ActiveWindow();
  SDL_WindowID last_focused_window = 0;
  // Once a frame, after every window's Frame: the active window's selection
  // to the connected Claude Code (ClaudeBridge dedups repeats).
  void UpdateClaudeBridge();
  // Once a frame, before the windows' Frames so they act on what came in:
  // the services the whole app shares (debugger, language servers, plugin
  // panel clicks, table settings). Each window's Frame pumps only its own.
  void PumpServices();
  RedactorWindow* FindWindowAtGlobal(float global_x, float global_y);

  // The installed fonts; null while they're being scanned (the first call
  // starts that).
  auto FontFamilies() -> const std::vector<FontFamily> *;
  // After config.font_ui or font_code changed: opens them in every window.
  void ApplyFonts();
  // After the theme, terminal_theme or [colors] changed: every terminal's
  // colours from them.
  void ApplyTerminalColors();
  // Files or folders were made, moved or removed on disk: every window's file
  // tree re-reads its folder, once, at its next frame.
  void FilesChanged() { this->files_generation++; this->RequestFrame(); }
  // Carries out what the editors queued (EditorEvent), once per frame.
  void DrainEditorEvents();

  // Open files written by something else (an agent, a terminal, git): every
  // editor looks at its file (Editor::CheckDisk) once a second, and at the
  // next frame after disk_check_due is set (window focus, the file watcher).
  // The watcher alone isn't enough: it sees names change, not contents, and
  // only in the file tree's folders.
  static constexpr Uint64 DISK_CHECK_INTERVAL_MS = 1000;
  bool disk_check_due = false;
  Uint64 last_disk_check_time = 0;
  void CheckFilesOnDisk(Uint64 now);
  // Writes the settings changed from the defaults to the user's config file.
  void SaveConfig();
  // The user's config file for editing by hand; made if it isn't there yet.
  auto UserConfigForEditing() -> std::string;
};
