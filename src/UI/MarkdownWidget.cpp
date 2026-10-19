#include "MarkdownWidget.hpp"
#include "Markdown.hpp"
#include "Gfx/ResourcePack.hpp"
#include <SDL3_ttf/SDL_ttf.h>

static constexpr F32 INSET = 8;        // the column's inset from the root's edges
static constexpr F32 QUOTE_STEP = 12;  // per blockquote level (MdLayoutStyle::quote_step)
static constexpr F32 RULE_HEIGHT = 1;

static F32 _MwTextWidth(ResourcePack *res, U8 style, std::string_view text)
{
  TTF_Font *font = res->GetFont(MdFontId(style));
  if (!font) return 0;
  int w = 0;
  TTF_MeasureString(font, text.data(), text.size(), 0, &w, nullptr);
  return (F32)w;
}

static Rgba _MwSegmentColor(const MdSegment &seg, Rgba fallback)
{
  if (seg.style & MD_CODE) return 0xE6C07BFF;
  if ((seg.style & MD_LINK) || seg.link >= 0) return 0x7AA2F7FF;
  return fallback;
}

void PutMarkdown(UiBuilder &ui, std::string_view text, Rgba color)
{
  F32 width = ui.wrap_width - 2 * INSET;
  if (width < 1) width = 1;

  MdDoc doc = MdParse(text);
  ResourcePack *res = ui.res;
  MdMeasure measure = [res](U8 style, std::string_view t) { return _MwTextWidth(res, style, t); };
  std::vector<MdLine> lines = MdLayoutDoc(doc, width, measure);

  ui.BeginColumn();
  ui.SetPadding(INSET, 0);
  for (const MdLine &line : lines) {
    if (line.gap_before > 0) ui.InsertGap(0, line.gap_before);

    if (line.kind == MdLineKind::RULE) {
      ui.BeginRow();
      ui.SetDims(ui.DimPx(width), ui.DimPx(RULE_HEIGHT));
      ui.SetColor(0x444444FF);
      ui.End();
      continue;
    }

    ui.BeginRow();
    if (line.kind == MdLineKind::CODE) {
      ui.SetColor(0x1E1E1EFF);
    }

    // Each segment goes where its x says, after the line's indent and quote margin.
    F32 cursor = 0;
    F32 start = line.indent + line.quote * QUOTE_STEP;
    if (start > 0) {
      ui.InsertGap(start, 0);
      cursor = start;
    }
    for (const MdSegment &seg : line.segments) {
      F32 at = start + seg.x;
      if (at > cursor) {
        ui.InsertGap(at - cursor, 0);
        cursor = at;
      }
      if (seg.text.empty()) continue;
      ui.MediaText(MdFontId(seg.style), seg.text, _MwSegmentColor(seg, color));
      cursor += _MwTextWidth(res, seg.style, seg.text);
    }
    ui.End();
  }
  ui.End();
}
