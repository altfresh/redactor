#include "TextEngine.hpp"
#include "Basics/Defines.hpp"
#include "Gfx/ResourcePack.hpp"
#include <cctype>

#define LINE_BUFFER_SIZE  (1<<16)
#define LINE_HEIGHT_SCALE   1.5
#define LINE_NUMBER_PADDING 10

struct CursorScr
{
  F32 x, y0, y1;
};

struct DrawInfo
{
  I32 line_from;
  I32 line_to;
  F32 offset_y;
  F32 line_height;

  F32 number_w;
  rect text_view_box;
};

struct BufferRangeIter
{
  Buffer *buffer;
  BufferRange range;
  I32 line;
};

auto BriBegin(BufferRange range, Buffer &buffer) -> BufferRangeIter
{
  BufferRangeIter result = {};
  result.buffer = &buffer;
  result.range = range;
  result.line = range.from.line;
  return result;
}

auto BriGoing(BufferRangeIter &bri) -> bool
{
  return bri.line <= bri.range.to.line;
}

auto BriNext(BufferRangeIter &bri) -> BufferRange
{
  BufferRange result;

  if (bri.line > bri.range.to.line)
    return {};

  if (bri.line == bri.range.from.line)
    result = bri.buffer->GetPostRange(bri.range.from);
  else if (bri.line == bri.range.from.line)
    result = bri.buffer->GetPreRange(bri.range.to);
  else
    result = bri.buffer->GetPostRange({bri.line, 0});

  bri.line++;

  return result;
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

auto BufWordSeg(Buffer Buf) -> TextSegs
{
  BufferCurs cur_curs = {};
  BufferCurs tok_curs = {};
  BufferCurs end_curs = Buf.GetEndCursor();

  TextSegs result = {};
  result.list = Vec<TextSeg>::Create();

  while (!Buffer::CursorsEqual(cur_curs, end_curs)) {
    while (!std::isspace(Buf.GetChar(cur_curs)))
      if (!Buf.TryMoveCursor(cur_curs, 1, 0))
        break;

    if (!Buffer::CursorsEqual(cur_curs, tok_curs))
      result.list.Append({{tok_curs, cur_curs}, RandomColor()});
    tok_curs = cur_curs;

    while (IsSpaceNoLF(Buf.GetChar(cur_curs)))
      if (!Buf.TryMoveCursor(cur_curs, 1, 0))
        break;

    if (!Buffer::CursorsEqual(cur_curs, tok_curs))
      result.list.Append({{tok_curs, cur_curs}, RandomColor()});
    tok_curs = cur_curs;

    if (Buf.GetChar(cur_curs) == '\n') {
      Buf.TryMoveCursor(cur_curs, 1, 0);
      tok_curs = cur_curs;
    }


  }

  if (!Buffer::CursorsEqual(cur_curs, tok_curs))
    result.list.Append({{tok_curs, cur_curs}, RandomColor()});

  return result;
}

int GetCharWidth(ResourcePack &res, Str font_id, U32 chr)
{
  TTF_Font *font = res.GetFont(font_id);
  assert(font != nullptr);

  int min_x, max_x, min_y, max_y, advance;
  TTF_GetGlyphMetrics(font, chr, &min_x, &max_x, &min_y, &max_y, &advance);

  return advance;
}

Vector2d GetTextSize(ResourcePack &res, Str font_id, Str text)
{
  TTF_Font *font = res.GetFont(font_id);
  assert(font != nullptr);

  if (text.size == 0) {
    return {0, TTF_GetFontSize(font)};
  }

  int w;
  TTF_MeasureString(font, text.ToCStr(), text.size, 0, &w, nullptr);
  return {(float)w, TTF_GetFontSize(font)};
}

static void GetVisibleLines(
  ResourcePack &res,
  TextViewInfo &info,
  I32 &from,
  I32 &to,
  F32 &offset,
  F32 &line_height)
{
  TTF_Font *font = res.GetFont(info.font_id);

  line_height = TTF_GetFontSize(font) * LINE_HEIGHT_SCALE;
  from     = Math::Max<I32>(floor(info.scroll / line_height), 0);
  to     = Math::Min<I32>(ceil((info.scroll + info.view_box.h) / line_height), (info.buffer.line_count-1));
  // if scroll < 0 we want to have offset more than LineHeight
  offset   = info.scroll < 0 ? -info.scroll : -fmod(info.scroll, line_height);
}

static DrawInfo GetDrawInfo(TextViewInfo &info, ResourcePack &res)
{
  char last_number[32] = { 0 };
  snprintf(last_number, 32, "%03d\n", (int)info.buffer.line_count);
  F32 number_w = GetTextSize(res, info.font_id, Str::FromCStr(last_number)).x;
  F32 lines_start_x = number_w + LINE_NUMBER_PADDING*3;

  rect text_view_box = {};
  text_view_box.x = lines_start_x + info.view_box.x;
  text_view_box.y = info.view_box.y;
  text_view_box.w = info.view_box.w - lines_start_x;
  text_view_box.h = info.view_box.h;

  DrawInfo draw_info = {};
  draw_info.text_view_box = text_view_box;
  draw_info.number_w = number_w;
  GetVisibleLines(res, info, draw_info.line_from, draw_info.line_to, draw_info.offset_y, draw_info.line_height);

  return draw_info;
}

static void DrawTextAligned(
  GfxBuilder &gfx,
  ResourcePack &res,
  Str font_id,
  Str text,
  rgba color,
  rect rect,
  F32 align_x,
  F32 align_y)
{
  Vector2d size = GetTextSize(res, font_id, text);

  rect.x += (rect.w - size.x)*align_x;
  rect.y += (rect.h - size.y)*align_y;
  rect.w = size.x;
  rect.h = size.y;

  gfx.AddText(font_id, text, color, rect);
}

CursorScr MapCur2Scr(TextViewInfo &info, ResourcePack &res, DrawInfo draw_info, BufferCurs cursor)
{
  CursorScr result = {};
  result.x = draw_info.text_view_box.x;
  result.y0 = (-draw_info.line_from + cursor.line) * draw_info.line_height + draw_info.text_view_box.y + draw_info.offset_y;
  result.y1 = result.y0 + draw_info.line_height;

  Str text = info.buffer.GetRange(info.buffer.GetPreRange(cursor));
  result.x += GetTextSize(res, info.font_id, text).x;
  free(text.data);

  return result;
}

auto MapPoint2Cur(TextViewInfo &info, ResourcePack &res, DrawInfo draw_info, Vector2d point) -> Option<BufferCurs>
{
  if (!SDL_PointInRectFloat(&point, &info.view_box)) {
    return Option<BufferCurs>::No();
  }

  point.x -= draw_info.text_view_box.x;
  point.y -= draw_info.text_view_box.y;

  F32 view_y = point.y - draw_info.offset_y + draw_info.line_from * draw_info.line_height;
  F32 view_x = 0;
  I32 line_y = view_y / draw_info.line_height;
  I32 line_x = 0;

  if (line_y < 0 || line_y >= info.buffer.line_count)
    return Option<BufferCurs>::No();

  // TODO: Maybe do a binary search.
  while (view_x < point.x && info.buffer.GetChar({line_y, line_x})) {
    view_x += GetCharWidth(res, info.font_id, info.buffer.GetChar({line_y, line_x}));
    line_x++;
  }

  return Option<BufferCurs>::Ok({line_y, line_x});
}

F32 GetContentHeight(TextViewInfo &info, ResourcePack &res)
{
  I32 from, to;
  F32 line_height, offset;
  GetVisibleLines(res, info, from, to, offset, line_height);

  return info.buffer.line_count*line_height;
}

auto TxtDrawSeg(TextViewInfo &info, GfxBuilder &gfx, ResourcePack &res, TextSeg seg, rect line_rect, F32 x) -> F32
{
  Str seg_str = info.buffer.GetRange(seg.range);
  Vector2d seg_dm = GetTextSize(res, info.font_id, seg_str);
  line_rect.x += x;
  DrawTextAligned(gfx, res, info.font_id, seg_str, seg.color, line_rect, 0.0, 0.5);
  free(seg_str.data);

  return seg_dm.x; 
}

// needs sorted TextSegs!
auto TxtFindLineSegIdx(TextSegs &segs, I32 line) -> UZ
{
  UZ i = 0;
  while (i<segs.list.Count() && segs.list.Get(i)->range.from.line < line)
    i++;

  return i;
}

void TxtViewDraw(TextViewInfo &info, GfxBuilder &gfx, ResourcePack &res)
{
  DrawInfo draw_info = GetDrawInfo(info, res);

  gfx.BeginClip(info.view_box);

  gfx.AddRect(0xFFFFFF22, {info.view_box.x + draw_info.number_w + LINE_NUMBER_PADDING*2, info.view_box.y, 1, info.view_box.h});

  for (I32 l = draw_info.line_from; l <= draw_info.line_to; l++) {
    // Draw line number
    F32 x = info.view_box.x + LINE_NUMBER_PADDING;
    F32 y = (l-draw_info.line_from) * draw_info.line_height + draw_info.offset_y + info.view_box.y;
    F32 w = draw_info.number_w;
    F32 h = draw_info.line_height;

    char line_num_buf[32];
    SDL_itoa(l + 1, line_num_buf, 10);
    Str line_str = Str::FromCStr(line_num_buf);

    DrawTextAligned(gfx, res, info.font_id, line_str, 0xFFFFFFAA, {x, y, w, h}, 1.0, 0.5);
  }
  
  if (info.segs->list.Count() > 0) {
    UZ seg_idx = TxtFindLineSegIdx(*info.segs, draw_info.line_from);
    if (seg_idx < info.segs->list.Count()) {
      TextSeg seg = *info.segs->list.Get(seg_idx);
      F32 x = 0;
      while (seg.range.from.line <= draw_info.line_to) {
        // Draw text
        F32 y = (seg.range.from.line-draw_info.line_from) * draw_info.line_height + draw_info.offset_y + draw_info.text_view_box.y;
        F32 w = draw_info.text_view_box.w;
        F32 h = draw_info.line_height;

        rect line_rect = {draw_info.text_view_box.x, y, w, h};

        x += TxtDrawSeg(info, gfx, res, seg, line_rect, x);
        seg_idx++;
        if (seg_idx >= info.segs->list.Count()) {
          break;
        }
        I32 last_line = seg.range.from.line;
        seg = *info.segs->list.Get(seg_idx);
        if (seg.range.from.line != last_line) {
          x = 0;
        }
      }
    }
  }

  CursorScr cursor_scr = MapCur2Scr(info, res, draw_info, info.cursor);

  gfx.AddRect(0x8888FFFF, {cursor_scr.x, cursor_scr.y0, 2, cursor_scr.y1-cursor_scr.y0});

  gfx.EndClip();
}

Option<BufferCurs> TxtViewMap(TextViewInfo &info, ResourcePack &res, Vector2d point)
{
  DrawInfo draw_info = GetDrawInfo(info, res);
  return MapPoint2Cur(info, res, draw_info, point);
}