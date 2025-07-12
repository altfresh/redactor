#pragma once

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

struct Editor
{
  Buffer buffer;
  BufferCurs cursor;
  F32 target_scroll;
  TextView view;
  Rect rect;
  TreeSitter *ts;
  DocInfo doc_info;
  bool is_dirty;
  bool is_hovered;
  bool is_scratch;
  std::string *filename;
  LspService *lsp_service;
  TableView *table_view;
  bool is_table;

  static auto Create(LspService &lsp) -> Editor;
  static auto CreateFromFile(LspService &lsp, std::string_view filename) -> Editor;
  void Destroy();

  void Save();

  LspClient *GetLSP();

  void Insert(std::string_view text);
  void Remove();
  bool Event(SDL_Event &event, ResourcePack &resources);
  void MoveCursor(I32 by_x, I32 by_y);
  void SetRect(Rect rect);
  void Draw(GfxBuilder &gfx, ResourcePack &resources);
  
  void ToggleTableView(ResourcePack &res);
};
