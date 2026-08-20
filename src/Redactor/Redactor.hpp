#pragma once
#include "Basics/MsgQue.hpp"
#include "Basics/CmdBuf.hpp"
#include "Ext/Extension.hpp"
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
#include "SDL3/SDL_render.h"
#include "SDL3/SDL_mouse.h"
#include "SDL3/SDL_video.h"
#include "SDL3_ttf/SDL_ttf.h"
#include "Terminal/TerminalUI.hpp"
#include "TextEngine/Editor.hpp"
#include "UI/Focus.hpp"
#include <string>
#include <unordered_map>

#include "Redactor/GitService.hpp"

enum class SidebarViewKind
{
  FILE_TREE,
  GIT,
  DOCTOR,
  EXTENSIONS,
  SHORTCUTS,
  SEARCH,
  SQLITE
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
  char path_input[512] = {0};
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
  CrashRecovery crash_recovery;
  ClaudeBridge claude_bridge;
  LlmService llm_service;
  Uint64 last_autosave_time = 0;

  GfxRenderer gfx;
  ResLoader res;

  FocusManager focus;

  SidebarViewKind sidebar_view=SidebarViewKind::FILE_TREE;

  MsgQue open_file_que;
  EditorController editor_controller;

  U64 titlebar_hash=0;

  std::optional<FileTree> file_tree;
  ExtHost ext_host;

  F32 scale=1.0;
  F32 font_scale=1.0;

  LspService *lsp_service=nullptr;
  TerminalUI *terminal_ui=nullptr;
  Config config;
  HighlightScopes hl;
  ErrorView error_view;

  bool show_term=false;
  bool show_sidebar=false;
  bool quit=false;

  F32 sidebar_width=400;
  F32 terminal_height=300;
  bool dragging_sidebar=false;
  bool dragging_terminal=false;
  F32 sidebar_edge_x=0;   // pixel x of sidebar right edge (from layout)
  F32 terminal_edge_y=0;    // pixel y of terminal top edge (from layout)
  F32 terminal_bottom_y=0;  // pixel y of terminal bottom edge (from layout)
  F32 terminal_left_x=0;    // pixel x of terminal left edge (from layout)
  F32 terminal_right_x=0;   // pixel x of terminal right edge (from layout)

  SDL_Cursor *cursor_default=nullptr;
  SDL_Cursor *cursor_ew_resize=nullptr;
  SDL_Cursor *cursor_ns_resize=nullptr;
  SDL_Cursor *cursor_text=nullptr;
  SDL_Cursor *cursor_pointer=nullptr;

  IZ unsaved_file_index=0;
  bool unsaved_changes=false;
  bool unsaved_changes_exit=false;
  bool action_menu_open=false;
  IZ action_menu_selected=0;
  IZ action_menu_item_count=0;
  bool action_menu_execute=false;
  bool action_menu_hovered=false;
  char action_menu_search[128]={0};
  bool context_menu_open=false;
  Vector2f context_menu_pos=Vector2f{0, 0};
  U64 context_menu_target_hash=0;
  std::string context_menu_target_path="";
  
  std::string clipboard_file_path;
  
  bool file_rename_popup_open=false;
  std::string file_rename_target;
  char file_rename_input[1024]={0};

  bool file_remove_confirm_open=false;
  std::string file_remove_target;

  bool file_create_popup_open=false;
  std::string file_create_target_dir;
  char file_create_input[1024]={0};

  CmdBuf cmd_buf;

  Rect minimap_rect={};
  bool minimap_dragging=false;
  bool show_minimap=true;

  bool show_search=false;
  char search_buf[128]={0};
  std::vector<BufferRange> search_matches;
  IZ search_match_index=0;

  std::string file_tree_drag_path;
  std::string file_tree_drop_target;
  bool file_tree_is_dragging=false;

  // Git state
  GitRepoInfo git_info;
  char git_commit_buf[256]={0};
  bool git_commit_input_active=false;
  bool pending_focus_editor = false;
  
  std::string screenshot_and_exit_path;

  FilePickerMode pending_dialog_mode = FilePickerMode::OPEN_FILE;
  FilePickerState file_picker;

  void OpenFilePicker(FilePickerMode mode, std::string initial_dir = "");
  void DisplayFilePicker(UiBuilder &ui);
  void OpenFileDialog();

  Redactor(std::span<char*> args);
  auto GetEditor() -> Editor*;
  auto Frame() -> SDL_AppResult;
  bool HandleActionMenuEvent(SDL_Event &event);
  bool HandleFilePickerEvent(SDL_Event &event);
  bool HandleSearchEvent(SDL_Event &event);
  bool HandleGitCommitEvent(SDL_Event &event);
  bool HandleFileRenameEvent(SDL_Event &event);
  bool HandleFileCreateEvent(SDL_Event &event);
  auto Event(SDL_Event &event) -> SDL_AppResult;
  ~Redactor();
};
