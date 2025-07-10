#include "Editor.hpp"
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

static
auto _EdGetViewInfo(Editor &editor) -> TextViewInfo
{
  TextViewInfo view {
    .font_id = "font.code"_s,
    .scroll = editor.target_scroll,
    .view_box = editor.rect,
    .buffer = editor.buffer,
    .cursor = editor.cursor,
    .segs = editor.ts->GetSegments(),
  };

  return view;
}

static
auto _EdInvalidateSrc(Editor &editor) -> void
{
  editor.ts->Edit(editor.buffer, {/*TODO*/});
  editor.is_dirty = true;
}

static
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

  if (editor.filename.data != nullptr) {
    LspClient *lsp_client = editor.lsp_service->GetClient(editor.filename.ToStdString());
    if (lsp_client) {
      lsp_client->SendEditFile({
        .path = editor.filename,
        .edit = edit.value,
        .from_line = edit.range.from.line,
        .from_column = edit.range.from.column,
        .to_line = edit.range.to.line,
        .to_column = edit.range.to.column,
      });

      lsp_client->SendReqComplete({
        .text_document_uri = editor.filename,
        .cursor_line = editor.cursor.line,
        .cursor_column = editor.cursor.column
      });
    }
  }

  _EdInvalidateSrc(editor);
}

static
auto _EdPaste(Editor &editor) -> void
{
  char *clipboard = SDL_GetClipboardText();
  editor.Insert(Str::FromCStr(clipboard));
  SDL_free(clipboard);
}

static
auto _EdCopy(Editor &editor) -> void
{
  BufferRange range = editor.buffer.GetLineRange(editor.cursor.line);
  std::string data = editor.buffer.GetRange(range);
  SDL_SetClipboardText(data.c_str());
}

static
auto _EdCut(Editor &editor) -> void
{
  BufferRange range = editor.buffer.GetLineRange(editor.cursor.line);
  std::string data = editor.buffer.GetRange(range);
  SDL_SetClipboardText(data.c_str());

  EditorEdit edit = {};
  edit.range = range;
  edit.edit_type = LspEditType::REMOVE;
  _EdPerformEdit(editor, edit);
}

static
auto _EdTab(Editor &editor) -> void
{
  if (editor.doc_info.indent_style == DocIndentStyle::SPACES) {
    I32 count = editor.doc_info.indent_size - (editor.cursor.column % editor.doc_info.indent_size);

    while (count--)
      editor.Insert(" "_s);
  } else {
    editor.Insert("\t"_s);
  }
}

static
void _EdSkipWord(Buffer &buffer, BufferCurs &cursor, I32 dir)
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

static
void _EdSkipParagraph(Buffer &buffer, BufferCurs &cursor, I32 dir)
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
static
auto _EdNormalizeDocInfo(DocInfo &info) -> void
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
  editor.ts = new TreeSitter();
  editor.is_dirty = false;
  editor.strbuf = StrBuf::Create(1024);
  _EdNormalizeDocInfo(editor.doc_info);
  return editor;
}

auto Editor::CreateFromFile(LspService &lsp, Str filename) -> Editor
{
  Editor editor = {};

  editor.lsp_service = &lsp;
  editor.strbuf = StrBuf::Create(1024);
  editor.filename = editor.strbuf.AddStr(filename);

  auto file_ = FS_ReadRawFile(filename.ToStdString());

  if (!file_.has_value()) {
    Doctor::Fatal("Failed to read file: %s", filename.ToCStr());
  }

  auto file = file_.value();

  Str file_str = {file.data(), file.size()};
  editor.doc_info = DocDetect(file_str);
  _EdNormalizeDocInfo(editor.doc_info);
  std::string conv_str = DocConvToStr(file_str, DocConvDir::READ, editor.doc_info);

  editor.ts = new TreeSitter();
  editor.buffer = Buffer::Create();
  editor.buffer.Insert({}, Str::FromStdString(conv_str));
  _EdInvalidateSrc(editor);

  LspClient *lsp_client = editor.lsp_service->GetClient(editor.filename.ToStdString());
  if (lsp_client) {
    lsp_client->SendOpenFile({
      .path = editor.filename,
      .file = Str::FromStdString(conv_str)
    });
  }

  if (FS_GetExtension(editor.filename.ToStdString()) == ".csv") {
    editor.is_table = true;
  }

  return editor;
}

void Editor::Save()
{
  std::string buf = buffer.GetRange(buffer.GetWholeRange());
  std::string buf_conv = DocConvToStr(Str::FromStdString(buf), DocConvDir::WRITE, this->doc_info);
  FS_WriteRawFile(this->filename.ToStdString(), {(U8*)buf_conv.data(), buf_conv.size()});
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
  delete ts;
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
        _EdPaste(*this);
        return true;
      } else if (event.key.key == SDLK_LEFT) {
        _EdSkipWord(buffer, cursor, -1);
        return true;
      } else if (event.key.key == SDLK_RIGHT) {
        _EdSkipWord(buffer, cursor, 1);
        return true;
      } else if (event.key.key == SDLK_UP) {
        _EdSkipParagraph(buffer, cursor, -1);
        return true;
      } else if (event.key.key == SDLK_DOWN) {
        _EdSkipParagraph(buffer, cursor, 1);
        return true;
      } else if (event.key.key == SDLK_C) {
        _EdCopy(*this);
        return true;
      } else if (event.key.key == SDLK_X) {
        _EdCut(*this);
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
      case SDLK_TAB: _EdTab(*this); return true;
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
      auto vi = _EdGetViewInfo(*this);
      auto result = TxtViewMap(vi, res, {event.button.x, event.button.y});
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
    auto vi = _EdGetViewInfo(*this);
    TxtViewDraw(vi, gfx, resources);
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
    std::string buf = buffer.GetRange(buffer.GetWholeRange());
    this->table_view = new TableView();
    this->table_view->Update(ParseCsv(buf), res);
  }
}