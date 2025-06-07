#include "Editor.hpp"
#include "Buffer.hpp"
#include "Ext/Treesitter.hpp"
#include "Redactor/FS.hpp"
#include "SDL3/SDL_clipboard.h"
#include "SDL3/SDL_events.h"
#include "TextEngine/DocDetect.hpp"
#include "TextEngine/TextEngine.hpp"
#include "TextEngine/Buffer.hpp"
#include <cctype>
#include <cstdio>

static auto GetViewInfo(Editor &Editor) -> TextViewInfo
{
    TextViewInfo VI = {};
    VI.font_id = "font.code"_s;
    VI.buffer = Editor.Buffer;
    VI.view_box = Editor.Rect;
    VI.cursor = Editor.Cursor;
    VI.scroll = Editor.View.scroll;
    VI.segs = &Editor.TS.cons.segs;

    return VI;
}

auto InvalidateSrc(Editor &Editor)
{
    Str BufAsStr = Editor.Buffer.GetRange(Editor.Buffer.GetWholeRange());
    Editor.TS.Parse(BufAsStr);
    free(BufAsStr.data);
    Editor.IsDirty = true;
}

static auto DelViewInfo(TextViewInfo VI) 
{
}

static void Paste(Editor &Editor)
{
    char *Clipboard = SDL_GetClipboardText();
    Editor.Cursor = Editor.Buffer.Insert(Editor.Cursor, Str::FromCStr(Clipboard));
    SDL_free(Clipboard);
    InvalidateSrc(Editor);
}

static void Copy(Editor &Editor)
{
    BufferRange Range = Editor.Buffer.GetLineRange(Editor.Cursor.line);
    Str Data = Editor.Buffer.GetRange(Range);
    // TODO: Assuming Str is null terminated
    SDL_SetClipboardText((char*)Data.data);
    InvalidateSrc(Editor);
}

static void Cut(Editor &Editor)
{
    BufferRange Range = Editor.Buffer.GetLineRange(Editor.Cursor.line);
    Str Data = Editor.Buffer.GetRange(Range);
    // TODO: Assuming Str is null terminated
    SDL_SetClipboardText((char*)Data.data);
    Editor.Cursor = Editor.Buffer.Remove(Range);
    InvalidateSrc(Editor);
}

static void Tab(Editor &Editor)
{
    if (Editor.DocInfo.IndentStyle == doc_indent_style::SPACES) {
        I32 Count = Editor.DocInfo.IndentSize-(Editor.Cursor.column%Editor.DocInfo.IndentSize);

        while (Count--)
            Editor.Cursor = Editor.Buffer.Insert(Editor.Cursor, " "_s);
        InvalidateSrc(Editor);
    } else {
        Editor.Cursor = Editor.Buffer.Insert(Editor.Cursor, "\t"_s);
        InvalidateSrc(Editor);
    }
}

static void SkipWord(Buffer &Buffer, BufferCurs &Cursor, I32 Dir)
{
    int c;

    if (Dir < 0)
        Buffer.TryMoveCursor(Cursor, Dir, 0);

    while ((c = Buffer.GetChar(Cursor), c != '\n' && std::isspace(c)))
        if (!Buffer.TryMoveCursor(Cursor, Dir, 0))
            break;

    while ((c = Buffer.GetChar(Cursor), !std::isspace(c)))
        if (!Buffer.TryMoveCursor(Cursor, Dir, 0))
            break;
    
    if (Dir < 0 && std::isspace(Buffer.GetChar(Cursor)))
        Cursor = Buffer.MoveCursor(Cursor, -Dir, 0);
}

static void SkipParagraph(Buffer &Buffer, BufferCurs &Cursor, I32 Dir)
{
    int c;

    // Locate empty line
    while (Cursor.line >= 0 && Cursor.line < Buffer.line_count) {
        Cursor.line += Dir;
        if (Buffer.lines[Cursor.line].length == 0)
            break;
    }
}

// opinionated (:
static auto NormalizeDocInfo(doc_info &Info) -> void
{
    if (Info.IndentStyle == doc_indent_style::UNKNOWN) {
        Info.IndentSize = 4;
        Info.IndentStyle = doc_indent_style::SPACES;
    }
    if (Info.LineEnding == doc_line_endings::UNKNOWN) {
        Info.LineEnding = doc_line_endings::CRLF;
    }
}

auto Editor::Create() -> Editor
{
    Editor Editor = {};
    Editor.Buffer = Buffer::Create();
    Editor.TS = TreeSitter::Create();
    NormalizeDocInfo(Editor.DocInfo);
    InvalidateSrc(Editor);
    Editor.IsDirty = false;
    return Editor;
}

auto Editor::CreateFromStr(Str str) -> Editor
{
    // TODO: Binary detection
    Editor Editor = {};

    StrBuilder Bld = StrBuilder::Create();
    doc_info DocInfo = DocDetect(str);
    NormalizeDocInfo(DocInfo);

    Str ConvStr = DocConvToStr(Bld, str, doc_conv_dir::READ, DocInfo);

    Editor.Buffer = Buffer::Create();
    Editor.Buffer.Insert({}, ConvStr);
    Editor.TS = TreeSitter::Create();
    Editor.DocInfo = DocInfo;
    InvalidateSrc(Editor);
    Editor.IsDirty = false;
    Bld.Destroy();
    return Editor;
}

void Editor::Save(Str Filename)
{
    Str Buf = Buffer.GetRange(Buffer.GetWholeRange());
    StrBuilder Bld = StrBuilder::Create();
    Str BufConv = DocConvToStr(Bld, Buf, doc_conv_dir::WRITE, DocInfo);
    FS_WriteRawFile(Filename, BufConv.data, BufConv.size);
    Bld.Destroy();
    IsDirty = false;
}

void Editor::Destroy()
{
    Buffer.Destroy();
    TS.Destroy();
}

bool Editor::Event(SDL_Event &Event, ResourcePack &Resources)
{
    if (!IsHovered)
        return false;

    switch (Event.type) {
    case SDL_EVENT_KEY_DOWN: 
        if (Event.key.mod & SDL_KMOD_CTRL) {
            if (Event.key.key == SDLK_V) {
                Paste(*this);
                return true;
            } else if (Event.key.key == SDLK_LEFT) {
                SkipWord(Buffer, Cursor, -1);
                return true;
            } else if (Event.key.key == SDLK_RIGHT) {
                SkipWord(Buffer, Cursor, 1);
                return true;
            } else if (Event.key.key == SDLK_UP) {
                SkipParagraph(Buffer, Cursor, -1);
                return true;
            } else if (Event.key.key == SDLK_DOWN) {
                SkipParagraph(Buffer, Cursor, 1);
                return true;
            } else if (Event.key.key == SDLK_C) {
                Copy(*this);
                return true;
            } else if (Event.key.key == SDLK_X) {
                Cut(*this);
                return true;
            }
        } else {
            switch (Event.key.key) {
            case SDLK_LEFT:  MoveCursor(-1, 0); return true;
            case SDLK_RIGHT: MoveCursor( 1, 0); return true;
            case SDLK_UP:    MoveCursor( 0,-1); return true;
            case SDLK_DOWN:  MoveCursor( 0, 1); return true;
            case SDLK_RETURN: Insert("\n"_s); return true;
            case SDLK_BACKSPACE: Remove(); return true;
            case SDLK_TAB: Tab(*this); return true;
            }
        }
        break;
    case SDL_EVENT_TEXT_INPUT:
        Insert(Str::FromCStr(Event.text.text));
        return true;
    case SDL_EVENT_MOUSE_WHEEL:
        TargetScroll -= Event.wheel.y * 100;
        return true;
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
        if (Event.button.button == SDL_BUTTON_LEFT) {
            auto VI = GetViewInfo(*this);
            auto Result = TxtViewMap(VI, Resources, {Event.button.x, Event.button.y});
            DelViewInfo(VI);
            if (Result.ok)
                Cursor = Result.value;
            return true;
        }
    }

    return false;
}

void Editor::MoveCursor(I32 ByX, I32 ByY)
{
    Cursor = Buffer.MoveCursor(Cursor, ByX, ByY);
}

void Editor::Insert(Str Text)
{
    Cursor = Buffer.Insert(Cursor, Text);
    InvalidateSrc(*this);
}

void Editor::Remove()
{
    Cursor = Buffer.Remove(BufferRangeFromCursor(Cursor));
    InvalidateSrc(*this);
}

void Editor::SetRect(rect Rect)
{
    this->Rect = Rect;
}

void Editor::Draw(GfxBuilder &Gfx, ResourcePack &Resources)
{
    View.scroll += (TargetScroll - View.scroll) / 2.0f;
    auto VI = GetViewInfo(*this);
    TxtViewDraw(VI, Gfx, Resources);
    DelViewInfo(VI);
} 