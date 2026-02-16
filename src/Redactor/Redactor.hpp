#include "Basics/MsgQue.hpp"
#include "Basics/CmdBuf.hpp"
#include "Ext/Extension.hpp"
#include "Gfx/Graphics.hpp"
#include "Gfx/ResourcePack.hpp"
#include "LSP/LspService.hpp"
#include "Redactor/Config.hpp"
#include "Redactor/EditorController.hpp"
#include "Redactor/FileTree.hpp"
#include "Redactor/ShortcutView.hpp"
#include "SDL3/SDL_render.h"
#include "SDL3/SDL_video.h"
#include "SDL3_ttf/SDL_ttf.h"
#include "Terminal/TerminalUI.hpp"
#include "TextEngine/Editor.hpp"
#include "UI/Focus.hpp"
#include <string>
#include <unordered_map>

enum class SidebarViewKind
{
  FILE_TREE,
  DOCTOR,
  EXTENSIONS,
  SHORTCUTS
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

  IZ unsaved_file_index=0;
  bool unsaved_changes=false;
  bool unsaved_changes_exit=false;
  bool context_menu_open=false;
  bool action_menu_open=false;
  Vector2f context_menu_pos=Vector2f{0, 0};

  CmdBuf cmd_buf;

  Rect minimap_rect={};
  bool minimap_dragging=false;
  bool show_minimap=true;

  Redactor(std::span<char*> args);
  auto GetEditor() -> Editor*;
  auto Frame() -> SDL_AppResult;
  auto Event(SDL_Event &event) -> SDL_AppResult;
  ~Redactor();
};
