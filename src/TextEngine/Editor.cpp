#include "Editor.hpp"
#include "Basics/StrBuilder.hpp"
#include "Buffer.hpp"
#include "Ext/Treesitter.hpp"
#include "Gfx/ResourcePack.hpp"
#include "LSP/LspClient.hpp"
#include "Redactor/FS.hpp"
#include "SDL3/SDL_clipboard.h"
#include "SDL3/SDL_events.h"
#include "SDL3/SDL_mouse.h"
#include "TextEngine/DocDetect.hpp"
#include "TextEngine/TableView.hpp"
#include "TextEngine/TextEngine.hpp"
#include "TextEngine/Buffer.hpp"
#include "Doctor/Doctor.hpp"
#include <cctype>
#include <cstdio>

static auto GetViewInfo(Editor &editor) -> TextViewInfo
{
  TextViewInfo view_info = {};
  view_info.font_id = "font.code"_s;
  view_info.buffer = editor.buffer;
  view_info.view_box = editor.rect;
  view_info.cursor = editor.cursor;
  view_info.scroll = editor.target_scroll;
  view_info.segs = &editor.ts.cons.segs;

  return view_info;
}

auto InvalidateSrc(Editor &editor) -> void
{
  Str buf_as_str = editor.buffer.GetRange(editor.buffer.GetWholeRange());
  
  std::string extension = FS_GetExtension(editor.filename);
  Doctor::LogInfo("Extension: %s\n", extension.c_str());
  editor.ts.SubmitEdit(buf_as_str);
  free(buf_as_str.data);
  editor.is_dirty = true;
}

auto _EdPerformEdit(Editor &editor, const EditorEdit &edit) -> void
{
  Doctor::LogInfo("Edit at: %d:%d", edit.range.from.line, edit.range.from.column);
  
  switch (edit.edit_type) {
  case LspEditType::INSERT:
    editor.cursor = editor.buffer.Insert(edit.range.from, edit.value);
    break;
  case LspEditType::REMOVE:
    editor.cursor = editor.buffer.Remove(edit.range);
    break;
  }

  LspClient *lsp_client = editor.lsp_service->GetClient(editor.filename.ToStdString());
  if (editor.filename.data != nullptr && lsp_client) {
    LspClientMsgEdit msg = {};
    msg.path = editor.filename;
    msg.edit = edit.value;
    msg.from_line = edit.range.from.line;
    msg.from_column = edit.range.from.column;
    msg.to_line = edit.range.to.line;
    msg.to_column = edit.range.to.column;
    lsp_client->SendEditFile(msg);

    LspClientMsgReqComplete req = {};
    req.text_document_uri = editor.filename;
    req.cursor_line = editor.cursor.line;
    req.cursor_column = editor.cursor.column;
    lsp_client->SendReqComplete(req);
  }

  InvalidateSrc(editor);
}

static auto DelViewInfo(TextViewInfo vi) -> void
{
  // No-op, we don't own the segments
}

static auto Paste(Editor &editor) -> void
{
  char *clipboard = SDL_GetClipboardText();
  editor.Insert(Str::FromCStr(clipboard));
  SDL_free(clipboard);
}

static auto Copy(Editor &editor) -> void
{
  BufferRange range = editor.buffer.GetLineRange(editor.cursor.line);
  Str data = editor.buffer.GetRange(range);
  // TODO: Assuming Str is null terminated
  SDL_SetClipboardText((char*)data.data);
}

static auto Cut(Editor &editor) -> void
{
  BufferRange range = editor.buffer.GetLineRange(editor.cursor.line);
  Str data = editor.buffer.GetRange(range);
  // TODO: Assuming Str is null terminated
  SDL_SetClipboardText((char*)data.data);
  EditorEdit edit = {};
  edit.range = range;
  edit.edit_type = LspEditType::REMOVE;
  _EdPerformEdit(editor, edit);
}

static auto Tab(Editor &editor) -> void
{
  if (editor.doc_info.indent_style == DocIndentStyle::SPACES) {
    I32 count = editor.doc_info.indent_size - (editor.cursor.column % editor.doc_info.indent_size);

    while (count--)
      editor.Insert(" "_s);
  } else {
    editor.Insert("\t"_s);
  }
}

static void SkipWord(Buffer &buffer, BufferCurs &cursor, I32 dir)
{
  int c;

  if (dir < 0)
    buffer.TryMoveCursor(cursor, dir, 0);

  while ((c = buffer.GetChar(cursor), c != '\n' && std::isspace(c)))
    if (!buffer.TryMoveCursor(cursor, dir, 0))
      break;

  while ((c = buffer.GetChar(cursor), !std::isspace(c)))
    if (!buffer.TryMoveCursor(cursor, dir, 0))
      break;

  if (dir < 0 && std::isspace(buffer.GetChar(cursor)))
    cursor = buffer.MoveCursor(cursor, -dir, 0);
}

static void SkipParagraph(Buffer &buffer, BufferCurs &cursor, I32 dir)
{
  int c;

  // Locate empty line
  while (cursor.line >= 0 && cursor.line < buffer.line_count) {
    cursor.line += dir;
    if (buffer.lines[cursor.line].length == 0)
      break;
  }
}

// opinionated (:
static auto NormalizeDocInfo(DocInfo &info) -> void
{
  if (info.indent_style == DocIndentStyle::UNKNOWN) {
    info.indent_size = 4;
    info.indent_style = DocIndentStyle::SPACES;
  }

  if (info.line_ending == DocLineEndings::UNKNOWN) {
    info.line_ending = DocLineEndings::CRLF;
  }
}

auto Editor::Create(LspService &lsp) -> Editor
{
  Editor editor = {};
  editor.lsp_service = &lsp;
  editor.buffer = Buffer::Create();
  editor.ts = TreeSitter::Create(""_s);
  editor.is_dirty = false;
  editor.strbuf = StrBuf::Create(1024);
  NormalizeDocInfo(editor.doc_info);
  InvalidateSrc(editor);
  return editor;
}

auto Editor::CreateFromFile(LspService &lsp, Str filename) -> Editor
{
  Editor editor = {};

  editor.lsp_service = &lsp;
  editor.strbuf = StrBuf::Create(1024);
  editor.filename = editor.strbuf.AddStr(filename);
  FsRawFile file = FS_ReadRawFile(filename);

  if (file.data == nullptr) {
    Doctor::Fatal("Failed to read file: %s", filename.ToCStr());
  }

  Str file_str = {file.data, file.size};
  editor.doc_info = DocDetect(file_str);
  NormalizeDocInfo(editor.doc_info);
  StrBuilder bld = StrBuilder::Create();
  Str conv_str = DocConvToStr(bld, file_str, DocConvDir::READ, editor.doc_info);

  editor.ts = TreeSitter::Create(conv_str);
  LspClientMsgFile msg = {};
  msg.path = editor.filename;
  msg.file = file_str;
  LspClient *lsp_client = editor.lsp_service->GetClient(editor.filename.ToStdString());
  if (lsp_client) {
    lsp_client->SendOpenFile(msg);
  }

  editor.buffer = Buffer::Create();
  editor.Insert(conv_str);

  free(conv_str.data);
  FS_FreeRawFile(&file);

  if (FS_GetExtension(editor.filename) == "csv") {
    editor.is_table = true;
  }

  return editor;
}

void Editor::Save()
{
  Str buf = buffer.GetRange(buffer.GetWholeRange());
  StrBuilder bld = StrBuilder::Create();
  Str buf_Conv = DocConvToStr(bld, buf, DocConvDir::WRITE, this->doc_info);
  FS_WriteRawFile(this->filename, buf_Conv.data, buf_Conv.size);
  bld.Destroy();
  this->is_dirty = false;
}

void Editor::Destroy()
{
  if (this->filename.data != nullptr) {
    LspClientMsgFile msg = {};
    msg.path = this->filename;

    LspClient *lsp_client = this->lsp_service->GetClient(this->filename.ToStdString());
    if (lsp_client) {
      lsp_client->SendCloseFile(msg);
    }
  }
  buffer.Destroy();
  ts.Destroy();
  this->strbuf.Destroy();
}

bool Editor::Event(SDL_Event &event, ResourcePack &res)
{
  if (!is_hovered)
    return false;

  switch (event.type) {
  case SDL_EVENT_KEY_DOWN:
    if (event.key.mod & SDL_KMOD_CTRL) {
      if (event.key.key == SDLK_V) {
        Paste(*this);
        return true;
      } else if (event.key.key == SDLK_LEFT) {
        SkipWord(buffer, cursor, -1);
        return true;
      } else if (event.key.key == SDLK_RIGHT) {
        SkipWord(buffer, cursor, 1);
        return true;
      } else if (event.key.key == SDLK_UP) {
        SkipParagraph(buffer, cursor, -1);
        return true;
      } else if (event.key.key == SDLK_DOWN) {
        SkipParagraph(buffer, cursor, 1);
        return true;
      } else if (event.key.key == SDLK_C) {
        Copy(*this);
        return true;
      } else if (event.key.key == SDLK_X) {
        Cut(*this);
        return true;
      }
    } else {
      switch (event.key.key) {
      case SDLK_LEFT:  MoveCursor(-1, 0); return true;
      case SDLK_RIGHT: MoveCursor( 1, 0); return true;
      case SDLK_UP:  MoveCursor( 0,-1); return true;
      case SDLK_DOWN:  MoveCursor( 0, 1); return true;
      case SDLK_RETURN: Insert("\n"_s); return true;
      case SDLK_BACKSPACE: Remove(); return true;
      case SDLK_TAB: Tab(*this); return true;
      }
    }
    break;
  case SDL_EVENT_TEXT_INPUT:
    Insert(Str::FromCStr(event.text.text));
    return true;
  case SDL_EVENT_MOUSE_MOTION:
    if (this->is_hovered && event.motion.state & SDL_BUTTON_LMASK && this->table_view) {
      this->table_view->Drag({event.motion.xrel, event.motion.yrel});
    }
    return true;
  case SDL_EVENT_MOUSE_WHEEL:
    target_scroll -= event.wheel.y * 100;
    return true;
  case SDL_EVENT_MOUSE_BUTTON_DOWN:
    if (event.button.button == SDL_BUTTON_LEFT) {
      auto vi = GetViewInfo(*this);
      auto result = TxtViewMap(vi, res, {event.button.x, event.button.y});
      DelViewInfo(vi);
      if (result.ok)
        cursor = result.value;
      return true;
    }
  }

  return false;
}

void Editor::MoveCursor(I32 by_x, I32 by_y)
{
  cursor = buffer.MoveCursor(cursor, by_x, by_y);
}

void Editor::Insert(Str text)
{
  EditorEdit edit = {};
  edit.edit_type = LspEditType::INSERT;
  edit.range.from = cursor;
  edit.range.to = cursor;
  edit.value = text;
  _EdPerformEdit(*this, edit);
}

void Editor::Remove()
{
  EditorEdit edit = {};
  edit.edit_type = LspEditType::REMOVE;
  edit.range = buffer.CursorRemoveRange(cursor);
  _EdPerformEdit(*this, edit);
}

void Editor::SetRect(Rect rect)
{
  this->rect = rect;
}

void Editor::Draw(GfxBuilder &gfx, ResourcePack &resources)
{
  if (this->table_view) {
    this->table_view->Draw(this->rect, gfx, resources);
  } else {
    view.scroll += (target_scroll - view.scroll) / 2.0f;
    auto vi = GetViewInfo(*this);
    TxtViewDraw(vi, gfx, resources);
    DelViewInfo(vi);
  }
}

void Editor::ToggleTableView(ResourcePack &res)
{
  if (!this->is_table) {
    return;
  }

  if (this->table_view) {
    delete this->table_view;
    this->table_view = nullptr;
  } else {
    Str buf_as_str = buffer.GetRange(buffer.GetWholeRange());
    std::string buf = buf_as_str.ToStdString();
    this->table_view = new TableView();
    this->table_view->Update(ParseCsv(buf), res);
    free(buf_as_str.data);
  }
}

