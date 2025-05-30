#include "TextEngine.hpp"
#include "Basics/Defines.hpp"
#include "Gfx/ResourcePack.hpp"
#include "SDL3/SDL_oldnames.h"
#include <cctype>

#define LINE_BUFFER_SIZE    (1<<16)
#define LINE_HEIGHT_SCALE   1.5
#define LINE_NUMBER_PADDING 10

struct cursor_scr
{
    f32 X, Y0, Y1;
};

struct draw_info
{
    i32 FromLine;
    i32 ToLine;
    f32 OffsetY;
    f32 LineHeight;

    f32 NumberW;
    rect TextViewBox;
};

struct buffer_range_iter
{
    buffer *Buffer;
    buffer_range Range;
    i32 Line;
};

auto BriBegin(buffer_range Range, buffer &Buffer) -> buffer_range_iter
{
    buffer_range_iter Result = {};
    Result.Buffer = &Buffer;
    Result.Range = Range;
    Result.Line = Range.From.Line;
    return Result;
}

auto BriGoing(buffer_range_iter &Bri) -> bool
{
    return Bri.Line <= Bri.Range.To.Line;
}

auto BriNext(buffer_range_iter &Bri) -> buffer_range
{
    buffer_range Result;

    if (Bri.Line > Bri.Range.To.Line)
        return {};

    if (Bri.Line == Bri.Range.From.Line)
        Result = Bri.Buffer->GetPostRange(Bri.Range.From);
    else if (Bri.Line == Bri.Range.From.Line)
        Result = Bri.Buffer->GetPreRange(Bri.Range.To);
    else
        Result = Bri.Buffer->GetPostRange({Bri.Line, 0});

    Bri.Line++;

    return Result;
}

auto RandomColor() -> rgba
{
    constexpr rgba PAL[] = {
        0xFF7777FF,
        0x77FF77FF,
        0x7777FFFF,
        0x77FFFFFF,
    };

    return PAL[std::rand()%4];
}

auto IsSpaceNoLF(int c) -> bool
{
    return std::isspace(c) && c != '\n';
}

auto BufWordSeg(buffer Buf) -> text_segs
{
    buffer_cursor CurCurs = {};
    buffer_cursor TokCurs = {};
    buffer_cursor EndCurs = Buf.GetEndCursor();

    text_segs Result = {};
    Result.List = vec<text_seg>::Create();

    while (!buffer::CursorsEqual(CurCurs, EndCurs)) {
        while (!std::isspace(Buf.GetChar(CurCurs)))
            if (!Buf.TryMoveCursor(CurCurs, 1, 0))
                break;

        if (!buffer::CursorsEqual(CurCurs, TokCurs))
            Result.List.Append({{TokCurs, CurCurs}, RandomColor()});
        TokCurs = CurCurs;

        while (IsSpaceNoLF(Buf.GetChar(CurCurs)))
            if (!Buf.TryMoveCursor(CurCurs, 1, 0))
                break;

        if (!buffer::CursorsEqual(CurCurs, TokCurs))
            Result.List.Append({{TokCurs, CurCurs}, RandomColor()});
        TokCurs = CurCurs;

        if (Buf.GetChar(CurCurs) == '\n') {
            Buf.TryMoveCursor(CurCurs, 1, 0);
            TokCurs = CurCurs;
        }


    }

    if (!buffer::CursorsEqual(CurCurs, TokCurs))
        Result.List.Append({{TokCurs, CurCurs}, RandomColor()});

    return Result;
}

int GetCharWidth(resource_pack &Resources, str FontId, int Char)
{
    TTF_Font *Font = Resources.GetFont(FontId);
    assert(Font != nullptr);

    int Minx, Maxx, Miny, Maxy, Advance;
    TTF_GetGlyphMetrics(Font, Char, &Minx, &Maxx, &Miny, &Maxy, &Advance);

    return Advance;
}

vector2d GetTextSize(resource_pack &Resources, str FontId, str Text)
{
    TTF_Font *Font = Resources.GetFont(FontId);
    assert(Font != nullptr);

    if (Text.Size == 0)
    {
        return {0, TTF_GetFontSize(Font)};
    }

    int W;
    TTF_MeasureString(Font, Text.ToCStr(), Text.Size, 0, &W, nullptr);
    return {(float)W, TTF_GetFontSize(Font)};
}

static void GetVisibleLines(
    resource_pack &Resources,
    text_view_info &Info,
    i32 &From,
    i32 &To,
    f32 &Offset,
    f32 &LineHeight)
{
    TTF_Font *Font = Resources.GetFont(Info.FontId);

    LineHeight = TTF_GetFontSize(Font) * LINE_HEIGHT_SCALE;
    From       = Math::Max<i32>(floor(Info.Scroll / LineHeight), 0);
    To         = Math::Min<i32>(ceil((Info.Scroll + Info.ViewBox.h) / LineHeight), (Info.Buffer.LineCount-1));
    // if scroll < 0 we want to have offset more than LineHeight
    Offset     = Info.Scroll < 0 ? -Info.Scroll : -fmod(Info.Scroll, LineHeight);
}

static draw_info GetDrawInfo(text_view_info &Info, resource_pack &Resources)
{
    char LastNumber[32] = { 0 };
    snprintf(LastNumber, 32, "%03d\n", (int)Info.Buffer.LineCount);
    f32 NumberW = GetTextSize(Resources, Info.FontId, str::FromCStr(LastNumber)).x;
    f32 LinesStartX = NumberW + LINE_NUMBER_PADDING*3;

    rect TextViewBox = {};
    TextViewBox.x = LinesStartX + Info.ViewBox.x;
    TextViewBox.y = Info.ViewBox.y;
    TextViewBox.w = Info.ViewBox.w - LinesStartX;
    TextViewBox.h = Info.ViewBox.h;

    draw_info DrawInfo = {};
    DrawInfo.TextViewBox = TextViewBox;
    DrawInfo.NumberW = NumberW;
    GetVisibleLines(Resources, Info, DrawInfo.FromLine, DrawInfo.ToLine, DrawInfo.OffsetY, DrawInfo.LineHeight);

    return DrawInfo;
}

static void DrawTextAligned(
    graphics_builder &Builder,
    resource_pack &Resources,
    str FontId,
    str Text,
    rgba Color,
    rect Rect,
    f32 AlignX,
    f32 AlignY)
{
    vector2d Size = GetTextSize(Resources, FontId, Text);

    Rect.x += (Rect.w - Size.x)*AlignX;
    Rect.y += (Rect.h - Size.y)*AlignY;
    Rect.w = Size.x;
    Rect.h = Size.y;

    Builder.AddText(FontId, Text, Color, Rect);
}

cursor_scr MapCur2Scr(text_view_info &Info, resource_pack &Resources, draw_info DrawInfo, buffer_cursor Cursor)
{
    cursor_scr Result = {};
    Result.X = DrawInfo.TextViewBox.x;
    Result.Y0 = (-DrawInfo.FromLine + Cursor.Line) * DrawInfo.LineHeight + DrawInfo.TextViewBox.y + DrawInfo.OffsetY;
    Result.Y1 = Result.Y0 + DrawInfo.LineHeight;

    str Text = Info.Buffer.GetRange(Info.Buffer.GetPreRange(Cursor));
    Result.X += GetTextSize(Resources, Info.FontId, Text).x;
    free(Text.Data);

    return Result;
}

auto MapPoint2Cur(text_view_info &Info, resource_pack &Resources, draw_info DrawInfo, vector2d Point) -> option<buffer_cursor>
{
    if (!SDL_PointInRectFloat(&Point, &Info.ViewBox)) {
        return option<buffer_cursor>::no();
    }

    Point.x -= DrawInfo.TextViewBox.x;
    Point.y -= DrawInfo.TextViewBox.y;

    f32 ViewY = Point.y - DrawInfo.OffsetY + DrawInfo.FromLine * DrawInfo.LineHeight;
    f32 ViewX = 0;
    i32 LineY = ViewY / DrawInfo.LineHeight;
    i32 LineX = 0;

    if (LineY < 0 || LineY >= Info.Buffer.LineCount)
        return option<buffer_cursor>::no();

    // TODO: Maybe do a binary search.
    while (ViewX < Point.x && Info.Buffer.GetChar({LineY, LineX})) {
        ViewX += GetCharWidth(Resources, Info.FontId, Info.Buffer.GetChar({LineY, LineX}));
        LineX++;
    }

    return option<buffer_cursor>::ok({LineY, LineX});
}

f32 GetContentHeight(text_view_info &Info, resource_pack &Resources)
{
    i32 From, To;
    f32 LineHeight, Offset;
    GetVisibleLines(Resources, Info, From, To, Offset, LineHeight);

    return Info.Buffer.LineCount*LineHeight;
}

auto TxtDrawSeg(text_view_info &Info, graphics_builder &Builder, resource_pack &Resources, text_seg Seg, rect LineRec, f32 X) -> f32
{
    str SegStr = Info.Buffer.GetRange(Seg.Range);
    vector2d SegDm = GetTextSize(Resources, Info.FontId, SegStr);
    LineRec.x += X;
    DrawTextAligned(Builder, Resources, Info.FontId, SegStr, Seg.Color, LineRec, 0.0, 0.5);
    free(SegStr.Data);

    return SegDm.x; 
}

// needs sorted text_segs!
auto TxtFindLineSegIdx(text_segs &Segs, i32 Line) -> usz
{
    usz i = 0;
    while (i<Segs.List.Count() && Segs.List.Get(i)->Range.From.Line < Line)
        i++;

    return i;
}

void TxtViewDraw(text_view_info &Info, graphics_builder &Builder, resource_pack &Resources)
{
    draw_info DrawInfo = GetDrawInfo(Info, Resources);

    Builder.BeginClip(Info.ViewBox);

    Builder.AddRect(0xFFFFFF22, {Info.ViewBox.x + DrawInfo.NumberW + LINE_NUMBER_PADDING*2, Info.ViewBox.y, 1, Info.ViewBox.h});

    for (i32 l = DrawInfo.FromLine; l <= DrawInfo.ToLine; l++) {
        // Draw line number
        f32 X = Info.ViewBox.x + LINE_NUMBER_PADDING;
        f32 Y = (l-DrawInfo.FromLine) * DrawInfo.LineHeight + DrawInfo.OffsetY + Info.ViewBox.y;
        f32 W = DrawInfo.NumberW;
        f32 H = DrawInfo.LineHeight;

        char LineNumBuf[32];
        SDL_itoa(l + 1, LineNumBuf, 10);
        str LineStr = str::FromCStr(LineNumBuf);

        DrawTextAligned(Builder, Resources, Info.FontId, LineStr, 0xFFFFFFAA, {X, Y, W, H}, 1.0, 0.5);
    }
    
    if (Info.Segs->List.Count() > 0) {
        usz SegIdx = TxtFindLineSegIdx(*Info.Segs, DrawInfo.FromLine);
        if (SegIdx < Info.Segs->List.Count()) {
            text_seg Seg = *Info.Segs->List.Get(SegIdx);
            f32 X = 0;
            while (Seg.Range.From.Line <= DrawInfo.ToLine) {
                // Draw text
                f32 Y = (Seg.Range.From.Line-DrawInfo.FromLine) * DrawInfo.LineHeight + DrawInfo.OffsetY + DrawInfo.TextViewBox.y;
                f32 W = DrawInfo.TextViewBox.w;
                f32 H = DrawInfo.LineHeight;

                rect LineRec = {DrawInfo.TextViewBox.x, Y, W, H};

                X += TxtDrawSeg(Info, Builder, Resources, Seg, LineRec, X);
                SegIdx++;
                if (SegIdx >= Info.Segs->List.Count()) {
                    break;
                }
                i32 LastLine = Seg.Range.From.Line;
                Seg = *Info.Segs->List.Get(SegIdx);
                if (Seg.Range.From.Line != LastLine) {
                    X = 0;
                }
            }
        }
    }

    cursor_scr CursorScr = MapCur2Scr(Info, Resources, DrawInfo, Info.Cursor);

    Builder.AddRect(0x8888FFFF, {CursorScr.X, CursorScr.Y0, 2, CursorScr.Y1-CursorScr.Y0});

    Builder.EndClip();
}

option<buffer_cursor> TxtViewMap(text_view_info &Info, resource_pack &Resources, vector2d Point)
{
    draw_info DrawInfo = GetDrawInfo(Info, Resources);
    return MapPoint2Cur(Info, Resources, DrawInfo, Point);
}