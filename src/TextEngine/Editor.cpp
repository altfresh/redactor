#include "Editor.hpp"
#include "Buffer.hpp"
#include "Ext/Treesitter.hpp"
#include "SDL3/SDL_clipboard.h"
#include "SDL3/SDL_events.h"
#include "TextEngine/TextEngine.hpp"
#include "TextEngine/buffer.hpp"
#include <cctype>
#include <cstdio>

#define TODO_CUSTOM_TAB_SIZE 4

static auto GetViewInfo(editor &Editor) -> text_view_info
{
    str BufAsStr = Editor.Buffer.GetRange(Editor.Buffer.GetWholeRange());

    text_view_info VI = {};
    VI.FontId = "font.code"_s;
    VI.Buffer = Editor.Buffer;
    VI.ViewBox = Editor.Rect;
    VI.Cursor = Editor.Cursor;
    VI.Scroll = Editor.View.Scroll;
    VI.Segs = Editor.TS.Parse(BufAsStr);

    return VI;
}

static auto DelViewInfo(text_view_info VI) 
{
}

static void Paste(editor &Editor)
{
    char *Clipboard = SDL_GetClipboardText();
    Editor.Cursor = Editor.Buffer.Insert(Editor.Cursor, str::FromCStr(Clipboard));
    SDL_free(Clipboard);
}

static void Copy(editor &Editor)
{
    buffer_range Range = Editor.Buffer.GetLineRange(Editor.Cursor.Line);
    str Data = Editor.Buffer.GetRange(Range);
    // TODO: Assuming str is null terminated
    SDL_SetClipboardText((char*)Data.Data);
}

static void Cut(editor &Editor)
{
    buffer_range Range = Editor.Buffer.GetLineRange(Editor.Cursor.Line);
    str Data = Editor.Buffer.GetRange(Range);
    // TODO: Assuming str is null terminated
    SDL_SetClipboardText((char*)Data.Data);
    Editor.Cursor = Editor.Buffer.Remove(Range);
}

static void Tab(editor &Editor)
{
    i32 Count = TODO_CUSTOM_TAB_SIZE-(Editor.Cursor.Column%TODO_CUSTOM_TAB_SIZE);

    while (Count--)
        Editor.Cursor = Editor.Buffer.Insert(Editor.Cursor, " "_s);
}

static void SkipWord(buffer &Buffer, buffer_cursor &Cursor, i32 Dir)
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

static void SkipParagraph(buffer &Buffer, buffer_cursor &Cursor, i32 Dir)
{
    int c;

    // Locate empty line
    while (Cursor.Line >= 0 && Cursor.Line < Buffer.LineCount) {
        Cursor.Line += Dir;
        if (Buffer.Lines[Cursor.Line].Length == 0)
            break;
    }
}

auto editor::Create() -> editor
{
    editor Editor = {};
    Editor.Buffer = buffer::Create();
    Editor.TS = tree_sitter::Create();
    return Editor;
}

auto editor::CreateFromStr(str Str) -> editor
{
    editor Editor = {};
    Editor.Buffer = buffer::Create();
    Editor.Buffer.Insert({}, Str);
    Editor.TS = tree_sitter::Create();
    return Editor;
}

void editor::Destroy()
{
    Buffer.Destroy();
    TS.Destroy();
}

bool editor::Event(SDL_Event &Event, resource_pack &Resources)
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
        Insert(str::FromCStr(Event.text.text));
        return true;
    case SDL_EVENT_MOUSE_WHEEL:
        TargetScroll -= Event.wheel.y * 100;
        return true;
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
        if (Event.button.button == SDL_BUTTON_LEFT) {
            auto VI = GetViewInfo(*this);
            auto Result = TxtViewMap(VI, Resources, {Event.button.x, Event.button.y});
            DelViewInfo(VI);
            if (Result.Ok)
                Cursor = Result.Value;
            return true;
        }
    }

    return false;
}

void editor::MoveCursor(i32 ByX, i32 ByY)
{
    Cursor = Buffer.MoveCursor(Cursor, ByX, ByY);
}

void editor::Insert(str Text)
{
    Cursor = Buffer.Insert(Cursor, Text);
}

void editor::Remove()
{
    Cursor = Buffer.Remove(BufferRangeFromCursor(Cursor));
}

void editor::SetRect(rect Rect)
{
    this->Rect = Rect;
}

void editor::Draw(graphics_builder &Gfx, resource_pack &Resources)
{
    View.Scroll += (TargetScroll - View.Scroll) / 2.0f;
    auto VI = GetViewInfo(*this);
    TxtViewDraw(VI, Gfx, Resources);
    DelViewInfo(VI);
} 