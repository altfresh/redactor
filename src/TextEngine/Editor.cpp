#include "Editor.hpp"
#include "Basics/StrBuilder.hpp"
#include "Buffer.hpp"
#include "Ext/Treesitter.hpp"
#include "LSP/LspClient.hpp"
#include "Redactor/FS.hpp"
#include "SDL3/SDL_clipboard.h"
#include "SDL3/SDL_events.h"
#include "TextEngine/DocDetect.hpp"
#include "TextEngine/TextEngine.hpp"
#include "TextEngine/Buffer.hpp"
#include "Doctor/Doctor.hpp"
#include <cctype>
#include <cstdio>

static auto GetViewInfo(Editor &editor) -> TextViewInfo
{
  TextViewInfo VI = {};
  VI.font_id = "font.code"_s;
  VI.buffer = editor.buffer;
  VI.view_box = editor.rect;
  VI.cursor = editor.cursor;
  VI.scroll = editor.target_scroll;
  VI.segs = &editor.ts.cons.segs;

  return VI;
}

auto InvalidateSrc(Editor &editor) -> void
{
  LspClient *lsp_client = editor.lsp_service->GetClient(editor.filename.ToStdString());

  if (editor.filename.data != nullptr && lsp_client) {
    LspClientMsgFile msg = {};
    msg.path = editor.filename;
    msg.file = editor.buffer.GetRange(editor.buffer.GetWholeRange());
    lsp_client->SendChangeFile(msg);

    LspClientMsgReqComplete req = {};
    req.text_document_uri = editor.filename;
    req.cursor_line = editor.cursor.line;
    req.cursor_column = editor.cursor.column;
    lsp_client->SendReqComplete(req);
  }

  Str buf_as_str = editor.buffer.GetRange(editor.buffer.GetWholeRange());
  editor.ts.Parse(buf_as_str);
  free(buf_as_str.data);
  editor.is_dirty = true;
}

static auto DelViewInfo(TextViewInfo vi) -> void
{
  // No-op, we don't own the segments
}

static auto Paste(Editor &editor) -> void
{
  char *clipboard = SDL_GetClipboardText();
  editor.cursor = editor.buffer.Insert(editor.cursor, Str::FromCStr(clipboard));
  SDL_free(clipboard);
  InvalidateSrc(editor);
}

static auto Copy(Editor &editor) -> void
{
  BufferRange range = editor.buffer.GetLineRange(editor.cursor.line);
  Str data = editor.buffer.GetRange(range);
  // TODO: Assuming Str is null terminated
  SDL_SetClipboardText((char*)data.data);
  InvalidateSrc(editor);
}

static auto Cut(Editor &editor) -> void
{
  BufferRange range = editor.buffer.GetLineRange(editor.cursor.line);
  Str data = editor.buffer.GetRange(range);
  // TODO: Assuming Str is null terminated
  SDL_SetClipboardText((char*)data.data);
  editor.cursor = editor.buffer.Remove(range);
  InvalidateSrc(editor);
}

static auto Tab(Editor &editor) -> void
{
  if (editor.doc_info.indent_style == DocIndentStyle::SPACES) {
    I32 count = editor.doc_info.indent_size - (editor.cursor.column % editor.doc_info.indent_size);

    while (count--)
      editor.cursor = editor.buffer.Insert(editor.cursor, " "_s);
    InvalidateSrc(editor);
  } else {
    editor.cursor = editor.buffer.Insert(editor.cursor, "\t"_s);
    InvalidateSrc(editor);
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
  editor.ts = TreeSitter::Create();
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
  editor.ts = TreeSitter::Create();
  FsRawFile file = FS_ReadRawFile(filename);

  if (file.data == nullptr) {
    Doctor::Fatal("Failed to read file: %s", filename.ToCStr());
  }

  Str file_str = {file.data, file.size};
  editor.doc_info = DocDetect(file_str);
  NormalizeDocInfo(editor.doc_info);
  StrBuilder bld = StrBuilder::Create();
  Str conv_str = DocConvToStr(bld, file_str, DocConvDir::READ, editor.doc_info);

  editor.buffer = Buffer::Create();
  editor.buffer.Insert({}, conv_str);

  LspClientMsgFile msg = {};
  msg.path = editor.filename;
  msg.file = file_str;
  LspClient *lsp_client = editor.lsp_service->GetClient(editor.filename.ToStdString());
  if (lsp_client) {
    lsp_client->SendOpenFile(msg);
  }

  InvalidateSrc(editor);
  free(conv_str.data);
  FS_FreeRawFile(&file);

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
  cursor = buffer.Insert(cursor, text);
  InvalidateSrc(*this);
}

void Editor::Remove()
{
  cursor = buffer.Remove(BufferRangeFromCursor(cursor));
  InvalidateSrc(*this);
}

void Editor::SetRect(Rect rect)
{
  this->rect = rect;
}

void Editor::Draw(GfxBuilder &gfx, ResourcePack &resources)
{
  view.scroll += (target_scroll - view.scroll) / 2.0f;
  auto vi = GetViewInfo(*this);
  TxtViewDraw(vi, gfx, resources);
  DelViewInfo(vi);
}
