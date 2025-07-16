#pragma once

#include "Ext/HighlightScopes.hpp"
#include "LSP/LspClient.hpp"
#include "LSP/LspService.hpp"
#include "TextEngine/Buffer.hpp"
#include "TextEngine/DocDetect.hpp"
#include "TextEngine/TextEngine.hpp"
#include "Gfx/Graphics.hpp"
#include "Gfx/ResourcePack.hpp"
#include "Ext/Treesitter.hpp"
#include "TableView.hpp"

struct EditorEdit
{
  LspEditType edit_type;
  BufferRange range;
  std::string_view value;
};

struct EditorFileTarget
{
  bool is_file;
  std::string filename;
};

struct Editor
{
  Buffer buffer;
  BufferCurs cursor;
  F32 target_scroll;
  TextView view;
  Rect rect;
  DocInfo doc_info;
  bool is_dirty;
  bool is_hovered;
  EditorFileTarget file_target;
  TableView *table_view=nullptr;
  bool is_table;

  TreeSitter ts;
  LspService &lsp_service;
  HighlightScopes &hl;

  Editor(const Editor &other) = delete;

  Editor(LspService &lsp, HighlightScopes &hl);
  Editor(LspService &lsp, HighlightScopes &hl, std::string_view filename);

  ~Editor();

  bool Save();

  LspClient *GetLSP();

  void Insert(std::string_view text);
  void Remove();
  bool Event(SDL_Event &event, ResourcePack &resources);
  void MoveCursor(I32 by_x, I32 by_y);
  void SetRect(Rect rect);
  void Draw(GfxBuilder &gfx, ResourcePack &resources);
  
  void ToggleTableView(ResourcePack &res);
};
