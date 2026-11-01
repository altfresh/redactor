#include "MarkdownView.hpp"
#include "Basics/Box.hpp"
#include "Basics/Math.hpp"
#include "Basics/TempStringBuf.hpp"
#include "Ext/Treesitter.hpp"
#include "RedactorApp.hpp"
#include "RedactorWindow.hpp"
#include "Gfx/ResourcePack.hpp"
#include "TextEngine/Buffer.hpp"
#include "TextEngine/TextEngine.hpp"
#include "UI/Builder.hpp"
#include "UI/Focus.hpp"
#include <cmath>

static constexpr Rgba MD_COLOR_DIM     = 0x8A8A8AFF;
static constexpr Rgba MD_COLOR_TEXT    = 0xDDDDDDFF;
static constexpr Rgba MD_COLOR_CODE    = 0xE6C07BFF;
static constexpr Rgba MD_COLOR_CODE_BG = 0x262626FF;
static constexpr Rgba MD_COLOR_LINK    = 0x7AA2F7FF;
static constexpr Rgba MD_COLOR_HEADING = 0xFFFFFFFF;
static constexpr Rgba MD_COLOR_BORDER  = 0x444444FF;
static constexpr Rgba MD_COLOR_HOVER   = 0x444444FF;

auto MarkdownView::FontFor(U8 style) -> const char *
{
  return MdFontId(style);
}

// How far above its baseline `style`'s font reaches: text is drawn from its
// element's top, so the baseline sits this far down.
static F32 _MdAscent(UiBuilder &ui, U8 style)
{
  TTF_Font *font = ui.res->GetFont(MarkdownView::FontFor(style));
  return font ? (F32)TTF_GetFontAscent(font) : 0;
}

static F32 _MdTextWidth(ResourcePack &res, std::string_view font_id, std::string_view text)
{
  return (F32)res.MeasureWidth(res.GetFont(font_id), text);
}

auto MarkdownView::Measure(UiBuilder &ui, F32 scale, U8 style, std::string_view text) -> F32
{
  std::string key;
  key.reserve(text.size() + 1);
  key += (char)(style & (MD_CODE | MD_BOLD | MD_ITALIC | MD_HEADING_SIZE)); // the font is all that matters
  key += text;
  auto it = this->measure_cache.find(key);
  if (it != this->measure_cache.end()) return it->second;

  const char *font_id = FontFor(style);
  F32 w = _MdTextWidth(*ui.res, font_id, text);
  FontPhase phase = ui.res->font_phase;
  ui.res->SetFontPhase(FontPhase::RENDER);
  F32 drawn = _MdTextWidth(*ui.res, font_id, text);
  ui.res->SetFontPhase(phase);
  if (scale > 0) w = Math::Max(w, drawn / scale);

  if (this->measure_cache.size() > 50000) this->measure_cache.clear();
  this->measure_cache.emplace(std::move(key), w);
  return w;
}

auto MarkdownView::ElementWidth(UiBuilder &ui, U8 style, std::string_view text) -> F32
{
  std::string key;
  key.reserve(text.size() + 1);
  key += (char)(0x80 | (style & (MD_CODE | MD_BOLD | MD_ITALIC | MD_HEADING_SIZE)));
  key += text;
  auto it = this->measure_cache.find(key);
  if (it != this->measure_cache.end()) return it->second;
  F32 w = _MdTextWidth(*ui.res, FontFor(style), text);
  this->measure_cache.emplace(std::move(key), w);
  return w;
}

static constexpr Rgba MD_COLOR_SELECTED = 0x3B5B8CFF;

// A line's text as it's copied: its segments in order, a tab where a table's
// cell starts, and a space where the layout leaves a gap (a list's bullet from
// its text). `starts` gets where each segment begins in `text`.
static void _MdFlatten(const MdLine &line, const MdMeasure &measure, std::string &text, std::vector<size_t> &starts)
{
  text.clear();
  starts.clear();
  size_t column = 0;
  const MdSegment *prev = nullptr;
  for (const MdSegment &seg : line.segments) {
    if (!line.columns.empty()) {
      size_t c = 0;
      while (c + 2 < line.columns.size() && seg.x >= line.columns[c + 1]) c++;
      if (c > column) {
        text += '\t';
        column = c;
      }
    } else if (prev && seg.x > prev->x + measure(prev->style, prev->text) + 0.5f) {
      text += ' ';
    }
    starts.push_back(text.size());
    text += seg.text;
    prev = &seg;
  }
}

// A stretch of a line's text, and whether the selection covers it.
struct _MdRange
{
  size_t from, to;
  bool selected;
};

// Splits [a, b) of line `line`'s text where the selection starts and ends.
static void _MdSplitRange(const MdSelection &sel, int line, size_t a, size_t b, std::vector<_MdRange> &out)
{
  if (a >= b) return;
  if (sel.empty() || line < sel.Start().line || line > sel.End().line) {
    out.push_back({a, b, false});
    return;
  }
  size_t lo = line == sel.Start().line ? sel.Start().at : 0;
  size_t hi = line == sel.End().line ? sel.End().at : (size_t)-1;
  size_t s = Math::Max(a, Math::Min(lo, b));
  size_t e = Math::Max(a, Math::Min(hi, b));
  if (s > a) out.push_back({a, s, false});
  if (e > s) out.push_back({s, e, true});
  if (b > e) out.push_back({e, b, false});
}

auto MarkdownView::Layout(RedactorWindow &window, UiBuilder &ui, U64 key, const std::string &text, F32 width,
                          bool dim, std::string_view image_base) -> Cache &
{
  if (this->measure_scale != window.scale) {
    // Widths (and so every layout) change with the UI scale.
    this->measure_scale = window.scale;
    this->measure_cache.clear();
    this->cache.clear();
  }
  Cache &entry = this->cache[key];
  ResourcePack &res = window.res.pack;
  if (entry.width != width || entry.text != text || entry.image_base != image_base ||
      entry.images_generation != res.file_images.generation) {
    MdMeasure measure = [&](U8 style, std::string_view t) { return this->Measure(ui, window.scale, style, t); };
    // Images by their files' paths, loaded as they're asked for.
    MdImageSize image_size = [&](std::string_view src) -> std::optional<MdImageExtent> {
      std::string path = ResolveImagePath(image_base, src);
      const FileImages::Entry *image = res.file_images.Get(res, path);
      if (!image) return std::nullopt;
      return MdImageExtent{image->w, image->h, path};
    };
    entry.text = text;
    entry.width = width;
    entry.image_base = image_base;
    entry.doc = MdParse(text);
    entry.lines = MdLayoutDoc(entry.doc, width, measure, {}, image_size);
    entry.images_generation = res.file_images.generation;
    entry.line_text.clear();
    std::string line_text;
    std::vector<size_t> starts;
    for (const MdLine &line : entry.lines) {
      _MdFlatten(line, measure, line_text, starts);
      entry.line_text.push_back(line_text);
    }
    entry.code_colors.assign(entry.doc.blocks.size(), {});
    if (!dim) { // dimmed text stays plain
      for (size_t b = 0; b < entry.doc.blocks.size(); b++) {
        const MdBlock &block = entry.doc.blocks[b];
        if (block.kind == MdBlockKind::CODE && !block.lang.empty()) {
          entry.code_colors[b] = MdHighlightCode(window.app->hl, block.lang, MdCodeLines(block.code));
        }
      }
    }
  }
  return entry;
}

auto MarkdownView::ContentWidth(RedactorWindow &window, UiBuilder &ui, U64 key, const std::string &text, F32 width,
                                bool dim, std::string_view image_base) -> F32
{
  Cache &entry = this->Layout(window, ui, key, text, width, dim, image_base);
  MdLayoutStyle layout_style;
  F32 widest = 0;
  for (const MdLine &line : entry.lines) {
    F32 w = line.indent;
    if (line.kind == MdLineKind::CODE) w += 2 * layout_style.code_padding;
    if (line.kind == MdLineKind::IMAGE) {
      w += line.image_w;
    } else if (!line.segments.empty()) {
      const MdSegment &last = line.segments.back();
      w += last.x + this->Measure(ui, window.scale, last.style, last.text);
    }
    widest = Math::Max(widest, w);
  }
  return Math::Min(widest + 1, width);
}

auto MarkdownView::ContentHeight(UiBuilder &ui, U64 key, size_t max_lines) -> F32
{
  auto it = this->cache.find(key);
  if (it == this->cache.end()) return 0;
  auto height = [&](const char *font_id) {
    TTF_Font *font = ui.res->GetFont(font_id);
    return font ? (F32)TTF_GetFontHeight(font) : 20.0f;
  };
  F32 text_h = height("font.ui"), code_h = height("font.ui.code") + 2;
  // By heading level: H1-H3 are larger.
  F32 heading_h[4] = {text_h, height("font.ui.h1"), height("font.ui.h2"), height("font.ui.h3")};
  F32 total = 0;
  size_t count = Math::Min(it->second.lines.size(), max_lines);
  for (size_t l = 0; l < count; l++) {
    const MdLine &line = it->second.lines[l];
    total += line.gap_before;
    if (line.kind == MdLineKind::RULE) total += 9;
    else if (line.kind == MdLineKind::CODE) total += code_h;
    else if (line.kind == MdLineKind::IMAGE) total += line.image_h;
    else total += line.heading >= 1 && line.heading <= 3 ? heading_h[line.heading] : text_h;
  }
  return total;
}

auto MarkdownView::HeadingTop(UiBuilder &ui, U64 key, std::string_view slug) -> std::optional<F32>
{
  auto it = this->cache.find(key);
  if (it == this->cache.end()) return std::nullopt;
  int block = MdFindHeading(it->second.doc, slug);
  if (block < 0) return std::nullopt;
  for (size_t l = 0; l < it->second.lines.size(); l++) {
    // Its text, not the gap above it: it then sits as far down as the
    // first heading of a page does.
    if (it->second.lines[l].block == block) return this->ContentHeight(ui, key, l) + it->second.lines[l].gap_before;
  }
  return std::nullopt;
}

auto MarkdownView::Put(RedactorWindow &window, UiBuilder &ui, U64 key, const std::string &text, F32 width,
                       const Options &options) -> size_t
{
  Cache &entry = this->Layout(window, ui, key, text, width, options.dim, options.image_base);
  MdLayoutStyle layout_style;
  Rgba color = options.color;
  bool dim = options.dim;
  const MdSelection none;
  const MdSelection &sel = options.selectable ? options.selection : none;
  if (options.selectable) entry.pieces.clear();
  size_t piece_n = 0; // numbers the pieces' IDs within this reply

  // Opens a piece of line `l`'s text (bytes [from, to) of it) as a row of its
  // own: it's found by clicks through its ID, and drawn selected if so. True
  // if it opened one; the caller ends it.
  auto open_piece = [&](size_t l, size_t from, size_t to, U8 style, bool selected, int link = -1) {
    if (!options.selectable) return false;
    ui.BeginRow();
    ui.SetID(TempStringBuf::Fmt("mdp_%llx_%zu_%zu", (unsigned long long)key, l, piece_n).data);
    // Not a hover target: a link under it keeps its hover and clicks.
    ui.SetInteractive(false);
    entry.pieces.push_back({ui.current->hash, (int)l, from, to, style, link});
    piece_n++;
    if (selected) ui.SetColor(MD_COLOR_SELECTED);
    return true;
  };

  size_t count = Math::Min(entry.lines.size(), options.max_lines);
  ui.BeginColumn();
    ui.SetDims(ui.DimProp(1), ui.DimAuto());
    for (size_t l = 0; l < count; l++) {
      const MdLine &line = entry.lines[l];
      if (line.gap_before > 0) ui.InsertGap(0, line.gap_before);

      if (line.kind == MdLineKind::RULE) {
        ui.InsertGap(0, 4);
        ui.BeginRow();
          ui.SetDims(ui.DimProp(1), ui.DimPx(1));
          ui.SetColor(MD_COLOR_BORDER);
        ui.End();
        ui.InsertGap(0, 4);
        continue;
      }

      ui.BeginRow();
        ui.SetDims(ui.DimProp(1), ui.DimAuto());
        // Blockquote bars, then the list indent.
        for (int q = 0; q < line.quote; q++) {
          ui.BeginColumn();
            ui.SetDims(ui.DimPx(3), ui.DimProp(1));
            ui.SetColor(MD_COLOR_BORDER);
          ui.End();
          ui.InsertGap(layout_style.quote_step - 3, 0);
        }
        F32 indent = line.indent - line.quote * layout_style.quote_step;
        if (indent > 0) ui.InsertGap(indent, 0);

        if (line.kind == MdLineKind::IMAGE) {
          // Looking it up also notices its file changed (FileImages), which
          // lays the text out again at the new size. Clicking it opens it.
          const FileImages::Entry *image = window.res.pack.file_images.Get(window.res.pack, line.image);
          int link = line.segments.empty() ? -1 : line.segments[0].link;
          ui.BeginRow();
            if (link >= 0 && link < (int)entry.doc.links.size() && options.on_link) {
              ui.SetID(TempStringBuf::Fmt("md_%llx_%zu_img", (unsigned long long)key, l).data);
              ui.SetPointerCursor();
              if (ui.IsClicked()) options.on_link(entry.doc.links[link]);
            }
            if (image) ui.MediaImage(image->res_id, line.image_w, ExactColor{0xFFFFFFFF});
            else ui.InsertGap(line.image_w, line.image_h);
          ui.End();
          ui.End(); // the line
          continue;
        }

        ui.BeginRow();
          ui.SetDims(ui.DimProp(1), ui.DimAuto());
          if (line.kind == MdLineKind::CODE) {
            ui.SetColor(MD_COLOR_CODE_BG);
            ui.SetPadding(layout_style.code_padding, 1);
          }
          if (line.header_row) ui.SetBorder(0, MD_COLOR_BORDER, 0, 0);

          // A highlighted code line: its text in colored pieces.
          const std::vector<CodeRun> *runs = nullptr;
          if (line.kind == MdLineKind::CODE && line.code_block >= 0 &&
              (size_t)line.code_block < entry.code_colors.size() &&
              line.code_line < entry.code_colors[line.code_block].size() && !line.segments.empty()) {
            runs = &entry.code_colors[line.code_block][line.code_line];
          }
          if (runs && !runs->empty()) {
            const std::string &code = line.segments[0].text;
            size_t from = line.code_col, to = line.code_col + code.size();
            size_t at = from;
            auto put = [&](size_t a, size_t b, Rgba c) {
              // Offsets in the line's text are the code's, from its start.
              std::vector<_MdRange> parts;
              _MdSplitRange(sel, (int)l, a - from, b - from, parts);
              for (const _MdRange &part : parts) {
                bool piece = open_piece(l, part.from, part.to, MD_CODE, part.selected);
                ui.MediaText(FontFor(MD_CODE), std::string_view(code).substr(part.from, part.to - part.from), c);
                if (piece) ui.End();
              }
            };
            for (const CodeRun &run : *runs) {
              size_t a = Math::Max((size_t)run.start, at), b = Math::Min((size_t)run.end, to);
              if (b <= a) continue;
              put(at, a, MD_COLOR_TEXT);
              put(a, b, run.color);
              at = b;
            }
            put(at, to, MD_COLOR_TEXT);
            ui.End(); // the code row
            ui.End(); // the line
            continue;
          }

          // Fonts of different sizes on one line (inline code in text, in a
          // heading) share a baseline: each drawn lower by how much less
          // its font rises above it than the line's tallest.
          F32 line_ascent = 0;
          for (const MdSegment &seg : line.segments) line_ascent = Math::Max(line_ascent, _MdAscent(ui, seg.style));

          // The line's segments as drawn: each split where the selection
          // starts and ends. `from` is where it starts in the line's text.
          struct DrawnSeg
          {
            MdSegment seg;
            size_t from;
            bool selected;
          };
          std::vector<DrawnSeg> drawn;
          std::string flat;
          std::vector<size_t> starts;
          MdMeasure measure = [&](U8 style, std::string_view t) { return this->Measure(ui, window.scale, style, t); };
          _MdFlatten(line, measure, flat, starts);
          std::vector<_MdRange> parts;
          for (size_t g = 0; g < line.segments.size(); g++) {
            const MdSegment &seg = line.segments[g];
            size_t s0 = starts[g];
            parts.clear();
            _MdSplitRange(sel, (int)l, s0, s0 + seg.text.size(), parts);
            for (const _MdRange &part : parts) {
              MdSegment piece = seg;
              size_t cut = part.from - s0;
              piece.text = seg.text.substr(cut, part.to - part.from);
              if (cut > 0) piece.x = seg.x + this->Measure(ui, window.scale, seg.style, std::string_view(seg.text).substr(0, cut));
              drawn.push_back({piece, part.from, part.selected});
            }
          }

          F32 x = 0;
          for (size_t g = 0; g < drawn.size(); g++) {
            const MdSegment &seg = drawn[g].seg;
            // x is where the UI builder has got to: elements are as wide as
            // the layout font says, which can fall short of seg.x.
            if (seg.x > x + 0.5f) ui.InsertGap(seg.x - x, 0);
            x = Math::Max(x, seg.x) + this->ElementWidth(ui, seg.style, seg.text);

            Rgba seg_color = color;
            if (line.kind == MdLineKind::CODE) seg_color = dim ? MD_COLOR_DIM : MD_COLOR_TEXT;
            else if (seg.style & MD_CODE) seg_color = dim ? MD_COLOR_DIM : MD_COLOR_CODE;
            else if (seg.style & MD_LINK) seg_color = MD_COLOR_LINK;
            else if (line.heading > 0 && !dim) seg_color = MD_COLOR_HEADING;
            else if (seg.style & MD_STRIKE) seg_color = MD_COLOR_DIM;
            bool code_span = (seg.style & MD_CODE) && line.kind != MdLineKind::CODE;
            bool link = seg.link >= 0 && options.on_link;
            F32 drop = line_ascent - _MdAscent(ui, seg.style);
            bool dropped = drop > 0.5f;
            // Copied from the text's own style, so a heading's bold isn't a <strong>.
            bool piece = open_piece(l, drawn[g].from, drawn[g].from + seg.text.size(), seg.own, drawn[g].selected,
                                    seg.link);
            if (dropped) {
              ui.BeginColumn();
              ui.InsertGap(0, drop);
            }

            if (link || code_span) {
              ui.BeginRow();
                bool hovered = false;
                if (link) {
                  ui.SetID(TempStringBuf::Fmt("md_%llx_%zu_%zu", (unsigned long long)key, l, g).data);
                  ui.SetPointerCursor();
                  hovered = ui.IsHovered();
                  if (ui.IsClicked() && seg.link < (int)entry.doc.links.size()) {
                    options.on_link(entry.doc.links[seg.link]);
                  }
                }
                if (hovered) ui.SetColor(MD_COLOR_HOVER);
                else if (code_span) ui.SetColor(MD_COLOR_CODE_BG);
                ui.MediaText(FontFor(seg.style), seg.text, seg_color);
              ui.End();
            } else {
              ui.MediaText(FontFor(seg.style), seg.text, seg_color);
            }
            if (dropped) ui.End();
            if (piece) ui.End();
          }
          if (line.segments.empty()) ui.MediaText("font.ui", " ", color);
        ui.End();
      ui.End();
    }
  ui.End();
  return entry.lines.size();
}

auto MarkdownView::PositionAt(FocusManager &focus, ResourcePack &res, U64 key, Vector2f point, bool nearest)
  -> std::optional<MdPos>
{
  auto it = this->cache.find(key);
  if (it == this->cache.end()) return std::nullopt;
  const Cache &entry = it->second;
  auto inside = [](const Rect &r, Vector2f p) { return p.x >= r.x && p.x < r.x + r.w && p.y >= r.y && p.y < r.y + r.h; };

  // The piece holding the point; else, with `nearest`, the one closest to it
  // (by rows first, so a drag past the text's end still lands on its line).
  const Piece *found = nullptr;
  Rect found_rect = {};
  for (const Piece &piece : entry.pieces) {
    FocusElement *elem = focus.Get(piece.hash);
    if (elem && inside(elem->rect, point)) {
      found = &piece;
      found_rect = elem->rect;
      break;
    }
  }
  if (!found && nearest) {
    F32 best_dy = 0, best_dx = 0;
    for (const Piece &piece : entry.pieces) {
      FocusElement *elem = focus.Get(piece.hash);
      if (!elem) continue;
      const Rect &r = elem->rect;
      F32 dy = point.y < r.y ? r.y - point.y : (point.y > r.y + r.h ? point.y - (r.y + r.h) : 0);
      F32 dx = point.x < r.x ? r.x - point.x : (point.x > r.x + r.w ? point.x - (r.x + r.w) : 0);
      if (!found || dy < best_dy || (dy == best_dy && dx < best_dx)) {
        found = &piece;
        found_rect = r;
        best_dy = dy;
        best_dx = dx;
      }
    }
  }
  if (!found || found->line < 0 || (size_t)found->line >= entry.line_text.size()) return std::nullopt;

  // The character boundary whose text is nearest the point's x.
  std::string_view text = std::string_view(entry.line_text[found->line]).substr(found->from, found->to - found->from);
  F32 rel = point.x - found_rect.x;
  size_t best = 0;
  F32 best_gap = std::fabs(rel);
  for (size_t next = 1; next <= text.size(); next++) {
    if (next < text.size() && ((U8)text[next] & 0xC0) == 0x80) continue; // inside a character
    F32 width = GetTextSize(res, FontFor(found->style), text.substr(0, next)).x;
    F32 gap = std::fabs(width - rel);
    if (gap < best_gap) {
      best_gap = gap;
      best = next;
    }
  }
  return MdPos{found->line, found->from + best};
}

auto MarkdownView::SelectedText(U64 key, const MdSelection &sel) const -> std::string
{
  auto it = this->cache.find(key);
  if (it == this->cache.end() || sel.empty()) return "";
  const Cache &entry = it->second;
  MdPos from = sel.Start(), to = sel.End();
  std::string out;
  for (int l = from.line; l <= to.line && l < (int)entry.line_text.size(); l++) {
    const std::string &text = entry.line_text[l];
    size_t a = l == from.line ? Math::Min(from.at, text.size()) : 0;
    size_t b = l == to.line ? Math::Min(to.at, text.size()) : text.size();
    if (l > from.line) {
      // A wrap joins the lines it split (the text had a space there, or not);
      // code wrapped in the panel is one line; anything else is a line break.
      const MdLine &line = entry.lines[l];
      const std::string &before = entry.line_text[l - 1];
      if (line.kind == MdLineKind::CODE && line.code_col > 0) {
        // no separator
      } else if (line.wrapped && !line.hard_break && line.kind != MdLineKind::TABLE_ROW) {
        if (before.empty() || before.back() != ' ') out += ' ';
      } else {
        out += '\n';
      }
    }
    if (b > a) out.append(text, a, b - a);
  }
  return out;
}

static std::string _MdHtmlEscape(std::string_view text)
{
  std::string out;
  out.reserve(text.size());
  for (char c : text) {
    switch (c) {
    case '&': out += "&amp;"; break;
    case '<': out += "&lt;"; break;
    case '>': out += "&gt;"; break;
    case '"': out += "&quot;"; break;
    default: out += c;
    }
  }
  return out;
}

// Text in a run's style, as elements (none for plain text). No tabs in it.
static std::string _MdStyled(std::string_view text, U8 style, int link, const MdDoc &doc)
{
  std::string out = _MdHtmlEscape(text);
  if (style & MD_CODE) out = "<code>" + out + "</code>";
  if (style & MD_STRIKE) out = "<s>" + out + "</s>";
  if (style & MD_ITALIC) out = "<em>" + out + "</em>";
  if (style & MD_BOLD) out = "<strong>" + out + "</strong>";
  if (link >= 0 && link < (int)doc.links.size()) {
    out = "<a href=\"" + _MdHtmlEscape(doc.links[link]) + "\">" + out + "</a>";
  }
  return out;
}

// Line `l`'s text from byte `a` to `b` as HTML, split into cells at its tabs
// (table rows). Text no piece covers (a list's bullet gap) is plain.
static std::vector<std::string> _MdLineHtml(const MarkdownView::Cache &entry, int l, size_t a, size_t b)
{
  std::vector<std::string> cells(1);
  std::string_view text = entry.line_text[l];
  auto emit = [&](std::string_view part_text, U8 style, int link) {
    size_t start = 0;
    while (true) {
      size_t tab = part_text.find('\t', start);
      std::string_view part = part_text.substr(start, tab == std::string_view::npos ? tab : tab - start);
      if (!part.empty()) cells.back() += _MdStyled(part, style, link, entry.doc);
      if (tab == std::string_view::npos) break;
      cells.emplace_back();
      start = tab + 1;
    }
  };
  size_t pos = a;
  for (const MarkdownView::Piece &piece : entry.pieces) {
    if (piece.line != l) continue;
    size_t from = Math::Max(piece.from, pos), to = Math::Min(piece.to, b);
    if (to <= from) continue;
    if (from > pos) emit(text.substr(pos, from - pos), MD_PLAIN, -1);
    emit(text.substr(from, to - from), piece.style, piece.link);
    pos = to;
  }
  if (pos < b) emit(text.substr(pos, b - pos), MD_PLAIN, -1);
  return cells;
}

// Whether `head` (a block's first line) starts a list item: a text line with
// the block's bullet or number.
static bool _MdIsListItem(const MarkdownView::Cache &entry, const MdLine &head)
{
  return head.block >= 0 && head.kind == MdLineKind::TEXT && head.heading == 0 &&
         !entry.doc.blocks[head.block].marker.empty();
}

// The selected lines first..last, all of one block, as the block's element.
static std::string _MdBlockHtml(const MarkdownView::Cache &entry, MdPos from, MdPos to, int first, int last)
{
  auto span = [&](int l) {
    size_t n = entry.line_text[l].size();
    size_t a = l == from.line ? Math::Min(from.at, n) : 0;
    size_t b = l == to.line ? Math::Min(to.at, n) : n;
    return std::make_pair(a, b);
  };
  const MdLine &head = entry.lines[first];

  if (head.kind == MdLineKind::CODE) {
    std::string code;
    for (int l = first; l <= last; l++) {
      auto [a, b] = span(l);
      // A code line wrapped in the panel continues the one before it.
      if (l > first && entry.lines[l].code_col == 0) code += '\n';
      code += _MdHtmlEscape(std::string_view(entry.line_text[l]).substr(a, b - a));
    }
    return "<pre><code>" + code + "</code></pre>";
  }

  if (head.kind == MdLineKind::IMAGE) {
    // The image, by its source as written, with its alt text.
    const MdBlock &block = entry.doc.blocks[head.block];
    return "<p><img src=\"" + _MdHtmlEscape(block.src) + "\" alt=\"" + _MdHtmlEscape(entry.line_text[first]) + "\"></p>";
  }

  if (head.kind == MdLineKind::TABLE_ROW) {
    std::string out = "<table>";
    for (int l = first; l <= last; l++) {
      auto [a, b] = span(l);
      const char *cell_tag = entry.lines[l].header_row ? "th" : "td";
      out += "<tr>";
      for (const std::string &cell : _MdLineHtml(entry, l, a, b)) {
        out += std::string("<") + cell_tag + ">" + cell + "</" + cell_tag + ">";
      }
      out += "</tr>";
    }
    return out + "</table>";
  }

  // Wrapped lines join as they do in plain text; a line break is a <br>.
  std::string body;
  for (int l = first; l <= last; l++) {
    auto [a, b] = span(l);
    if (l > first) {
      const MdLine &line = entry.lines[l];
      if (line.hard_break) {
        body += "<br>";
      } else if (line.wrapped) {
        const std::string &before = entry.line_text[l - 1];
        if (before.empty() || before.back() != ' ') body += ' ';
      }
    }
    for (const std::string &cell : _MdLineHtml(entry, l, a, b)) body += cell;
  }
  if (head.heading > 0) {
    std::string tag = "h" + std::to_string(Math::Min(head.heading, 6));
    return "<" + tag + ">" + body + "</" + tag + ">";
  }
  if (_MdIsListItem(entry, head)) {
    // The bullet or number is the list's, not the text's.
    const std::string &marker = entry.doc.blocks[head.block].marker;
    std::string escaped = _MdHtmlEscape(marker);
    if (body.compare(0, escaped.size(), escaped) == 0) {
      body.erase(0, escaped.size());
      while (!body.empty() && body.front() == ' ') body.erase(0, 1);
    }
    return "<li>" + body + "</li>";
  }
  if (head.quote > 0) return "<blockquote><p>" + body + "</p></blockquote>";
  return "<p>" + body + "</p>";
}

auto MarkdownView::SelectedHtml(U64 key, const MdSelection &sel) const -> std::string
{
  auto it = this->cache.find(key);
  if (it == this->cache.end() || sel.empty()) return "";
  const Cache &entry = it->second;
  MdPos from = sel.Start(), to = sel.End();
  int last = Math::Min(to.line, (int)entry.lines.size() - 1);
  std::string html;
  std::string open_list; // "ul" or "ol" while list items are being written
  for (int first = from.line; first <= last;) {
    int block = entry.lines[first].block;
    int end = first;
    while (block >= 0 && end + 1 <= last && entry.lines[end + 1].block == block) end++;
    const MdLine &head = entry.lines[first];
    if (_MdIsListItem(entry, head)) {
      const std::string &marker = entry.doc.blocks[block].marker;
      std::string list = marker[0] >= '0' && marker[0] <= '9' ? "ol" : "ul";
      if (open_list != list) {
        if (!open_list.empty()) html += "</" + open_list + ">";
        html += "<" + list + ">";
        open_list = list;
      }
    } else if (!open_list.empty()) {
      html += "</" + open_list + ">";
      open_list.clear();
    }
    html += _MdBlockHtml(entry, from, to, first, end);
    first = end + 1;
  }
  if (!open_list.empty()) html += "</" + open_list + ">";
  return html;
}

// The 0-based line of the heading a "#slug" names in a buffer's text, or -1.
static int _MdHeadingLine(const Buffer &buf, std::string_view slug)
{
  std::string text;
  for (const BufferLine &line : buf.lines) text += line.data + '\n';
  MdDoc doc = MdParse(text);
  int block = MdFindHeading(doc, slug);
  return block < 0 ? -1 : doc.blocks[block].source_line;
}

void MarkdownView::OpenLink(RedactorWindow &window, std::string href, const std::vector<std::string> &bases)
{
  if (href.rfind("http://", 0) == 0 || href.rfind("https://", 0) == 0 || href.rfind("mailto:", 0) == 0 ||
      href.rfind("www.", 0) == 0) {
    if (href.rfind("www.", 0) == 0) href = "https://" + href;
    SDL_OpenURL(href.c_str());
    return;
  }
  if (href.rfind("file://", 0) == 0) href.erase(0, 7);

  // #Lline is a line; another fragment (a README's #section) is a heading.
  int line = 0;
  std::string fragment;
  size_t hash = href.find('#');
  if (hash != std::string::npos) {
    if (href.compare(hash, 2, "#L") == 0 && hash + 2 < href.size() && isdigit((unsigned char)href[hash + 2])) {
      line = atoi(href.c_str() + hash + 2);
    } else {
      fragment = href.substr(hash + 1);
    }
    href.erase(hash);
  }
  // :line or :line:col
  for (int i = 0; i < 2; i++) {
    size_t colon = href.rfind(':');
    if (colon == std::string::npos || colon + 1 >= href.size()) break;
    if (href.find_first_not_of("0123456789", colon + 1) != std::string::npos) break;
    line = atoi(href.c_str() + colon + 1);
    href.erase(colon);
  }
  if (href.empty()) return;

  std::error_code ec;
  std::filesystem::path target = href;
  std::vector<std::filesystem::path> candidates;
  if (target.is_absolute()) candidates.push_back(target);
  else for (const std::string &base : bases) candidates.push_back(std::filesystem::path(base) / target);
  for (const std::filesystem::path &path : candidates) {
    if (!std::filesystem::is_regular_file(path, ec)) continue;
    window.PushNavLocation();
    TryOpenFile(window, path.lexically_normal().string());
    // Whether the file was open already or not, the cursor goes to the line or heading.
    if (Editor *ed = window.GetEditor()) {
      int target_line = line > 0 ? line - 1 : (fragment.empty() ? -1 : _MdHeadingLine(ed->buffer, fragment));
      if (target_line >= 0) {
        ed->cursor_a = {target_line, 0};
        ed->cursor_b = ed->cursor_a;
        ed->CenterScrollToCursor();
      }
    }
    return;
  }
}
