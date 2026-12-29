#include "TextEngine.hpp"
#include "TextEngine/MdTableParser.hpp"
#include "TextEngine/MergeConflict.hpp"
#include "TextEngine/ReviewHunks.hpp"
#include "TextEngine/SpellChecker.hpp"
#include "TextEngine/Tabs.hpp"
#include "LSP/LspClient.hpp"
#include "Gfx/ResourcePack.hpp"
#include "Doctor/Doctor.hpp"
#include "UI/Theme.hpp"
#include <optional>
#include <cassert>
#include <cmath>
#include <unordered_map>
#include <algorithm>
#include <span>

#define LINE_HEIGHT_SCALE   1.5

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
  Rect text_view_box;
};

int GetCharWidth(ResourcePack &res, std::string_view font_id, U32 chr)
{
  TTF_Font *font = res.GetFont(font_id);
  if (!font) return 8;

  int min_x, max_x, min_y, max_y, advance = 8;
  TTF_GetGlyphMetrics(font, chr, &min_x, &max_x, &min_y, &max_y, &advance);

  return advance;
}

#include "TextEngine/FoldDetector.hpp"
#include <set>

// Returns true if `line` is inside a collapsed fold (i.e. should be hidden).
// The start_line of a fold is always visible (it shows the chevron + first line).
static bool IsLineFolded(const TextViewInfo &info, I32 line)
{
  // Called for every visible line, several times a frame: nothing folded (the
  // usual case) answers at once, and the set is only asked about the ranges
  // the line is in.
  if (!info.fold_ranges || !info.folded_lines || info.folded_lines->empty()) return false;
  for (const auto &fr : *info.fold_ranges) {
    if (line > fr.start_line && line <= fr.end_line && info.folded_lines->count(fr.start_line))
      return true;
  }
  return false;
}

// Returns true if line starts a fold block
static bool IsFoldStart(const TextViewInfo &info, I32 line)
{
  if (!info.fold_ranges) return false;
  for (const auto &fr : *info.fold_ranges) {
    if (fr.start_line == line) return true;
  }
  return false;
}

// Returns true if `line` falls inside a merge conflict marker block (markers
// included), so the gutter can flag it regardless of the git-diff-vs-HEAD
// gutter_diffs strip, which a conflicted file's contents would otherwise
// just paint as one big MODIFIED block.
static bool IsConflictLine(const TextViewInfo &info, I32 line)
{
  if (!info.conflict_blocks) return false;
  for (const auto &blk : *info.conflict_blocks) {
    if (blk.Contains(line)) return true;
  }
  return false;
}


// Kind of the review hunk side `line` is in, or -1 outside any hunk.
static int ReviewSideKindAt(const TextViewInfo &info, I32 line)
{
  if (!info.review_hunks) return -1;
  for (const auto &h : *info.review_hunks) {
    int side = h.SideAt(line);
    if (side >= 0) return (int)h.sides[side].kind;
  }
  return -1;
}

static Rgba ReviewSideColor(int kind)
{
  switch ((HunkSideKind)kind) {
  case HunkSideKind::ORIGINAL: return 0xE5534BFF;
  case HunkSideKind::PROPOSED: return 0x28A745FF;
  case HunkSideKind::OURS:     return 0x28A745FF;
  case HunkSideKind::THEIRS:   return 0x388BFDFF;
  case HunkSideKind::BASE:     return 0x8B949EFF;
  case HunkSideKind::MARKER:   return 0xFFA500FF; // same orange as before hunks
  }
  return 0x888888FF;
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
  F32 font_sz = font ? TTF_GetFontSize(font) : 16.0f;
  if (font_sz <= 0.0f) font_sz = 16.0f;

  line_height = font_sz * LINE_HEIGHT_SCALE;
  from     = Math::Max<I32>(floor(info.scroll / line_height), 0);
  to     = Math::Min<I32>(ceil((info.scroll + info.view_box.h) / line_height), (info.buffer.lines.size()-1));
  // if scroll < 0 we want to have offset more than LineHeight
  offset   = info.scroll < 0 ? -info.scroll : -fmod(info.scroll, line_height);
}

static DrawInfo GetDrawInfo(TextViewInfo &info, ResourcePack &res)
{
  char last_number[32] = { 0 };
  snprintf(last_number, 32, "%03d\n", (int)info.buffer.lines.size());
  F32 number_w = GetTextSize(res, info.font_id, last_number).x;
  F32 lines_start_x = BREAKPOINT_COLUMN_W + FOLD_COLUMN_W + number_w + LINE_NUMBER_PADDING*3;

  Rect text_view_box = {};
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
  std::string_view font_id,
  std::string_view text,
  Rgba color,
  Rect rect,
  F32 align_x,
  F32 align_y)
{
  Vector2f size = GetTextSize(res, font_id, text);

  rect.x += (rect.w - size.x)*align_x;
  rect.y += (rect.h - size.y)*align_y;
  rect.w = size.x;
  rect.h = size.y;

  gfx.AddText(font_id, text, color, rect);
}

static bool TxtIsLong(const TextViewInfo &info, I32 l);
static F32 TxtCellWidth(const TextViewInfo &info, ResourcePack &res);
static F32 TxtCachedLineWidth(const TextViewInfo &info, ResourcePack &res, I32 l, const void *font, F32 font_size, F32 cell_w);

static std::vector<WrapRow> BuildWrapRows(TextViewInfo &info, ResourcePack &res, F32 max_w, F32 line_height)
{
  std::vector<WrapRow> rows;
  F32 current_y = 0;
  TTF_Font *font = res.GetFont(info.font_id);
  F32 font_size = font ? TTF_GetFontSize(font) : 0.0f;
  F32 cell_w = TxtCellWidth(info, res);

  for (I32 l = 0; l < (I32)info.buffer.lines.size(); l++) {
    if (info.word_wrap && max_w > 50.0f && (info.large_file || TxtIsLong(info, l)) &&
        TxtCachedLineWidth(info, res, l, font, font_size, cell_w) > max_w) {
      // In cells, as many as fit a row, with no looking for a break: that
      // measures every character of the line (of every line, in a large file).
      I32 len = (I32)info.buffer.lines[l].length;
      I32 per_row = Math::Max(1, (I32)(max_w / Math::Max(cell_w, 1.0f)));
      for (I32 start_col = 0; start_col < len; start_col += per_row) {
        rows.push_back(WrapRow{.logical_line = l, .start_col = start_col, .end_col = Math::Min(start_col + per_row, len), .y = current_y});
        current_y += line_height;
      }
      continue;
    }
    I32 len = info.buffer.LineLength(l);
    // A line that fits is one row. Its width is kept on the line (as for the
    // widest-line scan), so after an edit only the lines it touched are
    // measured again, not every character of every line.
    if (len == 0 || !info.word_wrap || max_w <= 50.0f || TxtCachedLineWidth(info, res, l, font, font_size, cell_w) <= max_w) {
      rows.push_back(WrapRow{
        .logical_line = l,
        .start_col = 0,
        .end_col = len,
        .y = current_y
      });
      current_y += line_height;
      continue;
    }

    // The expanded line: a row's width is a slice of it, and stops stay
    // counted from the line's start on every row.
    std::vector<UZ> starts;
    std::string shown = TabsExpand(info.buffer.lines[l].data, 0, res.tab_width, &starts);
    std::string_view shown_sv = shown;

    I32 start_col = 0;
    while (start_col < len) {
      I32 end_col = start_col;
      I32 last_break_col = -1;

      while (end_col < len) {
        UZ from = starts[start_col];
        F32 w = GetTextSize(res, info.font_id, shown_sv.substr(from, starts[end_col + 1] - from)).x;
        if (w > max_w && end_col > start_col) {
          break;
        }
        int ch = info.buffer.GetChar({l, end_col});
        if (ch == ' ' || ch == '\t' || ch == '-' || ch == '/' || ch == '.' || ch == ',') {
          last_break_col = end_col + 1;
        }
        end_col++;
      }

      if (end_col < len && last_break_col > start_col && last_break_col <= end_col) {
        end_col = last_break_col;
      }
      if (end_col <= start_col) {
        end_col = start_col + 1;
      }

      rows.push_back(WrapRow{
        .logical_line = l,
        .start_col = start_col,
        .end_col = end_col,
        .y = current_y
      });
      current_y += line_height;
      start_col = end_col;
    }
  }

  return rows;
}

// The rows (in order of y) that show in a view `h` high scrolled to `scroll`.
static auto TxtVisibleRows(const std::vector<WrapRow> &rows, F32 scroll, F32 h, F32 line_height) -> std::span<const WrapRow>
{
  auto first = std::lower_bound(rows.begin(), rows.end(), scroll, [&](const WrapRow &row, F32 y) { return row.y + line_height < y; });
  auto last = std::upper_bound(first, rows.end(), scroll + h, [](F32 y, const WrapRow &row) { return y < row.y; });
  return {first, last};
}

// Columns [from, to) of line `l` as drawn: tabs expanded to the stops they
// reach on the line. Measuring this gives the range's width on screen.
// A part of a line as it's shown: tabs expanded. Most lines have no tab, and
// those are viewed in place in the buffer rather than copied, as this runs
// for every piece of text drawn or measured.
struct TxtShown
{
  std::string_view in_line;
  std::string expanded;
  bool has_tabs = false;

  operator std::string_view() const { return this->has_tabs ? std::string_view(this->expanded) : this->in_line; }
};

static auto TxtShownText(const Buffer &buf, I32 tab_width, I32 l, I32 from, I32 to) -> TxtShown
{
  TxtShown shown;
  if (l < 0 || l >= (I32)buf.lines.size()) return shown;
  shown.in_line = buf.GetLineText(l, from, to);
  const std::string &line = buf.lines[l].data;
  // Skip walking the line up to `from` when the part has no tab (tabs before
  // it don't change it). Only the part is searched: the line may be long.
  if (shown.in_line.find('\t') == std::string::npos) return shown;
  shown.has_tabs = true;
  shown.expanded = TabsExpand(shown.in_line, TabsVisualColumn(line, from, tab_width), tab_width);
  return shown;
}

// Lines longer than this (bytes) are measured in cells of the font, every
// character one (a tab its span), and drawn only where they're on screen:
// shaping a whole one took seconds, and drawing it sent it all off screen.
static constexpr UZ TXT_LONG_LINE = 4096;

static bool TxtIsLong(const TextViewInfo &info, I32 l)
{
  return l >= 0 && l < (I32)info.buffer.lines.size() && info.buffer.lines[l].data.size() > TXT_LONG_LINE;
}

// One cell of the font, measured over many characters: one alone is rounded
// to a whole pixel, and a column count times that drifts from the text.
static F32 TxtCellWidth(const TextViewInfo &info, ResourcePack &res)
{
  static const std::string cells(64, 'M');
  return GetTextSize(res, info.font_id, cells).x / 64.0f;
}

// TabsVisualColumn, without walking the characters when they are one byte
// each and none before `col` is a tab.
static I32 TxtVisualColumn(const TextViewInfo &info, ResourcePack &res, I32 l, I32 col)
{
  const BufferLine &line = info.buffer.lines[l];
  col = Math::Clamp<I32>(col, 0, (I32)line.data.size());
  if (line.length == line.data.size() && std::string_view(line.data).substr(0, col).find('\t') == std::string::npos) {
    return col;
  }
  return TabsVisualColumn(line.data, col, res.tab_width);
}

// The width of columns [from, to) of line `l` as drawn: measured, or counted
// in cells on a long line.
static F32 TxtWidth(const TextViewInfo &info, ResourcePack &res, I32 l, I32 from, I32 to)
{
  if (!TxtIsLong(info, l)) return GetTextSize(res, info.font_id, TxtShownText(info.buffer, res.tab_width, l, from, to)).x;
  return (TxtVisualColumn(info, res, l, to) - TxtVisualColumn(info, res, l, from)) * TxtCellWidth(info, res);
}

// The column of long line `l` nearest `x` pixels from its start.
static I32 TxtLongColumnAt(const TextViewInfo &info, ResourcePack &res, I32 l, F32 x)
{
  const BufferLine &line = info.buffer.lines[l];
  I32 vcol = Math::Max(0, (I32)std::round(x / Math::Max(TxtCellWidth(info, res), 1.0f)));
  if (line.length == line.data.size() && line.data.find('\t') == std::string::npos) {
    return Math::Min(vcol, (I32)line.data.size());
  }
  return TabsColumnAtVisual(line.data, vcol, res.tab_width);
}

// The width of line `l` as drawn, in `font` at `font_size`, kept on the line
// until Buffer changes it (see BufferLine::width). In a large file, or for a
// long line, counted in cells of `cell_w`: shaping a million lines, or one of
// megabytes, takes seconds.
static F32 TxtCachedLineWidth(const TextViewInfo &info, ResourcePack &res, I32 l, const void *font, F32 font_size, F32 cell_w)
{
  BufferLine &line = info.buffer.lines[l];
  if (line.width < 0 || line.width_font != font || line.width_font_size != font_size || line.width_tab_width != res.tab_width) {
    if (info.large_file || line.data.size() > TXT_LONG_LINE) {
      line.width = TxtVisualColumn(info, res, l, (I32)line.data.size()) * cell_w;
    } else if (line.data.find('\t') == std::string::npos) {
      line.width = GetTextSize(res, info.font_id, line.data).x;
    } else {
      line.width = GetTextSize(res, info.font_id, TabsExpand(line.data, 0, res.tab_width)).x;
    }
    line.width_font = font;
    line.width_font_size = font_size;
    line.width_tab_width = res.tab_width;
  }
  return line.width;
}

static
CursorScr MapCur2Scr(TextViewInfo &info, ResourcePack &res, DrawInfo draw_info, BufferCurs cursor)
{
  CursorScr result = {};

  if (!info.word_wrap) {
    result.x = draw_info.text_view_box.x - info.scroll_x;
    result.y0 = (-draw_info.line_from + cursor.line) * draw_info.line_height + draw_info.text_view_box.y + draw_info.offset_y;
    result.y1 = result.y0 + draw_info.line_height;

    result.x += TxtWidth(info, res, cursor.line, 0, cursor.column);
    return result;
  }

  // The first row of the cursor's line that reaches its column (rows are in
  // text order: no going through all of them for each cursor drawn).
  const auto &rows = info.GetWrapRows(res, draw_info.text_view_box.w, draw_info.line_height);
  auto row = std::lower_bound(rows.begin(), rows.end(), cursor, [](const WrapRow &r, BufferCurs c) {
    return r.logical_line < c.line || (r.logical_line == c.line && r.end_col < c.column);
  });
  if (row != rows.end() && row->logical_line == cursor.line && cursor.column >= row->start_col) {
    result.y0 = row->y - info.scroll + draw_info.text_view_box.y;
    result.y1 = result.y0 + draw_info.line_height;
    result.x = draw_info.text_view_box.x + TxtWidth(info, res, cursor.line, row->start_col, cursor.column);
    return result;
  }

  result.x = draw_info.text_view_box.x;
  result.y0 = (-draw_info.line_from + cursor.line) * draw_info.line_height + draw_info.text_view_box.y + draw_info.offset_y;
  result.y1 = result.y0 + draw_info.line_height;
  return result;
}

static
auto MapPoint2Cur(TextViewInfo &info, ResourcePack &res, DrawInfo draw_info, Vector2f point) -> CursorMappingResult
{
  SDL_FPoint sdl_point = point;
  bool is_out_of_bounds = false;
  if (!SDL_PointInRectFloat(&sdl_point, &info.view_box)) {
    is_out_of_bounds = true;
  }

  if (info.word_wrap) {
    const auto &rows = info.GetWrapRows(res, draw_info.text_view_box.w, draw_info.line_height);
    F32 target_y = point.y - draw_info.text_view_box.y + info.scroll;
    F32 target_x = point.x - draw_info.text_view_box.x;

    for (const WrapRow &row : TxtVisibleRows(rows, target_y, 0, draw_info.line_height)) {
      if (target_y >= row.y && target_y < row.y + draw_info.line_height) {
        if (TxtIsLong(info, row.logical_line)) {
          F32 row_x = TxtWidth(info, res, row.logical_line, 0, row.start_col);
          I32 col = TxtLongColumnAt(info, res, row.logical_line, row_x + target_x);
          return {is_out_of_bounds, BufferCurs{row.logical_line, Math::Clamp(col, row.start_col, row.end_col)}};
        }
        std::vector<UZ> starts;
        std::string shown = TabsExpand(info.buffer.lines[row.logical_line].data, 0, res.tab_width, &starts);
        std::string_view shown_sv = shown;
        UZ row_from = starts[row.start_col];
        I32 seg_len = row.end_col - row.start_col;
        F32 prev_w = 0;
        for (I32 i = 0; i < seg_len; i++) {
          F32 w = GetTextSize(res, info.font_id, shown_sv.substr(row_from, starts[row.start_col + i + 1] - row_from)).x;
          if (prev_w + (w - prev_w) / 2.0f >= target_x) {
            return {is_out_of_bounds, BufferCurs{row.logical_line, row.start_col + i}};
          }
          prev_w = w;
        }
        return {is_out_of_bounds, BufferCurs{row.logical_line, row.end_col}};
      }
    }

    if (!rows.empty()) {
      if (target_y < 0) {
        return {true, BufferCurs{0, 0}};
      } else {
        const auto &last = rows.back();
        return {true, BufferCurs{last.logical_line, last.end_col}};
      }
    }
  }

  point.x -= draw_info.text_view_box.x;
  point.x += info.scroll_x;
  point.y -= draw_info.text_view_box.y;

  F32 view_y = point.y - draw_info.offset_y + draw_info.line_from * draw_info.line_height;
  I32 line_y = view_y / draw_info.line_height;
  I32 line_x = 0;

  if (info.buffer.lines.size() == 0) {
    return {true, BufferCurs{0, 0}};
  }

  if (line_y < 0) {
    line_y = 0;
    is_out_of_bounds = true;
  } else if (line_y >= (I32)info.buffer.lines.size()) {
    line_y = info.buffer.lines.size() - 1;
    is_out_of_bounds = true;
  }

  if (TxtIsLong(info, line_y)) {
    line_x = TxtLongColumnAt(info, res, line_y, point.x);
  } else {
    // Measure prefixes of the expanded line: the column i ends at starts[i + 1].
    std::vector<UZ> starts;
    std::string shown = TabsExpand(info.buffer.lines[line_y].data, 0, res.tab_width, &starts);
    std::string_view shown_sv = shown;
    I32 len = (I32)starts.size() - 1;
    F32 prev_w = 0;
    while (line_x < len) {
      F32 w = GetTextSize(res, info.font_id, shown_sv.substr(0, starts[line_x + 1])).x;
      if (prev_w + (w - prev_w) / 2.0f >= point.x) break;
      prev_w = w;
      line_x++;
    }
  }

  return {is_out_of_bounds, BufferCurs{line_y, line_x}};
}

F32 GetContentHeight(TextViewInfo &info, ResourcePack &res)
{
  DrawInfo draw_info = GetDrawInfo(info, res);
  if (info.word_wrap) {
    const auto &rows = info.GetWrapRows(res, draw_info.text_view_box.w, draw_info.line_height);
    return rows.size() * draw_info.line_height;
  }

  return info.buffer.lines.size() * draw_info.line_height;
}

// The styled face for a run's weight/shape. Only the code font ships bold/italic
// variants (registered in RedactorWindow), and only when a real or faux face
// loaded; every other view, and the regular style, uses the base font. Measuring
// and drawing in the same face keeps a line's segments aligned.
static std::string_view _TxtSegFont(ResourcePack &res, std::string_view base, U8 style)
{
  if (style == 0 || base != "font.code") return base;
  const char *variant =
      (style & kSegStyleBold) && (style & kSegStyleItalic) ? "font.code.bold_italic"
    : (style & kSegStyleBold)                              ? "font.code.bold"
    : (style & kSegStyleItalic)                            ? "font.code.italic"
    :                                                         nullptr;
  if (variant && res.GetFont(variant)) return variant;
  return base;
}

auto TxtDrawSeg(TextViewInfo &info, GfxBuilder &gfx, ResourcePack &res, TextSeg seg, Rect line_rect, F32 x) -> F32
{
  I32 l = seg.range.from.line;
  I32 to = seg.range.to.line == l ? seg.range.to.column : (I32)info.buffer.LineLength(l);
  TxtShown seg_str = TxtShownText(info.buffer, res.tab_width, l, seg.range.from.column, to);
  std::string_view font = _TxtSegFont(res, info.font_id, seg.style);
  Vector2f seg_dm = GetTextSize(res, font, seg_str);
  line_rect.x += x;
  DrawTextAligned(gfx, res, font, seg_str, seg.color, line_rect, 0.0, 0.5);

  return seg_dm.x;
}

// needs sorted TextSegs!
auto TxtFindLineSegIdx(const std::vector<TextSeg> &segs, I32 line) -> UZ
{
  UZ i = 0;
  while (i < segs.size() && segs[i].range.from.line < line)
    i++;

  return i;
}

auto GetPretextSize(const TextViewInfo &info, ResourcePack &res, BufferCurs at) -> Vector2f
{
  return {TxtWidth(info, res, at.line, 0, at.column), 0};
}

// Measure column widths for an embedded MD table
static auto MdTableMeasureCols(
  const MdTableBlock &block,
  ResourcePack &res,
  std::string_view font_id,
  F32 cell_pad) -> std::vector<F32>
{
  std::vector<F32> col_widths(block.table.cols, 0.0f);
  for (int row = 0; row < block.table.rows; row++) {
    for (int col = 0; col < block.table.cols; col++) {
      std::string val = block.table.Get(col, row);
      F32 w = GetTextSize(res, font_id, val).x + cell_pad * 2;
      if (w > col_widths[col]) col_widths[col] = w;
    }
  }
  return col_widths;
}

// The tables drawn as tables, by line: line -> index into md_tables. A
// table the cursor or selection is in shows as its source instead, to edit.
static auto MdDrawnTableLines(const TextViewInfo &info) -> std::unordered_map<I32, int>
{
  std::unordered_map<I32, int> result;
  if (!info.md_tables) return result;
  auto touches = [](const MdTableBlock &tb, BufferCurs a, BufferCurs b) {
    I32 from = std::min(a.line, b.line), to = std::max(a.line, b.line);
    return from <= tb.end_line && to >= tb.start_line;
  };
  for (int ti = 0; ti < (int)info.md_tables->size(); ti++) {
    const MdTableBlock &tb = (*info.md_tables)[ti];
    bool editing = touches(tb, info.cursor_a, info.cursor_b);
    if (info.extra_cursors) {
      for (const CursorPair &cp : *info.extra_cursors) {
        editing = editing || touches(tb, cp.active, cp.anchor);
      }
    }
    if (editing) continue;
    for (I32 tl = tb.start_line; tl <= tb.end_line; tl++) {
      result[tl] = ti;
    }
  }
  return result;
}

// Draw an embedded MD table starting at (x, y) within the text clip area
static auto DrawMdTable(
  GfxBuilder &gfx,
  ResourcePack &res,
  std::string_view font_id,
  const MdTableBlock &block,
  F32 x,
  F32 y,
  F32 line_height) -> void
{
  const F32 cell_pad        = 8.0f;
  const Rgba col_border     = Th(0x444444FF);
  const Rgba col_header_bg  = Th(0x2A3A4AFF);
  const Rgba col_cell_bg    = Th(0x1E2A34FF);
  const Rgba col_alt_bg     = Th(0x223040FF);
  const Rgba col_header_txt = Th(0xFFFFFFFF);
  const Rgba col_cell_txt   = Th(0xEEEEEEFF);

  auto col_widths = MdTableMeasureCols(block, res, font_id, cell_pad);

  // One line slot per source line, so the lines around the table, the
  // gutter and the cursor keep their places: the header row spans its own
  // line and the |---| separator's, each data row sits on its own line.
  for (int row = 0; row < block.table.rows; row++) {
    bool is_header = (row == 0);
    F32 cx = x;
    F32 cy = is_header ? y : y + (row + 1) * line_height;
    F32 row_h = is_header ? 2 * line_height : line_height;

    for (int col = 0; col < block.table.cols; col++) {
      F32 cw = col_widths[col];
      Rect cell_rect = { cx, cy, cw, row_h };

      if (is_header) {
        gfx.AddRect(col_header_bg, cell_rect);
      } else if (row % 2 == 0) {
        gfx.AddRect(col_cell_bg, cell_rect);
      } else {
        gfx.AddRect(col_alt_bg, cell_rect);
      }
      gfx.AddRectLine(col_border, cell_rect);

      std::string val = block.table.Get(col, row);
      Rect text_rect = { cx + cell_pad, cy, cw - cell_pad * 2, row_h };
      DrawTextAligned(gfx, res, font_id, val,
        is_header ? col_header_txt : col_cell_txt,
        text_rect, 0.0f, 0.5f);

      cx += cw;
    }
  }
}

// Detects markdown line decoration type from segment colors for rich rendering
enum class MdLineDecor {
  NONE,
  HEADING,
  BLOCKQUOTE,
  CODE_BLOCK,
  THEMATIC_BREAK,
};

static auto DetectMdLineDecor(
  const TextViewInfo &info,
  I32 line) -> MdLineDecor
{
  if (!info.is_markdown || line >= (I32)info.lines.size()) return MdLineDecor::NONE;

  const TextLine &tl = info.lines[line];
  if (tl.segments.empty()) return MdLineDecor::NONE;

  Rgba first_color = tl.segments[0].color;

  // Check scope IDs by looking up known scopes
  Rgba title_color   = info.hl.GetOr(info.hl.Map("editor.scope.text.title"),        {0xFF7777FF}).color;
  Rgba punct_color   = info.hl.GetOr(info.hl.Map("editor.scope.punctuation.special"), {0xFF77FFFF}).color;
  Rgba literal_color = info.hl.GetOr(info.hl.Map("editor.scope.text.literal"),      {0x75e15cFF}).color;
  Rgba delim_color   = info.hl.GetOr(info.hl.Map("editor.scope.punctuation.delimiter"), {0x888888FF}).color;

  // Headings: first segment is title text color
  if (first_color == title_color) return MdLineDecor::HEADING;

  // Thematic break: entire line is punctuation.special
  if (first_color == punct_color) {
    // Check if the raw line content is all dashes/stars/underscores (thematic break)
    int len = info.buffer.LineLength(line);
    if (len >= 3) {
      bool all_hr = true;
      int ch0 = info.buffer.GetChar({line, 0});
      for (int c = 0; c < len; c++) {
        int ch = info.buffer.GetChar({line, c});
        if (ch != ch0 && ch != ' ') { all_hr = false; break; }
        if (ch != '-' && ch != '*' && ch != '_' && ch != ' ') { all_hr = false; break; }
      }
      if (all_hr && (ch0 == '-' || ch0 == '*' || ch0 == '_'))
        return MdLineDecor::THEMATIC_BREAK;
    }
  }

  // Blockquote: first char is '>' and punct_color
  if (first_color == punct_color) {
    if (info.buffer.GetChar({line, 0}) == '>')
      return MdLineDecor::BLOCKQUOTE;
  }

  // Code block: literal color or delimiter
  if (first_color == literal_color || first_color == delim_color) {
    // check first char to distinguish fenced (backtick/tilde) vs indented
    int ch = info.buffer.LineLength(line) > 0 ? info.buffer.GetChar({line, 0}) : 0;
    if (ch == '`' || ch == '~' || ch == ' ' || ch == '\t')
      return MdLineDecor::CODE_BLOCK;
  }

  return MdLineDecor::NONE;
}

// Draw rich markdown line decoration (background, left bar, etc.)
static auto DrawMdLineDecor(
  GfxBuilder &gfx,
  MdLineDecor decor,
  Rect line_rect,
  F32 text_area_x) -> void
{
  switch (decor) {
  case MdLineDecor::HEADING:
    // Amber left accent bar
    gfx.AddRect(Th(0xFF7777AA), {text_area_x, line_rect.y, 3, line_rect.h});
    // Subtle heading background
    gfx.AddRect(0xFF777716, {line_rect.x, line_rect.y, line_rect.w, line_rect.h});
    break;
  case MdLineDecor::BLOCKQUOTE:
    // Amber left bar
    gfx.AddRect(Th(0xFFAA33FF), {text_area_x, line_rect.y, 3, line_rect.h});
    // Tinted background
    gfx.AddRect(0xFFAA3318, {line_rect.x, line_rect.y, line_rect.w, line_rect.h});
    break;
  case MdLineDecor::CODE_BLOCK:
    // Subtle dark background
    gfx.AddRect(Th(0x00000044), {line_rect.x, line_rect.y, line_rect.w, line_rect.h});
    // Left border
    gfx.AddRect(Th(0x75e15C88), {text_area_x, line_rect.y, 2, line_rect.h});
    break;
  case MdLineDecor::THEMATIC_BREAK:
    // Draw nothing for the text, draw a full-width separator line instead
    gfx.AddRect(Th(0xFFFFFF33), {line_rect.x, line_rect.y + line_rect.h * 0.5f - 1, line_rect.w, 2});
    break;
  default:
    break;
  }
}

// Draws a right-aligned row of buttons ending at `right`, recording each as a
// ReviewHit. Returns the row's left edge.
struct ReviewButton
{
  const char *label;
  Rgba bg;
  ReviewAction action;
  HunkChoice choice = HunkChoice::INCOMING;
};

static F32 DrawReviewButtons(TextViewInfo &info, GfxBuilder &gfx, ResourcePack &res,
                             F32 right, F32 y, F32 h, int hunk,
                             std::initializer_list<ReviewButton> buttons)
{
  const F32 pad = 8.0f, gap = 4.0f;
  F32 x = right;
  for (auto it = std::rbegin(buttons); it != std::rend(buttons); ++it) {
    auto [label, bg, action, choice] = *it;
    F32 w = GetTextSize(res, "font.ui", label).x + pad * 2;
    x -= w;
    Rect r = {x, y, w, h};
    gfx.AddRect(bg, r);
    DrawTextAligned(gfx, res, "font.ui", label, 0xFFFFFFFF, r, 0.5, 0.5);
    if (info.review_hits) info.review_hits->push_back({r, action, hunk, choice});
    x -= gap;
  }
  return x;
}

// Resolve buttons on each hunk's first line, and (when reviewing) the
// file-level Save/Discard bar in the bottom-right corner.
static void DrawReviewControls(TextViewInfo &info, GfxBuilder &gfx, ResourcePack &res, const DrawInfo &draw_info)
{
  if (!info.review_hunks || !info.show_hunk_controls) return;
  const Rect &box = draw_info.text_view_box;
  F32 right = box.x + box.w - 12.0f;
  F32 h = draw_info.line_height - 2.0f;

  for (int i = 0; i < (int)info.review_hunks->size(); i++) {
    const ReviewHunk &hunk = (*info.review_hunks)[i];
    Rect line = info.CursorRect(res, {hunk.Start(), 0});
    if (line.y + line.h < box.y || line.y > box.y + box.h) continue;
    if (info.compact_hunk_controls) {
      // The merge view's » / « take a side; keeping both is the one choice
      // they don't cover.
      if (hunk.IsConflict()) {
        DrawReviewButtons(info, gfx, res, right, line.y + 1.0f, h, i, {
          {"Both", 0x555555FF, ReviewAction::RESOLVE_HUNK, HunkChoice::BOTH},
        });
      }
    } else if (hunk.IsConflict()) {
      DrawReviewButtons(info, gfx, res, right, line.y + 1.0f, h, i, {
        {"Accept Current", 0x2D8A46FF, ReviewAction::RESOLVE_HUNK, HunkChoice::CURRENT},
        {"Accept Incoming", 0x2F6FCCFF, ReviewAction::RESOLVE_HUNK, HunkChoice::INCOMING},
        {"Accept Both", 0x555555FF, ReviewAction::RESOLVE_HUNK, HunkChoice::BOTH},
      });
    } else {
      DrawReviewButtons(info, gfx, res, right, line.y + 1.0f, h, i, {
        {"Accept", 0x2D8A46FF, ReviewAction::RESOLVE_HUNK, HunkChoice::INCOMING},
        {"Reject", 0x555555FF, ReviewAction::RESOLVE_HUNK, HunkChoice::CURRENT},
      });
    }
  }
  // In a merge view, its own bar carries Save / Discard.
  if (!info.is_review || info.compact_hunk_controls) return;

  // Bottom-left: the window's zoom controls float over the bottom-right. An
  // opaque strip under it, so the text line beneath doesn't show through.
  F32 bar_y = box.y + box.h - draw_info.line_height - 16.0f;
  gfx.AddRect(Th(0x262626FF), {box.x, bar_y - 6.0f, box.w, box.y + box.h - (bar_y - 6.0f)});
  size_t n = info.review_hunks->size();
  std::string status = n == 0 ? "All changes reviewed"
                              : std::to_string(n) + (n == 1 ? " change to review" : " changes to review");
  F32 status_w = GetTextSize(res, "font.ui", status).x + 16.0f;
  Rect status_rect = {box.x + 12.0f, bar_y, status_w, draw_info.line_height};
  gfx.AddRect(Th(0x2A2A2AF0), status_rect);
  DrawTextAligned(gfx, res, "font.ui", status, Th(0xDDDDDDFF), status_rect, 0.5, 0.5);
  F32 buttons_w = GetTextSize(res, "font.ui", "Save").x + GetTextSize(res, "font.ui", "Discard").x + 16.0f * 2 + 4.0f;
  DrawReviewButtons(info, gfx, res, status_rect.x + status_w + 4.0f + buttons_w, bar_y, draw_info.line_height, -1, {
    {"Save", 0x2D8A46FF, ReviewAction::SAVE},
    {"Discard", 0xB0413EFF, ReviewAction::DISCARD},
  });
}

// ----------------------------------------------------- whitespace marks and indent guides

// How a line's columns map to pixels, for placing marks over its text: in a
// fixed-width font a column is a fixed width and a mark's place is arithmetic;
// in a proportional one the text up to it is measured.
struct MarkMetrics
{
  F32 cell_w = 0;
  bool fixed_width = true;
};

static MarkMetrics GetMarkMetrics(const TextViewInfo &info, ResourcePack &res)
{
  MarkMetrics m;
  m.cell_w = TxtCellWidth(info, res);
  F32 narrow = GetTextSize(res, info.font_id, std::string(64, 'i')).x / 64.0f;
  m.fixed_width = std::fabs(narrow - m.cell_w) < 0.05f;
  return m;
}

// The x of byte `col` of `line` from that of byte `from`, in a proportional
// font (DrawLineMarks counts columns in a fixed-width one).
static F32 MarkX(const TextViewInfo &info, ResourcePack &res, I32 line, I32 from, I32 col)
{
  return GetTextSize(res, info.font_id, TxtShownText(info.buffer, res.tab_width, line, from, col)).x;
}

// The columns of leading whitespace of `line`, or -1 if it is empty or only whitespace.
static I32 LeadingIndentColumns(const TextViewInfo &info, ResourcePack &res, I32 line)
{
  const std::string &text = info.buffer.lines[line].data;
  size_t end = text.find_first_not_of(" \t");
  if (end == std::string::npos) return -1;
  return TabsVisualColumn(text, (I32)end, res.tab_width);
}

// How deep the guides run on `line`: its own indentation, or for an empty one
// the lesser of the nearest text lines around it, so a guide runs through a
// gap inside a block and stops at the block's end.
static I32 GuideColumns(const TextViewInfo &info, ResourcePack &res, I32 line)
{
  I32 own = LeadingIndentColumns(info, res, line);
  if (own >= 0) return own;
  const I32 reach = 200;
  I32 above = -1, below = -1;
  for (I32 l = line - 1; l >= 0 && l >= line - reach && above < 0; l--) above = LeadingIndentColumns(info, res, l);
  for (I32 l = line + 1; l < (I32)info.buffer.lines.size() && l <= line + reach && below < 0; l++) below = LeadingIndentColumns(info, res, l);
  if (above < 0 || below < 0) return 0;
  return Math::Min(above, below);
}

// Marks for bytes [from, to) of `line`, drawn from `line_x` (where byte `from` is) at row `y`.
static void DrawLineMarks(const TextViewInfo &info, GfxBuilder &gfx, ResourcePack &res, const MarkMetrics &m,
                          F32 line_x, F32 y, F32 h, I32 line, I32 from, I32 to)
{
  const std::string &text = info.buffer.lines[line].data;
  to = Math::Min(to, (I32)text.size());

  if (info.show_whitespace) {
    const Rgba color = Th(0x8A8A8A66);
    const F32 dot = Math::Max(2.0f, std::round(h * 0.11f));
    const F32 stroke = Math::Max(1.0f, std::round(h / 18.0f));
    // In a fixed-width font the visual column is counted along from `from`
    // (not from the line's start: that may be far back on a long line).
    const I32 tab = Math::Max(res.tab_width, 1);
    const I32 vfrom = m.fixed_width ? TxtVisualColumn(info, res, line, from) : 0;
    I32 vcol = vfrom;
    for (I32 c = from; c < to; c++) {
      I32 span = text[c] == '\t' ? tab - vcol % tab : 1;
      vcol += span;
      if (text[c] != ' ' && text[c] != '\t') continue;
      F32 x0 = line_x + (m.fixed_width ? (vcol - span - vfrom) * m.cell_w : MarkX(info, res, line, from, c));
      F32 x1 = line_x + (m.fixed_width ? (vcol - vfrom) * m.cell_w : MarkX(info, res, line, from, c + 1));
      if (text[c] == ' ') {
        gfx.AddRect(color, {(x0 + x1) * 0.5f - dot * 0.5f, y + h * 0.5f - dot * 0.5f, dot, dot});
      } else if (x1 - x0 > 6.0f) {
        // A tab: a line across its width ending in a short upright tick.
        gfx.AddRect(color, {x0 + 2.0f, y + h * 0.5f - stroke * 0.5f, x1 - x0 - 4.0f, stroke});
        gfx.AddRect(color, {x1 - 2.0f - stroke, y + h * 0.5f - h * 0.15f, stroke, h * 0.3f});
      }
    }
  }

  if (info.show_indent_guides && from == 0) {
    I32 columns = GuideColumns(info, res, line);
    I32 unit = Math::Max(info.indent_unit, 1);
    const Rgba color = Th(0x8A8A8A33);
    for (I32 level = 0; (level + 1) * unit <= columns; level++) {
      F32 x = line_x + (m.fixed_width ? level * unit * m.cell_w
                                      : GetTextSize(res, info.font_id, std::string(level * unit, ' ')).x);
      gfx.AddRect(color, {x, y, 1.0f, h});
    }
  }
}

void TextViewInfo::Draw(GfxBuilder &gfx, ResourcePack &res)
{
  if (this->review_hits) this->review_hits->clear();

  auto orig_cursor_a = cursor_a;

  BufferRange range = buffer.SanitizeRange({cursor_a, cursor_b});
  cursor_a = range.from;
  cursor_b = range.to;

  DrawInfo draw_info = GetDrawInfo(*this, res);
  MarkMetrics marks = (show_whitespace || show_indent_guides) ? GetMarkMetrics(*this, res) : MarkMetrics{};

  auto style_current_line     = this->hl.GetOr(this->hl.Map("editor.current_line"), { 0x333333FF });
  auto style_border           = this->hl.GetOr(this->hl.Map("editor.gutter.border"), { 0xFFFFFF22 });
  auto style_line             = this->hl.GetOr(this->hl.Map("editor.gutter.text"), { 0xFFFFFFAA });
  auto style_text             = this->hl.GetOr(this->hl.Map("editor.text"), { 0xEEEEEEFF });
  auto style_cursor           = this->hl.GetOr(this->hl.Map("editor.cursor"), { 0x8888FFFF });
  auto style_cursor_unfocused = this->hl.GetOr(this->hl.Map("editor.cursor_unfocused"), { 0x444444FF });
  auto style_line_highlight   = this->hl.GetOr(this->hl.Map("editor.line_highlight"), { 0x555555FF });

  // -- Full view clip for current-line highlight and gutter --
  gfx.BeginClip(this->view_box);

  Rect cur = CursorRect(res, this->cursor_a);
  gfx.AddRect(style_current_line.color, {view_box.x, cur.y, view_box.w, cur.h});

  // A bookmark: a bar down the gutter's left edge, beside where a
  // breakpoint's dot goes so a line can show both.
  Rgba bookmark_color = this->hl.GetOr(this->hl.Map("editor.bookmark"), {0x7AA2F7FF}).color;
  auto draw_bookmark = [&](I32 l, F32 y, F32 h) {
    if (this->bookmarks && this->bookmarks->count(l)) {
      gfx.AddRect(bookmark_color, {this->view_box.x + 1.0f, y + 2.0f, 3.0f, h - 4.0f});
    }
  };

  if (!word_wrap) {
    I32 visual_row = 0; // counts only visible lines from line_from

    for (I32 l = draw_info.line_from; l <= draw_info.line_to; l++) {
      if (IsLineFolded(*this, l)) continue;

      F32 x = this->view_box.x + BREAKPOINT_COLUMN_W + FOLD_COLUMN_W + LINE_NUMBER_PADDING;
      F32 y = visual_row * draw_info.line_height + draw_info.offset_y + this->view_box.y;
      F32 w = draw_info.number_w;
      F32 h = draw_info.line_height;

      char line_num_buf[32];
      SDL_itoa(l + 1, line_num_buf, 10);
      DrawTextAligned(gfx, res, this->font_id, line_num_buf, style_line.color, {x, y, w, h}, 1.0, 0.5);

      draw_bookmark(l, y, h);

      // Draw DAP breakpoint indicator (red dot) — in its own gutter column
      // so it never overlaps the fold chevron on a line that is both.
      if (this->breakpoints) {
        if (std::find(this->breakpoints->begin(), this->breakpoints->end(), l + 1) != this->breakpoints->end()) {
          F32 bp_size = 8.0f;
          F32 bp_x = this->view_box.x + (BREAKPOINT_COLUMN_W - bp_size) / 2.0f;
          F32 bp_y = y + (h - bp_size) / 2.0f;
          gfx.AddRect(0xF7768EFF, {bp_x, bp_y, bp_size, bp_size});
        }
      }

      // Draw DAP execution pointer (yellow arrow)
      if (this->execution_line == l + 1) {
        F32 arrow_x = this->view_box.x;
        DrawTextAligned(gfx, res, this->font_id, "\xe2\x96\xb6", Th(0xE0AF68FF), {arrow_x, y, BREAKPOINT_COLUMN_W, h}, 0.5, 0.5);
      }

      // Draw the quick-fix lightbulb in the breakpoint column, when a code
      // action is available on this line and nothing else claims that column.
      if (this->code_action_line == l && this->execution_line != l + 1 &&
          !(this->breakpoints &&
            std::find(this->breakpoints->begin(), this->breakpoints->end(), l + 1) != this->breakpoints->end())) {
        // U+1F4A1 LIGHT BULB
        DrawTextAligned(gfx, res, this->font_id, "\xf0\x9f\x92\xa1", Th(0xE0AF68FF),
                        {this->view_box.x, y, BREAKPOINT_COLUMN_W, h}, 0.5, 0.5);
      }

      // Draw extension gutter icon decoration
      if (this->decorations) {
        for (const auto &dec : *this->decorations) {
          if (dec.kind == DecorationKind::GUTTER_ICON && dec.line == l && !dec.text.empty()) {
            F32 icon_x = this->view_box.x;
            Rgba icon_col = dec.color ? dec.color : 0xFFFFFFFF;
            DrawTextAligned(gfx, res, this->font_id, dec.text.c_str(), icon_col, {icon_x, y, BREAKPOINT_COLUMN_W, h}, 0.5, 0.5);
            break;
          }
        }
      }
      
      // Draw LSP diagnostic indicator in gutter
      if (this->diagnostics) {
        int max_sev = 99;
        for (const auto &diag : *this->diagnostics) {
          if (l >= (I32)diag.line_start && l <= (I32)diag.line_end) {
             if (diag.severity < max_sev) max_sev = diag.severity;
          }
        }
        if (max_sev <= 4) {
          const char* icon = "";
          Rgba color = 0xFFFFFFFF;
          if (max_sev == 1) { icon = "✕"; color = Th(0xFF6666FF); }
          else if (max_sev == 2) { icon = "⚠"; color = Th(0xFFCC66FF); }
          else if (max_sev == 3) { icon = "ℹ"; color = Th(0x66CCFFFF); }
          else if (max_sev == 4) { icon = "💡"; color = Th(0xAAAAAAFF); }
          F32 diag_x = this->view_box.x + BREAKPOINT_COLUMN_W + FOLD_COLUMN_W + draw_info.number_w + LINE_NUMBER_PADDING - 12.0f;
          DrawTextAligned(gfx, res, this->font_id, icon, color, {diag_x, y, 12.0f, h}, 1.0, 0.5);
        }
      }

      // Draw git diff change indicator in gutter (conflict markers take
      // priority — a conflicted file reads as solidly MODIFIED against
      // HEAD, so that strip alone wouldn't help find the actual blocks).
      if (int review_kind = ReviewSideKindAt(*this, l); review_kind >= 0) {
        F32 strip_x = this->view_box.x + BREAKPOINT_COLUMN_W + FOLD_COLUMN_W + draw_info.number_w + LINE_NUMBER_PADDING*2 - 3;
        gfx.AddRect(ReviewSideColor(review_kind), {strip_x, y, 3.0f, h});
      } else if (IsConflictLine(*this, l)) {
        F32 strip_x = this->view_box.x + BREAKPOINT_COLUMN_W + FOLD_COLUMN_W + draw_info.number_w + LINE_NUMBER_PADDING*2 - 3;
        gfx.AddRect(0xFFA500FF, {strip_x, y, 3.0f, h});
      } else if (this->gutter_diffs && l >= 0 && l < (I32)this->gutter_diffs->size()) {
        GutterDiffKind kind = (*this->gutter_diffs)[l];
        F32 strip_x = this->view_box.x + BREAKPOINT_COLUMN_W + FOLD_COLUMN_W + draw_info.number_w + LINE_NUMBER_PADDING*2 - 3;
        F32 gutter_right = this->view_box.x + BREAKPOINT_COLUMN_W + FOLD_COLUMN_W + draw_info.number_w + LINE_NUMBER_PADDING*3;
        // Under the cursor the strip widens into a revert target (the click
        // reverts this hunk); a deletion's small tick grows to a full bar so
        // there is something to aim at.
        bool hovered = kind != GutterDiffKind::NONE
          && this->hover_pos.x >= strip_x - 4 && this->hover_pos.x < gutter_right
          && this->hover_pos.y >= y && this->hover_pos.y < y + h;
        F32 strip_w = hovered ? 6.0f : 3.0f;
        if (kind == GutterDiffKind::ADDED) {
          gfx.AddRect(0x28A745FF, {strip_x, y, strip_w, h});
        } else if (kind == GutterDiffKind::MODIFIED) {
          gfx.AddRect(0x007ACCFF, {strip_x, y, strip_w, h});
        } else if (kind == GutterDiffKind::DELETED) {
          gfx.AddRect(0xE5534BFF, {strip_x - 1, y, strip_w + 2, hovered ? h : 3.0f});
        }
      }

      // Draw fold chevron in its own gutter column, left of the line number
      // (so it never overlaps the number or the code text next to it).
      if (IsFoldStart(*this, l)) {
        bool is_folded = fold_ranges && folded_lines && folded_lines->count(l);
        const char *chevron = is_folded ? "\xe2\x96\xb8" : "\xe2\x96\xbe"; // ▸ or ▾
        Rgba chevron_color = Th(is_folded ? 0xFFAA44FF : 0x888888FF);
        F32 fold_x = this->view_box.x + BREAKPOINT_COLUMN_W;
        DrawTextAligned(gfx, res, this->font_id, chevron, chevron_color, {fold_x, y, FOLD_COLUMN_W, h}, 0.5, 0.5);
      }

      visual_row++;
    }
  } else {
    const auto &rows = this->GetWrapRows(res, draw_info.text_view_box.w, draw_info.line_height);
    I32 last_drawn_line = -1;
    for (const WrapRow &row : TxtVisibleRows(rows, scroll, view_box.h, draw_info.line_height)) {
      F32 y = row.y - scroll + draw_info.text_view_box.y;
      if (y + draw_info.line_height < view_box.y || y > view_box.y + view_box.h) {
        continue;
      }
      if (row.logical_line != last_drawn_line) {
        F32 x = this->view_box.x + BREAKPOINT_COLUMN_W + FOLD_COLUMN_W + LINE_NUMBER_PADDING;
        F32 w = draw_info.number_w;
        F32 h = draw_info.line_height;

        char line_num_buf[32];
        SDL_itoa(row.logical_line + 1, line_num_buf, 10);

        DrawTextAligned(gfx, res, this->font_id, line_num_buf, style_line.color, {x, y, w, h}, 1.0, 0.5);
        draw_bookmark(row.logical_line, y, h);


        // Draw extension gutter icon decoration
        if (this->decorations) {
          for (const auto &dec : *this->decorations) {
            if (dec.kind == DecorationKind::GUTTER_ICON && dec.line == row.logical_line && !dec.text.empty()) {
              F32 icon_x = this->view_box.x;
              Rgba icon_col = dec.color ? dec.color : 0xFFFFFFFF;
              DrawTextAligned(gfx, res, this->font_id, dec.text.c_str(), icon_col, {icon_x, y, BREAKPOINT_COLUMN_W, h}, 0.5, 0.5);
              break;
            }
          }
        }

        // Draw git diff change indicator in gutter (conflict markers take
        // priority, see the non-wrapped branch above for why).
        if (int review_kind = ReviewSideKindAt(*this, row.logical_line); review_kind >= 0) {
          F32 strip_x = this->view_box.x + BREAKPOINT_COLUMN_W + FOLD_COLUMN_W + draw_info.number_w + LINE_NUMBER_PADDING*2 - 3;
          gfx.AddRect(ReviewSideColor(review_kind), {strip_x, y, 3.0f, h});
        } else if (IsConflictLine(*this, row.logical_line)) {
          F32 strip_x = this->view_box.x + BREAKPOINT_COLUMN_W + FOLD_COLUMN_W + draw_info.number_w + LINE_NUMBER_PADDING*2 - 3;
          gfx.AddRect(0xFFA500FF, {strip_x, y, 3.0f, h});
        } else if (this->gutter_diffs && row.logical_line >= 0 && row.logical_line < (I32)this->gutter_diffs->size()) {
          GutterDiffKind kind = (*this->gutter_diffs)[row.logical_line];
          F32 strip_x = this->view_box.x + BREAKPOINT_COLUMN_W + FOLD_COLUMN_W + draw_info.number_w + LINE_NUMBER_PADDING*2 - 3;
          F32 strip_w = 3.0f;
          if (kind == GutterDiffKind::ADDED) {
            gfx.AddRect(0x28A745FF, {strip_x, y, strip_w, h});
          } else if (kind == GutterDiffKind::MODIFIED) {
            gfx.AddRect(0x007ACCFF, {strip_x, y, strip_w, h});
          } else if (kind == GutterDiffKind::DELETED) {
            gfx.AddRect(0xE5534BFF, {strip_x - 1, y, strip_w + 2, 3});
          }
        }

        last_drawn_line = row.logical_line;
      }
    }
  }

  gfx.AddRect(style_border.color, {this->view_box.x + BREAKPOINT_COLUMN_W + FOLD_COLUMN_W + draw_info.number_w + LINE_NUMBER_PADDING*2, this->view_box.y, 1, this->view_box.h});

  gfx.EndClip();

  // -- Text area clip (excludes gutter so text doesn't overlap line numbers) --
  gfx.BeginClip(draw_info.text_view_box);

  // Uses of the symbol under the cursor, before the text so it draws over
  // them; writes (assignments) in their own color.
  if (this->symbol_highlights && !this->symbol_highlights->empty()) {
    auto style_symbol = this->hl.GetOr(this->hl.Map("editor.symbol_highlight"), { 0xFFFFFF26 });
    auto style_symbol_write = this->hl.GetOr(this->hl.Map("editor.symbol_highlight.write"), { 0xFFAA5540 });
    for (const LspHighlight &h : *this->symbol_highlights) {
      // A symbol's name is on one line.
      if (h.start_line != h.end_line || h.end_col <= h.start_col) continue;
      I32 l = (I32)h.start_line;
      if (l < 0 || l >= (I32)buffer.lines.size() || IsLineFolded(*this, l)) continue;
      if (!word_wrap && (l < draw_info.line_from || l > draw_info.line_to)) continue;
      Rect from = CursorRect(res, {l, (I32)h.start_col});
      Rect to = CursorRect(res, {l, (I32)h.end_col});
      if (from.y != to.y) continue; // wrapped onto two rows
      if (from.y + from.h < view_box.y || from.y > view_box.y + view_box.h) continue;
      Rgba color = h.kind == LspHighlight::Kind::WRITE ? style_symbol_write.color : style_symbol.color;
      gfx.AddRect(color, {from.x, from.y, to.x - from.x, from.h});
    }
  }

  if (!word_wrap) {
    // Selection highlights — skip hidden lines
    I32 vr = 0;
    std::unordered_map<I32, int> md_line_map = MdDrawnTableLines(*this);

    for (I32 l = draw_info.line_from; l <= draw_info.line_to; l++) {
      if (IsLineFolded(*this, l)) continue;
      F32 y = vr * draw_info.line_height + draw_info.offset_y + this->view_box.y;
      F32 h = draw_info.line_height;

      // Draw DAP paused execution line highlight
      if (this->execution_line == l + 1) {
        gfx.AddRect(0xE0AF682A, {draw_info.text_view_box.x, y, draw_info.text_view_box.w, h});
      }

      if (int review_kind = ReviewSideKindAt(*this, l); review_kind >= 0) {
        Rgba tint = (ReviewSideColor(review_kind) & 0xFFFFFF00) | 0x30;
        gfx.AddRect(tint, {draw_info.text_view_box.x, y, draw_info.text_view_box.w, h});
      }

      // Extension line background decorations
      if (this->decorations) {
        for (const auto &dec : *this->decorations) {
          if (dec.kind == DecorationKind::LINE_BACKGROUND && dec.line == l) {
            Rgba bg_col = dec.color ? dec.color : (dec.background ? dec.background : 0x3399FF20);
            gfx.AddRect(bg_col, {draw_info.text_view_box.x, y, draw_info.text_view_box.w, h});
          }
        }
      }

      // Check if this line belongs to a table block
      auto it = md_line_map.find(l);
      if (it != md_line_map.end()) {
        const auto &tb = (*md_tables)[it->second];
        // The whole table, from its first line on screen (the ones scrolled
        // above it are clipped).
        if (l == std::max(tb.start_line, draw_info.line_from)) {
          F32 table_x = draw_info.text_view_box.x - scroll_x;
          F32 table_y = y - (l - tb.start_line) * draw_info.line_height;
          DrawMdTable(gfx, res, font_id, tb, table_x, table_y, draw_info.line_height);
        }
        // Its lines' slots stay taken, no source text drawn over it.
        vr++;
        continue;
      }

      // Selection highlights
      if (l == cursor_a.line && l == cursor_b.line) {
        Vector2f pretext_size_a = GetPretextSize(*this, res, cursor_a);
        Vector2f pretext_size_b = GetPretextSize(*this, res, cursor_b);
        Rect pretext_rect = {draw_info.text_view_box.x - scroll_x + pretext_size_a.x, y, pretext_size_b.x - pretext_size_a.x, h};
        gfx.AddRect(style_line_highlight.color, pretext_rect);
      } else if (l == cursor_a.line) {
        Vector2f pretext_size = GetPretextSize(*this, res, cursor_a);
        Rect pretext_rect = {draw_info.text_view_box.x - scroll_x + pretext_size.x, y, this->view_box.w - (pretext_size.x + draw_info.number_w), h};
        gfx.AddRect(style_line_highlight.color, pretext_rect);
      } else if (l == cursor_b.line) {
        Vector2f pretext_size = GetPretextSize(*this, res, cursor_b);
        Rect pretext_rect = {draw_info.text_view_box.x - scroll_x, y, pretext_size.x, h};
        gfx.AddRect(style_line_highlight.color, pretext_rect);
      } else if (l > cursor_a.line && l < cursor_b.line) {
        gfx.AddRect(style_line_highlight.color, {draw_info.text_view_box.x, y, draw_info.text_view_box.w, h});
      }

      // Extra cursor selection highlights
      if (this->extra_cursors) {
        for (const auto &cp : *this->extra_cursors) {
          BufferCurs ca = cp.active, cb = cp.anchor;
          if (ca > cb) std::swap(ca, cb);
          if (l == ca.line && l == cb.line) {
            Vector2f pa = GetPretextSize(*this, res, ca);
            Vector2f pb = GetPretextSize(*this, res, cb);
            gfx.AddRect(style_line_highlight.color, {draw_info.text_view_box.x - scroll_x + pa.x, y, pb.x - pa.x, h});
          } else if (l == ca.line) {
            Vector2f pa = GetPretextSize(*this, res, ca);
            gfx.AddRect(style_line_highlight.color, {draw_info.text_view_box.x - scroll_x + pa.x, y, this->view_box.w - (pa.x + draw_info.number_w), h});
          } else if (l == cb.line) {
            Vector2f pb = GetPretextSize(*this, res, cb);
            gfx.AddRect(style_line_highlight.color, {draw_info.text_view_box.x - scroll_x, y, pb.x, h});
          } else if (l > ca.line && l < cb.line) {
            gfx.AddRect(style_line_highlight.color, {draw_info.text_view_box.x, y, draw_info.text_view_box.w, h});
          }
        }
      }
      vr++;
    }

    // Text segments — skip hidden lines
    vr = 0;
    for (I32 l = draw_info.line_from; l <= draw_info.line_to; l++) {
      if (l >= (I32)this->lines.size()) break;
      if (IsLineFolded(*this, l)) continue;

      // A drawn table's lines: no source text, but keep their slots
      if (md_line_map.count(l)) {
        vr++;
        continue;
      }

      F32 x = 0;
      F32 y = vr * draw_info.line_height + draw_info.offset_y + draw_info.text_view_box.y;
      F32 w = draw_info.text_view_box.w;
      F32 h = draw_info.line_height;
      Rect line_rect = {draw_info.text_view_box.x - this->scroll_x, y, w, h};

      const TextLine &line = this->lines[l];
      switch (line.style) {
      case TextLine::Style::ADDED:   gfx.AddRect(0x00FF0033, line_rect); break;
      case TextLine::Style::REMOVED: gfx.AddRect(0xFF000033, line_rect); break;
      case TextLine::Style::FILE_HEADER: gfx.AddRect(0x0055FF33, line_rect); break;
      default: break;
      }

      // Rich markdown decorations (blockquote bar, code bg, heading accent, HR)
      MdLineDecor md_decor = DetectMdLineDecor(*this, l);
      DrawMdLineDecor(gfx, md_decor, line_rect, draw_info.text_view_box.x);

      // Skip raw text for thematic break (replaced by the HR line above)
      if (md_decor == MdLineDecor::THEMATIC_BREAK) continue;

      if (TxtIsLong(*this, l)) {
        // Only the columns in view, and a few either side.
        I32 from = Math::Max(0, TxtLongColumnAt(*this, res, l, this->scroll_x) - 4);
        I32 to = TxtLongColumnAt(*this, res, l, this->scroll_x + w) + 4;
        for (const TextSeg &seg : line.segments) {
          I32 seg_to = seg.range.to.line == l ? seg.range.to.column : (I32)buffer.lines[l].length;
          I32 part_from = Math::Max(seg.range.from.column, from), part_to = Math::Min(seg_to, to);
          if (part_from >= part_to) continue;
          Rect part_rect = line_rect;
          part_rect.x += TxtWidth(*this, res, l, 0, part_from);
          DrawTextAligned(gfx, res, font_id, TxtShownText(buffer, res.tab_width, l, part_from, part_to), seg.color, part_rect, 0.0, 0.5);
        }
        x = TxtWidth(*this, res, l, 0, (I32)buffer.lines[l].length);
        if (show_whitespace || show_indent_guides) {
          DrawLineMarks(*this, gfx, res, marks, line_rect.x + TxtWidth(*this, res, l, 0, from), y, h, l, from, to);
        }
      } else {
        for (auto &seg : line.segments) {
          x += TxtDrawSeg(*this, gfx, res, seg, line_rect, x);
        }
        if (show_whitespace || show_indent_guides) {
          DrawLineMarks(*this, gfx, res, marks, line_rect.x, y, h, l, 0, buffer.LineLength(l));
        }
      }

      // If this line is a fold start that is collapsed, draw a placeholder
      if (fold_ranges && folded_lines && folded_lines->count(l)) {
        for (const auto &fr : *fold_ranges) {
          if (fr.start_line == l) {
            char placeholder[64];
            snprintf(placeholder, sizeof(placeholder), "  … %d lines", fr.end_line - fr.start_line);
            F32 px = draw_info.text_view_box.x - this->scroll_x + x;
            DrawTextAligned(gfx, res, this->font_id, placeholder, Th(0x888888FF), {px, y, w, h}, 0.0, 0.5);
            break;
          }
        }
      }

      // Extension EOL virtual text decorations
      if (this->decorations) {
        for (const auto &dec : *this->decorations) {
          if (dec.kind == DecorationKind::EOL_TEXT && dec.line == l && !dec.text.empty()) {
            F32 eol_x = draw_info.text_view_box.x - this->scroll_x + x + 16.0f;
            Rgba eol_col = dec.color ? dec.color : Th(0x888888AA);
            Vector2f ts = GetTextSize(res, this->font_id, dec.text);
            DrawTextAligned(gfx, res, this->font_id, dec.text.c_str(), eol_col, {eol_x, y, ts.x, h}, 0.0, 0.5);
            x += ts.x + 8.0f;
          }
        }
      }

      vr++;
    }
  } else {
    const auto &rows = this->GetWrapRows(res, draw_info.text_view_box.w, draw_info.line_height);
    for (const WrapRow &row : TxtVisibleRows(rows, scroll, view_box.h, draw_info.line_height)) {
      F32 y = row.y - scroll + draw_info.text_view_box.y;
      if (y + draw_info.line_height < view_box.y || y > view_box.y + view_box.h) {
        continue;
      }

      F32 h = draw_info.line_height;
      Rect line_rect = {draw_info.text_view_box.x, y, draw_info.text_view_box.w, h};

      if (row.logical_line < (I32)this->lines.size()) {
        const TextLine &line = this->lines[row.logical_line];
        switch (line.style) {
        case TextLine::Style::ADDED:   gfx.AddRect(0x00FF0033, line_rect); break;
        case TextLine::Style::REMOVED: gfx.AddRect(0xFF000033, line_rect); break;
        case TextLine::Style::FILE_HEADER: gfx.AddRect(0x0055FF33, line_rect); break;
        default: break;
        }

        // Extension line background decorations
        if (this->decorations) {
          for (const auto &dec : *this->decorations) {
            if (dec.kind == DecorationKind::LINE_BACKGROUND && dec.line == row.logical_line) {
              Rgba bg_col = dec.color ? dec.color : (dec.background ? dec.background : 0x3399FF20);
              gfx.AddRect(bg_col, line_rect);
            }
          }
        }
      }

      // Selection highlight in word-wrap mode
      auto draw_wrap_sel = [&](BufferCurs ca, BufferCurs cb) {
        if (buffer.CursorsEqual(ca, cb)) return;
        BufferCurs sel_min = ca < cb ? ca : cb;
        BufferCurs sel_max = ca < cb ? cb : ca;
        if (row.logical_line >= sel_min.line && row.logical_line <= sel_max.line) {
          I32 sel_start = (row.logical_line == sel_min.line) ? Math::Max(row.start_col, sel_min.column) : row.start_col;
          I32 sel_end = (row.logical_line == sel_max.line) ? Math::Min(row.end_col, sel_max.column) : row.end_col;
          if (sel_start < sel_end) {
            F32 pre_w = TxtWidth(*this, res, row.logical_line, row.start_col, sel_start);
            F32 sel_w = TxtWidth(*this, res, row.logical_line, sel_start, sel_end);
            gfx.AddRect(style_line_highlight.color, {line_rect.x + pre_w, y, sel_w, h});
          }
        }
      };
      draw_wrap_sel(cursor_a, cursor_b);
      if (this->extra_cursors) {
        for (const auto &cp : *this->extra_cursors) {
          draw_wrap_sel(cp.active, cp.anchor);
        }
      }

      I32 cur_col = row.start_col;
      F32 x = 0;

      if (row.logical_line < (I32)this->lines.size() && !this->lines[row.logical_line].segments.empty()) {
        const TextLine &line = this->lines[row.logical_line];
        for (const auto &seg : line.segments) {
          if (seg.range.to.column <= cur_col || seg.range.from.column >= row.end_col) {
            continue;
          }
          I32 seg_from = Math::Max(seg.range.from.column, row.start_col);
          I32 seg_to = Math::Min(seg.range.to.column, row.end_col);

          if (seg_from > cur_col) {
            TxtShown gap_part = TxtShownText(buffer, res.tab_width, row.logical_line, cur_col, seg_from);
            Vector2f gap_size = GetTextSize(res, font_id, gap_part);
            DrawTextAligned(gfx, res, font_id, gap_part, style_text.color, {line_rect.x + x, y, gap_size.x, h}, 0.0, 0.5);
            x += gap_size.x;
            cur_col = seg_from;
          }

          TxtShown seg_part = TxtShownText(buffer, res.tab_width, row.logical_line, seg_from, seg_to);
          Vector2f part_size = GetTextSize(res, font_id, seg_part);
          DrawTextAligned(gfx, res, font_id, seg_part, seg.color, {line_rect.x + x, y, part_size.x, h}, 0.0, 0.5);
          x += part_size.x;
          cur_col = seg_to;
        }
      }

      if (cur_col < row.end_col) {
        TxtShown rem_part = TxtShownText(buffer, res.tab_width, row.logical_line, cur_col, row.end_col);
        Vector2f rem_size = GetTextSize(res, font_id, rem_part);
        DrawTextAligned(gfx, res, font_id, rem_part, style_text.color, {line_rect.x + x, y, rem_size.x, h}, 0.0, 0.5);
        x += rem_size.x;
      }

      if ((show_whitespace || show_indent_guides) && row.logical_line < (I32)buffer.lines.size()) {
        DrawLineMarks(*this, gfx, res, marks, line_rect.x, y, h, row.logical_line, row.start_col, row.end_col);
      }

      // Extension EOL virtual text on the last row of logical line
      if (this->decorations && row.logical_line >= 0 && row.logical_line < (I32)buffer.lines.size() &&
          row.end_col >= (I32)buffer.lines[row.logical_line].data.size()) {
        for (const auto &dec : *this->decorations) {
          if (dec.kind == DecorationKind::EOL_TEXT && dec.line == row.logical_line && !dec.text.empty()) {
            F32 eol_x = line_rect.x + x + 16.0f;
            Rgba eol_col = dec.color ? dec.color : Th(0x888888AA);
            Vector2f ts = GetTextSize(res, this->font_id, dec.text);
            DrawTextAligned(gfx, res, this->font_id, dec.text.c_str(), eol_col, {eol_x, y, ts.x, h}, 0.0, 0.5);
            x += ts.x + 8.0f;
          }
        }
      }
    }
  }

  Uint64 ticks = SDL_GetTicks();
  float pulse = 0.5f + 0.5f * std::sin((float)ticks * 0.007f);
  U8 pulse_alpha = (U8)(170.0f + 85.0f * pulse);
  Rgba active_cursor_color = (style_cursor.color & 0xFFFFFF00) | pulse_alpha;
  Rgba cur_color = this->is_focused ? active_cursor_color : style_cursor_unfocused.color;

  gfx.AddRect(cur_color, CursorRect(res, orig_cursor_a));

  // Render extra cursors
  if (this->extra_cursors && !this->extra_cursors->empty()) {
    for (const auto &cp : *this->extra_cursors) {
      gfx.AddRect(cur_color, CursorRect(res, cp.active));
    }
  }

  // Render bracket matching highlights if present
  if (this->matching_bracket_a.has_value() && this->matching_bracket_b.has_value()) {
    Rect r1 = CursorRect(res, *this->matching_bracket_a);
    Rect r2 = CursorRect(res, *this->matching_bracket_b);
    Rgba bracket_hl_color = 0x6699DD88;
    gfx.AddRect(bracket_hl_color, {r1.x, r1.y + r1.h - 2, r1.w, 2});
    gfx.AddRect(bracket_hl_color, {r2.x, r2.y + r2.h - 2, r2.w, 2});
  }

  // Render diagnostic highlights/underlines if present
  if (this->diagnostics) {
    for (const auto &diag : *this->diagnostics) {
      for (UZ dl = diag.line_start; dl <= diag.line_end; dl++) {
        if (IsLineFolded(*this, (I32)dl)) continue;
        if ((I32)dl < draw_info.line_from || (I32)dl > draw_info.line_to) continue;

        I32 line_len = buffer.LineLength((I32)dl);
        I32 c_start = (dl == diag.line_start) ? (I32)diag.col_start : 0;
        I32 c_end = (dl == diag.line_end && diag.col_end > diag.col_start) ? (I32)diag.col_end : line_len;
        if (c_end <= c_start) {
          c_end = std::max(c_start + 1, line_len);
        }

        Rect r_start = CursorRect(res, BufferCurs{(I32)dl, c_start});
        Rect r_end = CursorRect(res, BufferCurs{(I32)dl, c_end});
        F32 underline_x = r_start.x;
        F32 underline_w = std::max(r_end.x - r_start.x, 8.0f);
        F32 underline_y = r_start.y + r_start.h - 2;

        Rgba diag_color = Th(0xFF3333DD); // Error
        if (diag.severity == 2) diag_color = Th(0xFFCC00DD); // Warning
        else if (diag.severity >= 3) diag_color = Th(0x3399FFDD); // Info/Hint

        gfx.AddRect(diag_color, {underline_x, underline_y, underline_w, 2});
      }
    }
  }

  // Misspelled words: a squiggle under the word, of short steps going down
  // and up again.
  if (this->spell_marks && !this->spell_marks->empty()) {
    Rgba spell_color = this->hl.GetOr(this->hl.Map("editor.spellcheck.underline"), { 0x4FA8FFDD }).color;
    for (const SpellMark &mark : *this->spell_marks) {
      if (mark.line < draw_info.line_from || mark.line > draw_info.line_to || IsLineFolded(*this, mark.line)) continue;
      Rect r_start = CursorRect(res, {mark.line, mark.col_start});
      Rect r_end = CursorRect(res, {mark.line, mark.col_end});
      if (r_end.y != r_start.y || r_end.x <= r_start.x) continue;  // wrapped across rows: not drawn
      F32 base_y = r_start.y + r_start.h - 3.0f;
      static constexpr F32 STEP = 2.0f;
      static constexpr F32 RISE[] = {0.0f, 1.0f, 2.0f, 1.0f};
      int i = 0;
      for (F32 x = r_start.x; x < r_end.x; x += STEP, i++) {
        gfx.AddRect(spell_color, {x, base_y + RISE[i % 4], std::min(STEP, r_end.x - x), 1.0f});
      }
    }
  }

  // Render LSP Inlay Hints
  if (this->inlay_hints && !this->inlay_hints->empty()) {
    auto style_hint_fg = this->hl.GetOr(this->hl.Map("editor.inlay_hint.text"), { 0x888888FF });
    auto style_hint_bg = this->hl.GetOr(this->hl.Map("editor.inlay_hint.background"), { 0x33333388 });
    const char *hfont = res.GetFont("font.ui") ? "font.ui" : this->font_id.data();
    for (const auto &hint : *this->inlay_hints) {
      if (hint.line < 0 || hint.line >= (I32)buffer.lines.size() || IsLineFolded(*this, (I32)hint.line)) continue;
      if (!word_wrap && (hint.line < draw_info.line_from || hint.line > draw_info.line_to)) continue;

      Rect cur_r = CursorRect(res, {(int)hint.line, (int)hint.column});
      if (cur_r.y + cur_r.h < this->view_box.y || cur_r.y > this->view_box.y + this->view_box.h) continue;

      std::string label = (hint.padding_left ? " " : "") + hint.label + (hint.padding_right ? " " : "");
      Vector2f hint_size = GetTextSize(res, hfont, label);
      F32 badge_w = hint_size.x + 6.0f;
      F32 badge_h = cur_r.h - 4.0f;
      F32 badge_x = cur_r.x;
      F32 badge_y = cur_r.y + 2.0f;

      gfx.AddRect(style_hint_bg.color, {badge_x, badge_y, badge_w, badge_h});
      DrawTextAligned(gfx, res, hfont, label, style_hint_fg.color,
                      {badge_x + 3.0f, badge_y, hint_size.x, badge_h}, 0.0f, 0.5f);
    }
  }

  // Render Extension Inlay Hint Decorations
  if (this->decorations && !this->decorations->empty()) {
    auto style_hint_fg = this->hl.GetOr(this->hl.Map("editor.inlay_hint.text"), { 0x888888FF });
    auto style_hint_bg = this->hl.GetOr(this->hl.Map("editor.inlay_hint.background"), { 0x33333388 });
    const char *hfont = res.GetFont("font.ui") ? "font.ui" : this->font_id.data();
    for (const auto &dec : *this->decorations) {
      if (dec.kind != DecorationKind::INLAY_HINT || dec.text.empty()) continue;
      if (dec.line < 0 || dec.line >= (I32)buffer.lines.size() || IsLineFolded(*this, (I32)dec.line)) continue;
      if (!word_wrap && (dec.line < draw_info.line_from || dec.line > draw_info.line_to)) continue;

      Rect cur_r = CursorRect(res, {(int)dec.line, (int)dec.column});
      if (cur_r.y + cur_r.h < this->view_box.y || cur_r.y > this->view_box.y + this->view_box.h) continue;

      Vector2f hint_size = GetTextSize(res, hfont, dec.text);
      F32 badge_w = hint_size.x + 6.0f;
      F32 badge_h = cur_r.h - 4.0f;
      F32 badge_x = cur_r.x;
      F32 badge_y = cur_r.y + 2.0f;

      Rgba bg_col = dec.background ? dec.background : style_hint_bg.color;
      Rgba fg_col = dec.color ? dec.color : style_hint_fg.color;

      gfx.AddRect(bg_col, {badge_x, badge_y, badge_w, badge_h});
      DrawTextAligned(gfx, res, hfont, dec.text.c_str(), fg_col,
                      {badge_x + 3.0f, badge_y, hint_size.x, badge_h}, 0.0f, 0.5f);
    }
  }

  // Render ghost text completion if present at cursor
  if (!this->ghost_text.empty() && orig_cursor_a.line == this->ghost_cursor.line && orig_cursor_a.column == this->ghost_cursor.column) {
    Rect cur_r = CursorRect(res, orig_cursor_a);
    std::string first_line;
    size_t nl_pos = this->ghost_text.find('\n');
    if (nl_pos != std::string_view::npos) {
      first_line = std::string(this->ghost_text.substr(0, nl_pos)) + " …";
    } else {
      first_line = std::string(this->ghost_text);
    }
    // The suggestion continues the line at the cursor, so its tabs reach the
    // line's stops.
    if (orig_cursor_a.line >= 0 && orig_cursor_a.line < (I32)buffer.lines.size()) {
      I32 ghost_vcol = TabsVisualColumn(buffer.lines[orig_cursor_a.line].data, orig_cursor_a.column, res.tab_width);
      first_line = TabsExpand(first_line, ghost_vcol, res.tab_width);
    }
    Vector2f ghost_size = GetTextSize(res, this->font_id, first_line);
    DrawTextAligned(gfx, res, this->font_id, first_line.c_str(), Th(0x888888AA),
                    {cur_r.x + cur_r.w, cur_r.y, ghost_size.x, cur_r.h}, 0.0, 0.5);
  }

  // Render IME preedit (composition) text at the caret, underlined, with a
  // backing box so it stays legible over any following text. Not in the buffer:
  // it commits via SDL_EVENT_TEXT_INPUT.
  if (!this->preedit_text.empty()) {
    Rect cur_r = CursorRect(res, this->preedit_cursor);
    std::string comp(this->preedit_text);
    Vector2f comp_size = GetTextSize(res, this->font_id, comp);
    Rect box = {cur_r.x, cur_r.y, comp_size.x, cur_r.h};
    gfx.AddRect(Th(0x2A3342FF), box);
    DrawTextAligned(gfx, res, this->font_id, comp.c_str(), Th(0xEAEFF5FF),
                    box, 0.0, 0.5);
    // Underline to mark it as composing (the IME convention).
    gfx.AddRect(Th(0x6AA6FFFF), {box.x, box.y + box.h - 2.0f, box.w, 2.0f});
  }

  DrawReviewControls(*this, gfx, res, draw_info);

  // -- Scrollbars --
  {
    Rect box = draw_info.text_view_box;
    bool v_shown = this->vscrollbar && this->Height(res) > box.h;
    bool h_shown = this->hscrollbar && !word_wrap && this->MaxLineWidth(res) > box.w;
    F32 thickness = ScrollbarThickness();
    if (this->vscrollbar) {
      if (v_shown) this->vscrollbar->Place(box, ScrollAxis::VERTICAL, box.h, this->MaxScrollY(res), scroll, h_shown ? thickness : 0);
      else this->vscrollbar->Hide();
      this->vscrollbar->Draw(gfx);
    }
    if (this->hscrollbar) {
      if (h_shown) this->hscrollbar->Place(box, ScrollAxis::HORIZONTAL, box.w, this->MaxScrollX(res), scroll_x, v_shown ? thickness : 0);
      else this->hscrollbar->Hide();
      this->hscrollbar->Draw(gfx);
    }
  }

  gfx.EndClip();
}

auto TextViewInfo::Map(ResourcePack &res, Vector2f point) -> CursorMappingResult
{
  DrawInfo draw_info = GetDrawInfo(*this, res);
  return MapPoint2Cur(*this, res, draw_info, point);
}

auto TextViewInfo::Height(ResourcePack &res) -> F32
{
  DrawInfo draw_info = GetDrawInfo(*this, res);
  if (word_wrap) {
    const auto &rows = this->GetWrapRows(res, draw_info.text_view_box.w, draw_info.line_height);
    return rows.size() * draw_info.line_height;
  }

  return draw_info.line_height * buffer.lines.size();
}

auto TextViewInfo::GetWrapRows(ResourcePack &res, F32 max_w, F32 line_height) const -> const std::vector<WrapRow>&
{
  if (_wrap_cache.has_value()) return *_wrap_cache;
  TTF_Font *font = res.GetFont(font_id);
  F32 font_size = font ? TTF_GetFontSize(font) : 0.0f;
  WrapRowsCache *shared = wrap_rows_cache;
  if (shared && shared->valid && shared->buffer_revision == buffer.revision && shared->font == font &&
      shared->font_size == font_size && shared->tab_width == res.tab_width && shared->max_w == max_w &&
      shared->line_height == line_height && shared->word_wrap == word_wrap) {
    return shared->rows;
  }
  std::vector<WrapRow> rows = BuildWrapRows(const_cast<TextViewInfo&>(*this), res, max_w, line_height);
  if (!shared) return *(_wrap_cache = std::move(rows));
  *shared = WrapRowsCache{true, buffer.revision, font, font_size, res.tab_width, max_w, line_height, word_wrap, std::move(rows)};
  return shared->rows;
}

auto TextViewInfo::GetMaxLineWidth(ResourcePack &res) -> F32
{
  if (!_max_line_width_cache.has_value()) {
    TTF_Font *font = res.GetFont(font_id);
    F32 font_size = font ? TTF_GetFontSize(font) : 0.0f;
    MaxLineWidthCache *shared = max_line_width_cache;

    if (shared && shared->valid && shared->buffer_revision == buffer.revision &&
        shared->font == font && shared->font_size == font_size && shared->tab_width == res.tab_width) {
      _max_line_width_cache = shared->width;
      return shared->width;
    }

    // Each line remembers its own width, so after an edit only the lines Buffer
    // touched are shaped again; the rest is a scan over cached floats.
    F32 max_w = 0;
    const F32 cell_w = TxtCellWidth(*this, res);
    for (I32 l = 0; l < (I32)buffer.lines.size(); l++) {
      max_w = Math::Max(max_w, TxtCachedLineWidth(*this, res, l, font, font_size, cell_w));
    }
    _max_line_width_cache = max_w;
    if (shared) {
      *shared = MaxLineWidthCache{true, buffer.revision, font, font_size, max_w, res.tab_width};
    }
  }
  return *_max_line_width_cache;
}

auto TextViewInfo::MaxLineWidth(ResourcePack &res) -> F32
{
  return GetMaxLineWidth(res);
}

auto TextViewInfo::MaxScrollX(ResourcePack &res) -> F32
{
  if (word_wrap) return 0;
  DrawInfo draw_info = GetDrawInfo(*this, res);
  F32 max_line_w = this->MaxLineWidth(res);
  F32 max_sx = max_line_w - draw_info.text_view_box.w + draw_info.text_view_box.w * 0.1f;
  return max_sx < 0 ? 0 : max_sx;
}

auto TextViewInfo::MaxScrollY(ResourcePack &res) -> F32
{
  DrawInfo draw_info = GetDrawInfo(*this, res);
  return Math::Max(this->Height(res) - draw_info.line_height, 0.0f);
}

auto TextViewInfo::CursorRect(ResourcePack &res, BufferCurs cursor) -> Rect
{
  DrawInfo draw_info = GetDrawInfo(*this, res);
  CursorScr cursor_scr = MapCur2Scr(*this, res, draw_info, cursor);
  F32 cur_w = is_block_cursor ? (F32)GetTextSize(res, font_id, "W").x : 2.0f;
  // A block cursor on a tab covers the tab's span.
  if (is_block_cursor && buffer.GetChar(cursor) == '\t') {
    cur_w = GetTextSize(res, font_id, TxtShownText(buffer, res.tab_width, cursor.line, cursor.column, cursor.column + 1)).x;
  }

  return {cursor_scr.x, cursor_scr.y0, cur_w, cursor_scr.y1 - cursor_scr.y0};
}

auto TextViewInfo::KeepCursorInViewport(ResourcePack &res) -> void
{
  auto rect = this->CursorRect(res, this->cursor_a);
  if (rect.y <= this->view_box.y) {
    scroll -= this->view_box.y - rect.y;
  }

  if (rect.y + rect.h >= this->view_box.y + this->view_box.h) {
    scroll -= (this->view_box.y + this->view_box.h) - (rect.y + rect.h);
  }

  DrawInfo draw_info = GetDrawInfo(*this, res);
  if (!word_wrap) {
    if (rect.x < draw_info.text_view_box.x) {
      scroll_x -= draw_info.text_view_box.x - rect.x;
    }
    if (rect.x + rect.w > draw_info.text_view_box.x + draw_info.text_view_box.w) {
      scroll_x += (rect.x + rect.w) - (draw_info.text_view_box.x + draw_info.text_view_box.w);
    }
    if (scroll_x < 0) scroll_x = 0;

    F32 max_line_w = this->MaxLineWidth(res);
    F32 max_scroll_x = max_line_w - draw_info.text_view_box.w + draw_info.text_view_box.w * 0.1f;
    if (max_scroll_x < 0) max_scroll_x = 0;
    if (scroll_x > max_scroll_x) scroll_x = max_scroll_x;
  } else {
    scroll_x = 0;
  }
}
