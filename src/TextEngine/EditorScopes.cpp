// Sticky scroll and breadcrumbs (#468): the blocks around a line, taken from
// the fold ranges, pinned over the text as it scrolls past their headers and
// listed in a bar above it. Part of the TextEngine unity build, after
// Editor.cpp (it uses that file's helpers).
#include "Editor.hpp"
#include "Basics/Text.hpp"
#include "Basics/Utf8.hpp"
#include "TextEngine/Tabs.hpp"
#include <algorithm>
#include <cmath>
#include <filesystem>

// The editors that show the bar and the pinned rows: text being edited, not a
// table, an image, a diff, a review or a side of a merge view (the sides
// would no longer line up).
static
auto _EdHasScopeBars(const Editor &editor) -> bool
{
  return !editor.table_view && !editor.image_view && !editor.hex_view && !editor.merge_view && !editor.read_only &&
         !editor.is_diff && !editor.review && !editor.IsSpecialTab();
}

static
auto _EdBreadcrumbBarHeight(ResourcePack &resources) -> F32
{
  TTF_Font *font = resources.GetFont("font.ui");
  F32 size = font ? TTF_GetFontSize(font) : 14.0f;
  return std::floor((size > 0 ? size : 14.0f) * 1.8f);
}

static
auto _EdCodeLineHeight(ResourcePack &resources) -> F32
{
  TTF_Font *font = resources.GetFont("font.code");
  return (font ? TTF_GetFontSize(font) : 16.0f) * 1.5f;
}

// "struct Foo {" -> "struct Foo", "def bar(self):" -> "def bar(self)".
static
auto _EdScopeLabel(std::string_view header) -> std::string
{
  std::string_view label = TrimSpace(header);
  if (!label.empty() && (label.back() == '{' || label.back() == ':')) label = TrimSpace(label.substr(0, label.size() - 1));
  return std::string(label);
}

auto Editor::ScopesAt(I32 line) const -> std::vector<EditorScope>
{
  std::vector<EditorScope> scopes;
  I32 n = (I32)this->buffer.lines.size();
  if (line < 0 || line >= n) return scopes;
  // fold_ranges is sorted by start line, the widest first.
  for (const FoldRange &range : this->fold_ranges) {
    if (range.start_line > line + 1) break;  // (+1: an Allman "{" below the line)
    I32 header = range.start_line;
    // Allman style: the "{" alone on its line belongs to the line above.
    if (header > 0 && TrimSpace(this->buffer.lines[header].data) == "{" &&
        !TrimSpace(this->buffer.lines[header - 1].data).empty()) {
      header--;
    }
    if (line < header || line > range.end_line) continue;
    auto same = std::find_if(scopes.begin(), scopes.end(), [&](const EditorScope &s) { return s.header_line == header; });
    if (same != scopes.end()) {
      same->end_line = std::max(same->end_line, range.end_line);
      continue;
    }
    scopes.push_back({header, range.end_line, _EdScopeLabel(this->buffer.lines[header].data)});
  }
  std::stable_sort(scopes.begin(), scopes.end(), [](const EditorScope &a, const EditorScope &b) {
    return a.header_line < b.header_line;
  });
  return scopes;
}

auto Editor::Breadcrumbs(std::string_view project_root) const -> std::vector<Breadcrumb>
{
  std::vector<Breadcrumb> crumbs;
  if (this->file_target.is_file && !this->file_target.filename.empty()) {
    std::filesystem::path file = std::filesystem::path(this->file_target.filename).lexically_normal();
    std::filesystem::path rel;
    if (!project_root.empty()) rel = file.lexically_relative(std::filesystem::path(project_root).lexically_normal());
    bool under_root = !rel.empty() && *rel.begin() != ".." && *rel.begin() != ".";
    if (!under_root) rel = file.filename();
    for (const std::filesystem::path &part : rel) {
      if (!part.empty()) crumbs.push_back({part.string(), -1});
    }
  }
  for (EditorScope &scope : this->ScopesAt(this->cursor_a.line)) crumbs.push_back({std::move(scope.label), scope.header_line});
  return crumbs;
}

auto Editor::TextRect() const -> Rect
{
  Rect text = this->rect;
  if (this->show_breadcrumbs && _EdHasScopeBars(*this)) {
    F32 bar = std::min(_EdBreadcrumbBarHeight(this->res), std::max(text.h, 0.0f));
    text.y += bar;
    text.h -= bar;
  }
  return text;
}

// How many visible rows lie between the top line and `end` (exclusive), as
// pixels from the top of the text: lines inside a folded block take none.
// Counting stops past `enough`, as nothing further changes.
static
auto _EdRowsDown(const Editor &editor, I32 top, I32 end, F32 line_height, F32 offset, F32 enough) -> F32
{
  if (editor.folded_lines.empty()) return offset + (F32)(end - top) * line_height;
  F32 y = offset;
  for (I32 l = top; l < end && y <= enough; l++) {
    bool hidden = false;
    for (const FoldRange &range : editor.fold_ranges) {
      if (l > range.start_line && l <= range.end_line && editor.folded_lines.count(range.start_line)) { hidden = true; break; }
    }
    if (!hidden) y += line_height;
  }
  return y;
}

// The header line as the text draws it: its colored segments, from the
// text's left edge (scrolled sideways with it), and its number in the gutter.
static
auto _EdDrawHeaderLine(Editor &editor, GfxBuilder &gfx, ResourcePack &resources, I32 line, Rect row, F32 text_x) -> void
{
  const std::string &data = editor.buffer.lines[line].data;
  I32 tab_width = resources.tab_width;
  Rgba gutter_color = editor.hl.GetOr(editor.hl.Map("editor.gutter.text"), {0xFFFFFFAA}).color;
  Rgba text_color = editor.hl.GetOr(editor.hl.Map("editor.text"), {0xEEEEEEFF}).color;

  char number[32];
  SDL_itoa(line + 1, number, 10);
  char widest[32];
  snprintf(widest, sizeof(widest), "%03d\n", (int)editor.buffer.lines.size());
  F32 number_w = GetTextSize(resources, "font.code", widest).x;
  Vector2f number_size = GetTextSize(resources, "font.code", number);
  F32 number_x = row.x + BREAKPOINT_COLUMN_W + FOLD_COLUMN_W + LINE_NUMBER_PADDING + number_w - number_size.x;
  gfx.AddText("font.code", number, gutter_color, {number_x, row.y + (row.h - number_size.y) / 2, number_size.x, number_size.y});

  gfx.BeginClip({text_x, row.y, row.x + row.w - text_x, row.h});
  F32 x = text_x - editor.view.scroll_x;
  auto draw = [&](I32 from, I32 to, Rgba color) {
    from = std::clamp<I32>(from, 0, (I32)data.size());
    to = std::clamp<I32>(to, from, (I32)data.size());
    if (from == to) return;
    I32 vcol = TabsVisualColumn(data, from, tab_width);
    std::string shown = TabsExpand(std::string_view(data).substr(from, to - from), vcol, tab_width);
    F32 left = GetTextSize(resources, "font.code", TabsExpand(std::string_view(data).substr(0, from), 0, tab_width)).x;
    Vector2f size = GetTextSize(resources, "font.code", shown);
    gfx.AddText("font.code", shown, color, {x + left, row.y + (row.h - size.y) / 2, size.x, size.y});
  };
  const std::vector<TextLine> &lines = editor.GetHighlights();
  if (line < (I32)lines.size() && !lines[line].segments.empty()) {
    for (const TextSeg &seg : lines[line].segments) {
      if (seg.range.from.line != line) continue;
      // Segment columns are characters; `draw` takes bytes of `data`.
      I32 from = (I32)Utf8::ByteOfGlyph(data, (UZ)seg.range.from.column);
      I32 to = seg.range.to.line == line ? (I32)Utf8::ByteOfGlyph(data, (UZ)seg.range.to.column) : (I32)data.size();
      draw(from, to, seg.color);
    }
  } else {
    draw(0, (I32)data.size(), text_color);
  }
  gfx.EndClip();
}

static
auto _EdDrawSticky(Editor &editor, GfxBuilder &gfx, ResourcePack &resources, Rect text, Rgba bg, Rgba border) -> void
{
  F32 lh = _EdCodeLineHeight(resources);
  F32 scroll = editor.view.scroll;
  if (lh <= 0 || scroll <= 0) return;
  I32 top = (I32)std::floor(scroll / lh);
  F32 offset = -std::fmod(scroll, lh);
  F32 enough = (F32)Editor::STICKY_SCROLL_MAX_LINES * lh + lh;

  for (const EditorScope &scope : editor.ScopesAt(top)) {
    if (scope.header_line >= top) break;   // outermost first: the rest start lower
    if (editor.sticky_hits.size() >= (size_t)Editor::STICKY_SCROLL_MAX_LINES) break;
    F32 row_top = (F32)editor.sticky_hits.size() * lh;
    // Where the block's last line is drawn: the row rides up on it.
    F32 end_y = _EdRowsDown(editor, top, scope.end_line, lh, offset, enough);
    if (end_y + lh <= row_top) break;
    editor.sticky_hits.push_back({scope.header_line, {editor.rect.x, text.y + std::min(row_top, end_y), editor.rect.w, lh}});
  }
  if (editor.sticky_hits.empty()) return;

  // Innermost first, so a row sliding up goes under the one above it.
  gfx.BeginClip(text);
  char widest[32];
  snprintf(widest, sizeof(widest), "%03d\n", (int)editor.buffer.lines.size());
  F32 text_x = text.x + BREAKPOINT_COLUMN_W + FOLD_COLUMN_W + GetTextSize(resources, "font.code", widest).x + LINE_NUMBER_PADDING * 3;
  for (size_t i = editor.sticky_hits.size(); i-- > 0;) {
    const StickyHit &hit = editor.sticky_hits[i];
    gfx.AddRect(bg, hit.rect);
    _EdDrawHeaderLine(editor, gfx, resources, hit.line, hit.rect, text_x);
  }
  F32 bottom = 0;
  for (const StickyHit &hit : editor.sticky_hits) bottom = std::max(bottom, hit.rect.y + hit.rect.h);
  gfx.AddRect(border, {editor.rect.x, bottom, editor.rect.w, 1});
  gfx.EndClip();

  // The rows cover the top of the scrollbar: draw it again over them.
  if (editor.vscrollbar.Visible()) {
    gfx.BeginClip({text.x, text.y, text.w, bottom + 1 - text.y});
    editor.vscrollbar.Draw(gfx);
    gfx.EndClip();
  }
}

static
auto _EdDrawBreadcrumbs(Editor &editor, GfxBuilder &gfx, ResourcePack &resources, Rgba bg, Rgba border) -> void
{
  Rect bar = editor.rect;
  bar.h = editor.TextRect().y - editor.rect.y;
  if (bar.h <= 0) return;
  gfx.AddRect(bg, bar);
  gfx.AddRect(border, {bar.x, bar.y + bar.h - 1, bar.w, 1});

  std::string root = Editor::project_root_for ? Editor::project_root_for(editor) : std::string();
  std::vector<Breadcrumb> crumbs = editor.Breadcrumbs(root);
  if (crumbs.empty()) return;

  Rgba path_color = editor.hl.GetOr(editor.hl.Map("editor.gutter.text"), {0xFFFFFFAA}).color;
  Rgba scope_color = editor.hl.GetOr(editor.hl.Map("editor.text"), {0xEEEEEEFF}).color;
  const char *separator = "\xe2\x80\xba"; // ›
  const F32 pad = 6.0f;
  F32 sep_w = GetTextSize(resources, "font.ui", separator).x;
  std::vector<F32> widths;
  F32 total = 0;
  for (const Breadcrumb &crumb : crumbs) {
    widths.push_back(GetTextSize(resources, "font.ui", crumb.label).x + pad * 2);
    total += widths.back() + sep_w;
  }
  // Too long for the bar: the crumbs nearest the cursor are kept.
  size_t first = 0;
  F32 room = bar.w - pad * 2;
  while (first + 1 < crumbs.size() && total > room) total -= widths[first++] + sep_w;

  gfx.BeginClip(bar);
  F32 x = bar.x + pad;
  for (size_t i = first; i < crumbs.size(); i++) {
    if (i > first) {
      Vector2f size = GetTextSize(resources, "font.ui", separator);
      gfx.AddText("font.ui", separator, path_color, {x, bar.y + (bar.h - size.y) / 2, size.x, size.y});
      x += sep_w;
    }
    Rect hit = {x, bar.y, widths[i], bar.h - 1};
    Vector2f size = GetTextSize(resources, "font.ui", crumbs[i].label);
    gfx.AddText("font.ui", crumbs[i].label, crumbs[i].line < 0 ? path_color : scope_color,
                {x + pad, bar.y + (bar.h - size.y) / 2, size.x, size.y});
    editor.breadcrumb_hits.push_back({std::move(crumbs[i]), hit});
    x += widths[i];
  }
  gfx.EndClip();
}

void Editor::DrawScopeBars(GfxBuilder &gfx, ResourcePack &resources)
{
  this->sticky_hits.clear();
  this->breadcrumb_hits.clear();
  if (!_EdHasScopeBars(*this)) return;
  // Opaque, whatever the theme: they hide the text under them.
  Rgba bg = this->hl.GetOr(this->hl.Map("editor.background"), {0x222222FF}).color | 0xFF;
  Rgba border = this->hl.GetOr(this->hl.Map("editor.gutter.border"), {0xFFFFFF22}).color;
  // No sticky rows with word wrap: a row of the view isn't a line there.
  if (this->sticky_scroll && !this->word_wrap) _EdDrawSticky(*this, gfx, resources, this->TextRect(), bg, border);
  if (this->show_breadcrumbs) _EdDrawBreadcrumbs(*this, gfx, resources, bg, border);
}

// The cursor to the header's first non-blank column, scrolled into view below
// the rows that would be pinned over it.
static
auto _EdGoToHeader(Editor &editor, I32 line) -> void
{
  line = std::clamp<I32>(line, 0, std::max<I32>(0, (I32)editor.buffer.lines.size() - 1));
  const std::string &data = editor.buffer.lines[line].data;
  I32 column = 0;
  while (column < (I32)data.size() && (data[column] == ' ' || data[column] == '\t')) column++;
  editor.extra_cursors.clear();
  editor.cursor_a = editor.cursor_b = {line, column};
  _EdFocusCursor(editor);
  if (editor.sticky_scroll && !editor.word_wrap) {
    I32 above = 0;
    for (const EditorScope &scope : editor.ScopesAt(line)) {
      if (scope.header_line < line && above < Editor::STICKY_SCROLL_MAX_LINES) above++;
    }
    F32 lh = _EdCodeLineHeight(editor.res);
    F32 highest = std::max(0.0f, (F32)(line - above) * lh);
    if (editor.target_scroll > highest) editor.target_scroll = highest;
  }
}

bool Editor::ClickScopeBars(F32 x, F32 y)
{
  auto in = [&](const Rect &r) { return x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h; };
  if (this->show_breadcrumbs && _EdHasScopeBars(*this) && x >= rect.x && x < rect.x + rect.w &&
      y >= rect.y && y < this->TextRect().y) {
    for (const BreadcrumbHit &hit : this->breadcrumb_hits) {
      if (in(hit.rect) && hit.crumb.line >= 0) { _EdGoToHeader(*this, hit.crumb.line); break; }
    }
    return true; // the bar itself isn't text
  }
  if (y < this->TextRect().y) return false;
  // Outermost first: a row sliding under the one above it is hidden there.
  for (const StickyHit &hit : this->sticky_hits) {
    if (in(hit.rect)) { _EdGoToHeader(*this, hit.line); return true; }
  }
  return false;
}
