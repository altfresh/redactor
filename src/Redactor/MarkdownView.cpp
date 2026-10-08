#include "MarkdownView.hpp"
#include "Basics/Box.hpp"
#include "Basics/Math.hpp"
#include "Basics/TempStringBuf.hpp"
#include "Ext/Treesitter.hpp"
#include "RedactorApp.hpp"
#include "RedactorWindow.hpp"
#include "TextEngine/Buffer.hpp"
#include "UI/Builder.hpp"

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
  if (style & MD_CODE) return "font.ui.code";
  switch (style & MD_HEADING_SIZE) {
  case MD_H1: return "font.ui.h1";
  case MD_H2: return "font.ui.h2";
  case MD_H3: return "font.ui.h3";
  }
  if (style & MD_BOLD) return "font.ui.bold";
  if (style & MD_ITALIC) return "font.ui.italic";
  return "font.ui";
}

// How far above its baseline `style`'s font reaches: text is drawn from its
// element's top, so the baseline sits this far down.
static F32 _MdAscent(UiBuilder &ui, U8 style)
{
  TTF_Font *font = ui.res->GetFont(MarkdownView::FontFor(style));
  return font ? (F32)TTF_GetFontAscent(font) : 0;
}

static F32 _MdTextWidth(TTF_Font *font, std::string_view text)
{
  int w = 0;
  if (font && !text.empty()) TTF_MeasureString(font, text.data(), text.size(), 0, &w, nullptr);
  return (F32)w;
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
  F32 w = _MdTextWidth(ui.res->GetFont(font_id), text);
  FontPhase phase = ui.res->font_phase;
  ui.res->SetFontPhase(FontPhase::RENDER);
  F32 drawn = _MdTextWidth(ui.res->GetFont(font_id), text);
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
  F32 w = _MdTextWidth(ui.res->GetFont(FontFor(style)), text);
  this->measure_cache.emplace(std::move(key), w);
  return w;
}

// One parser per language, made the first time a code block has it.
static std::unordered_map<int, Box<TreeSitter>> s_md_highlighters;

static std::vector<std::vector<MarkdownView::CodeRun>> _MdHighlightCode(
  const HighlightScopes &hl, const std::string &lang, const std::vector<std::string> &lines)
{
  TreeSitter::Language language = TreeSitter::FindLanguageForFence(lang);
  if (language == TreeSitter::Language::NONE) return {};
  Box<TreeSitter> &ts = s_md_highlighters[(int)language];
  if (!ts) ts = Box<TreeSitter>::Make(language);

  std::string text;
  for (size_t i = 0; i < lines.size(); i++) {
    if (i > 0) text += '\n';
    text += lines[i];
  }
  Buffer buf;
  buf.Insert({0, 0}, text);
  ts->Reparse(hl, buf);

  std::vector<std::vector<MarkdownView::CodeRun>> colors(lines.size());
  for (const TextLine &line : ts->GetSegments()) {
    for (const TextSeg &seg : line.segments) {
      size_t n = (size_t)seg.range.from.line;
      if (n >= colors.size() || seg.range.to.line != seg.range.from.line) continue;
      colors[n].push_back({(U32)seg.range.from.column, (U32)seg.range.to.column, seg.color});
    }
  }
  return colors;
}

auto MarkdownView::Layout(RedactorWindow &window, UiBuilder &ui, U64 key, const std::string &text, F32 width,
                          bool dim) -> Cache &
{
  if (this->measure_scale != window.scale) {
    // Widths (and so every layout) change with the UI scale.
    this->measure_scale = window.scale;
    this->measure_cache.clear();
    this->cache.clear();
  }
  Cache &entry = this->cache[key];
  if (entry.width != width || entry.text != text) {
    MdMeasure measure = [&](U8 style, std::string_view t) { return this->Measure(ui, window.scale, style, t); };
    entry.text = text;
    entry.width = width;
    entry.doc = MdParse(text);
    entry.lines = MdLayoutDoc(entry.doc, width, measure, {});
    entry.code_colors.assign(entry.doc.blocks.size(), {});
    if (!dim) { // dimmed text stays plain
      for (size_t b = 0; b < entry.doc.blocks.size(); b++) {
        const MdBlock &block = entry.doc.blocks[b];
        if (block.kind == MdBlockKind::CODE && !block.lang.empty()) {
          entry.code_colors[b] = _MdHighlightCode(window.app->hl, block.lang, MdCodeLines(block.code));
        }
      }
    }
  }
  return entry;
}

auto MarkdownView::ContentWidth(RedactorWindow &window, UiBuilder &ui, U64 key, const std::string &text, F32 width,
                                bool dim) -> F32
{
  Cache &entry = this->Layout(window, ui, key, text, width, dim);
  MdLayoutStyle layout_style;
  F32 widest = 0;
  for (const MdLine &line : entry.lines) {
    F32 w = line.indent;
    if (line.kind == MdLineKind::CODE) w += 2 * layout_style.code_padding;
    if (!line.segments.empty()) {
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
  Cache &entry = this->Layout(window, ui, key, text, width, options.dim);
  MdLayoutStyle layout_style;
  Rgba color = options.color;
  bool dim = options.dim;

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
              if (b > a) ui.MediaText(FontFor(MD_CODE), std::string_view(code).substr(a - from, b - a), c);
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

          F32 x = 0;
          for (size_t g = 0; g < line.segments.size(); g++) {
            const MdSegment &seg = line.segments[g];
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
          }
          if (line.segments.empty()) ui.MediaText("font.ui", " ", color);
        ui.End();
      ui.End();
    }
  ui.End();
  return entry.lines.size();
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

  // #Lline is a line; other fragments (a README's #section) open the file at the top.
  int line = 0;
  size_t hash = href.find('#');
  if (hash != std::string::npos) {
    if (href.compare(hash, 2, "#L") == 0) line = atoi(href.c_str() + hash + 2);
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
    if (line > 0) {
      if (Editor *ed = window.GetEditor()) {
        ed->cursor_a = {line - 1, 0};
        ed->cursor_b = ed->cursor_a;
        ed->CenterScrollToCursor();
      }
    }
    return;
  }
}
