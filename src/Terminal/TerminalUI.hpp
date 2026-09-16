#pragma once
#include "SDL3/SDL_events.h"
#include "Teletype.hpp"
#include "Terminal/TermColor.hpp"
#include "VtWindow.hpp"
#include "Gfx/ResourcePack.hpp"
#include "Gfx/Graphics.hpp"

struct TermSearchMatch {
  I64 logical_y = 0;
  int col_start = 0;
  int col_end = 0;
};

struct TerminalUI
{
  Rect m_viewport;
  Vector2f m_chr_dims = {8, 16};
  Teletype m_tty;
  VtWindow m_vt;
  TermColorscheme colorscheme;

  std::string title = "Terminal";
  bool is_focused = false;
  I64 scroll_offset = 0;
  bool selecting = false;
  Vector2i sel_start = {0,0};
  Vector2i sel_end = {0,0};

  // Process Exit & Restart State
  bool is_process_exited = false;
  int exit_code = 0;

  // In-Buffer Search State
  bool search_open = false;
  std::string search_query = "";
  std::vector<TermSearchMatch> search_matches;
  int search_selected_match = -1;

  float last_mouse_x = 0;
  float last_mouse_y = 0;

  TerminalUI(const std::vector<std::string> &cmd, TermColorscheme colorscheme, const std::string &cwd = "");

  auto SetViewport(Rect rect, ResourcePack &res) -> void;
  auto Event(SDL_Event &event) -> bool;
  auto Write(std::span<U8> bytes) -> void;
  auto Draw(ResourcePack &res, GfxBuilder &gfx) -> void;
  auto GetSelectedText() -> std::string;
  auto CopyToClipboard() -> void;
  auto PasteFromClipboard() -> void;

  void UpdateSearchMatches();
  void SearchNextMatch();
  void SearchPrevMatch();
  void Restart();

  static auto TranslateKey(const SDL_KeyboardEvent &key) -> std::string;
};