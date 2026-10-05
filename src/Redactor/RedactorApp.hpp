#pragma once

#include "Acp/AcpClient.hpp"
#include "Basics/AsyncJobPool.hpp"
#include "Basics/Box.hpp"
#include "Basics/Types.hpp"
#include "DAP/DapService.hpp"
#include "Ext/Extension.hpp"
#include "Ext/ExtensionRegistry.hpp"
#include "LSP/LspService.hpp"
#include "Redactor/ClaudeBridge.hpp"
#include "Redactor/CommandRegistry.hpp"
#include "Redactor/Config.hpp"
#include "Redactor/CrashRecovery.hpp"
#include "Redactor/EditorController.hpp"
#include "Redactor/LlmService.hpp"
#include "Ext/HighlightScopes.hpp"
#include "SDL3/SDL_video.h"
#include <memory>
#include <span>
#include <vector>

struct RedactorWindow;

// Global application state shared across all windows
struct RedactorApp
{
  // Shared services and resources
  Config config;
  ExtHost ext_host;
  ExtensionRegistry ext_registry;
  CommandRegistry commands;
  EditorController editor_controller;
  LspService *lsp_service = nullptr;
  AsyncJobPool job_pool;
  ClaudeBridge claude_bridge;
  // The coding agent in the Agent panel; started when the panel first opens.
  Box<AcpClient> agent;
  std::string agent_choice; // AgentChoice::name of the agent running (or to run)
  LlmService llm_service;
  DapService dap;
  HighlightScopes hl;
  CrashRecovery crash_recovery;

  // Window management
  std::vector<std::unique_ptr<RedactorWindow>> windows;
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

  // Autosave tracking (global)
  Uint64 last_autosave_time = 0;

  // Plugin hot-reload polling (global) — see ExtHost::PollForChanges
  Uint64 last_plugin_poll_time = 0;

  // Constructor
  RedactorApp(std::span<char*> args);
  ~RedactorApp();

  // Window management methods
  RedactorWindow* CreateWindow(const char* title, int w, int h);
  void CloseWindow(SDL_WindowID window_id);
  RedactorWindow* GetWindowByID(SDL_WindowID window_id);
  RedactorWindow* FindWindowAtGlobal(float global_x, float global_y);
};
