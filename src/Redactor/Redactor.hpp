#pragma once
#include "Basics/MsgQue.hpp"
#include "Basics/CmdBuf.hpp"
#include "Ext/Extension.hpp"
#include "Ext/ExtensionRegistry.hpp"
#include "Gfx/Graphics.hpp"
#include "Gfx/ResourcePack.hpp"
#include "LSP/LspService.hpp"
#include "Redactor/Config.hpp"
#include "Redactor/EditorController.hpp"
#include "Redactor/FileTree.hpp"
#include "Redactor/SearchView.hpp"
#include "Redactor/ShortcutView.hpp"
#include "Redactor/HomeView.hpp"
#include "Redactor/SettingsView.hpp"
#include "Redactor/CrashRecovery.hpp"
#include "Redactor/SqliteView.hpp"
#include "Redactor/ClaudeBridge.hpp"
#include "Redactor/LlmService.hpp"
#include "Redactor/DockTree.hpp"
#include "SDL3/SDL_render.h"
#include "SDL3/SDL_mouse.h"
#include "SDL3/SDL_video.h"
#include "SDL3_ttf/SDL_ttf.h"
#include "Terminal/TerminalUI.hpp"
#include "TextEngine/Editor.hpp"
#include "UI/Focus.hpp"
#include "UI/TextInput.hpp"
#include <string>
#include <unordered_map>

#include "Basics/AsyncJobPool.hpp"
#include "Redactor/CommandRegistry.hpp"
#include "Redactor/GitService.hpp"
#include "DAP/DapService.hpp"

enum class SidebarViewKind
{
  FILE_TREE,
  GIT,
  DOCTOR,
  EXTENSIONS,
  SHORTCUTS,
  SEARCH,
  SQLITE,
  DEBUGGER
};

enum class FilePickerMode
{
  NONE,
  OPEN_FILE,
  OPEN_FOLDER
};

struct FilePickerState
{
  FilePickerMode mode = FilePickerMode::NONE;
  std::string current_dir = ".";
  TextInput path_input;
  IZ selected_index = 0;
};

struct ErrorPopup
{
  std::string title;
  std::string msg;
};

struct ErrorView
{
  std::vector<ErrorPopup> errors;

  inline
  void Error(std::string title, std::string msg) {
    errors.push_back({title, msg});
  }
};

struct AiEditState
{
  bool open = false;
  TextInput input;
  std::string instruction;
  std::string original_code;
  std::string proposed_code;
  BufferRange target_range;
  uint64_t request_id = 0;
  bool is_generating = false;
  bool show_diff_preview = false;
};

struct Redactor
{
  SDL_Window *sdl_window=nullptr;
  SDL_Renderer *sdl_renderer=nullptr;
  TTF_TextEngine *sdl_textengine=nullptr;
  ShortcutView shortcut_view;
  HomeView home_view;
  SettingsView settings_view;
  SearchView search_view;
  SqliteView sqlite_view;
  AiEditState ai_edit;
  CrashRecovery crash_recovery;
  ClaudeBridge claude_bridge;
  LlmService llm_service;
  Uint64 last_autosave_time = 0;

  GfxRenderer gfx;
  GfxBuffer persistent_gfx_buffer = {};
  ResLoader res;

  FocusManager focus;

  SidebarViewKind sidebar_view=SidebarViewKind::FILE_TREE;

  MsgQue open_file_que;
  EditorController editor_controller;

  U64 titlebar_hash=0;

  std::optional<FileTree> file_tree;
  ExtHost ext_host;
  ExtensionRegistry ext_registry;
  CommandRegistry commands;
  AsyncJobPool job_pool;
  DapService dap;
  TextInput dap_repl_input;
  DockTree dock;

  F32 scale=1.0;
  F32 font_scale=1.0;

  LspService *lsp_service=nullptr;
  TerminalUI *terminal_ui=nullptr;
  std::vector<std::unique_ptr<TerminalUI>> terminals;
  size_t active_terminal_idx=0;
  Config config;
  HighlightScopes hl;
  ErrorView error_view;

  TerminalUI* GetActiveTerminal();
  TerminalUI* CreateTerminal();
  void CloseTerminal(size_t index);
  void IndexWorkspaceForAi(const std::string &root_path);

  struct ActionMenuState {
    bool open=false;
    IZ selected=0;
    IZ item_count=0;
    bool execute=false;
    bool hovered=false;
    TextInput search;
  } action_menu;

  struct FileSwitcherState {
    bool open=false;
    IZ selected=0;
    IZ item_count=0;
    bool execute=false;
    bool hovered=false;
    TextInput search;
    std::vector<std::string> indexed_files;
  } file_switcher;

  struct ContextMenuState {
    bool open=false;
    Vector2f pos=Vector2f{0, 0};
    U64 target_hash=0;
    std::string target_path="";
  } context_menu;

  struct FileOpsState {
    std::string clipboard_path;
    bool rename_open=false;
    std::string rename_target;
    TextInput rename_input;
    bool remove_open=false;
    std::string remove_target;
    bool create_open=false;
    std::string create_target_dir;
    TextInput create_input;
  } file_ops;

  struct LayoutState {
    bool show_sidebar=false;
    bool show_term=false;
    F32 sidebar_width=400;
    F32 terminal_height=300;
    bool dragging_sidebar=false;
    bool dragging_terminal=false;
    bool dragging_dock_divider=false;
    uint64_t dock_drag_node_id=0;
    F32 sidebar_edge_x=0;
    F32 terminal_edge_y=0;
    F32 terminal_bottom_y=0;
    F32 terminal_left_x=0;
    F32 terminal_right_x=0;
  } layout;

  struct MinimapState {
    Rect rect={};
    bool dragging=false;
    bool show=true;
  } minimap;

  struct SearchState {
    bool show=false;
    bool replace_mode=false;
    bool match_case=false;
    TextInput buf;
    TextInput replace_buf;
    std::vector<BufferRange> matches;
    IZ match_index=0;
  } search;

  struct FileTreeDragState {
    std::string drag_path;
    std::string drop_target;
    bool is_dragging=false;
  } file_tree_drag;

  struct GitState {
    GitRepoInfo info;
    TextInput commit_buf;
    bool commit_input_active=false;
  } git;

  struct UnsavedState {
    IZ file_index=0;
    bool changes=false;
    bool exit=false;
  } unsaved;

  bool quit=false;

  SDL_Cursor *cursor_default=nullptr;
  SDL_Cursor *cursor_ew_resize=nullptr;
  SDL_Cursor *cursor_ns_resize=nullptr;
  SDL_Cursor *cursor_text=nullptr;
  SDL_Cursor *cursor_pointer=nullptr;

  CmdBuf cmd_buf;

  bool pending_focus_editor = false;
  std::string screenshot_and_exit_path;
  FilePickerMode pending_dialog_mode = FilePickerMode::OPEN_FILE;

  FilePickerState file_picker;

  void OpenFilePicker(FilePickerMode mode, std::string initial_dir = "");
  void DisplayFilePicker(UiBuilder &ui);
  void OpenFileDialog();

  void UpdateSearchMatches();
  void SearchNextMatch();
  void SearchPrevMatch();
  void ReplaceCurrentMatch();
  void ReplaceAllMatches();

  struct NavLocation {
    std::string path;
    BufferCurs cursor;
  };
  std::vector<NavLocation> nav_back_stack;
  std::vector<NavLocation> nav_forward_stack;

  void PushNavLocation();
  void NavigateBack();
  void NavigateForward();

  struct LspSymbolRenameState {
    bool open = false;
    TextInput new_name_input;
  } lsp_rename;

  struct LspCodeActionMenuState {
    bool open = false;
    int selected = 0;
    std::vector<LspCodeAction> actions;
  } lsp_code_actions;

  void ApplyWorkspaceEdit(const LspWorkspaceEdit &ws_edit);

  Redactor(std::span<char*> args);
  auto GetEditor() -> Editor*;
  auto Frame() -> SDL_AppResult;
  bool HandleActionMenuEvent(SDL_Event &event);
  bool HandleFileSwitcherEvent(SDL_Event &event);
  bool HandleFilePickerEvent(SDL_Event &event);
  bool HandleSearchEvent(SDL_Event &event);
  bool HandleGitCommitEvent(SDL_Event &event);
  bool HandleFileRenameEvent(SDL_Event &event);
  bool HandleFileCreateEvent(SDL_Event &event);
  bool HandleLspRenameEvent(SDL_Event &event);
  bool HandleLspCodeActionsEvent(SDL_Event &event);
  auto Event(SDL_Event &event) -> SDL_AppResult;
  ~Redactor();
};

struct ClaudeSelectionInfo {
  std::string file;
  bool has_file = false;
  int start_line = 0, start_col = 0, end_line = 0, end_col = 0;
  std::string text;
};

// Snapshot of the active editor's cursor/selection, shared by the Claude Code
// getCurrentSelection tool, the selection_changed push notification, and the
// "Send Selection to Claude" action.
ClaudeSelectionInfo GetClaudeSelectionInfo(Redactor &redactor);
