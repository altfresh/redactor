#include "MergeView.hpp"
#include "UI/Theme.hpp"
#include "TextEngine/TextEngine.hpp"
#include "Gfx/ResourcePack.hpp"

#include <algorithm>

static constexpr F32 kGapW = 34.0f;

// Header and bar fit the UI font (which scales with ui_scale) plus padding.
static F32 _MvUiTextH(ResourcePack &res)
{
  return GetTextSize(res, "font.ui", "Ag").y;
}

static constexpr Rgba kBackground = 0x1E1E1EFF;
static constexpr Rgba kChrome = 0x262626FF;
static constexpr Rgba kLabel = 0xCCCCCCFF;

static bool _MvContains(const Rect &r, F32 x, F32 y)
{
  return x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h;
}

static void _MvText(GfxBuilder &gfx, ResourcePack &res, std::string_view text, Rgba color,
                    Rect box, F32 align_x)
{
  Vector2f size = GetTextSize(res, "font.ui", text);
  Rect r = {box.x + (box.w - size.x) * align_x, box.y + (box.h - size.y) * 0.5f, size.x, size.y};
  gfx.AddText("font.ui", text, color, r);
}

static Rect _MvButton(GfxBuilder &gfx, ResourcePack &res, std::string_view label, Rgba bg,
                      F32 x, F32 y, F32 h)
{
  F32 w = GetTextSize(res, "font.ui", label).x + 16.0f;
  Rect r = {x, y, w, h};
  gfx.AddRect(bg, r);
  _MvText(gfx, res, label, 0xFFFFFFFF, r, 0.5f);
  return r;
}

// Same palette as the inline hunk tints (TextEngine.cpp's ReviewSideColor).
static Rgba _MvSideColor(bool is_review, bool is_left)
{
  if (is_review) return is_left ? 0xE5534BFF : 0x28A745FF;
  return is_left ? 0x28A745FF : 0x388BFDFF;
}

MergeView::MergeView(Editor &result, ExtensionRegistry &ext_registry)
  : current(result.lsp_service, result.hl, *result.res, ext_registry),
    incoming(result.lsp_service, result.hl, *result.res, ext_registry)
{
  is_review = result.review.has_value();
  std::string path = is_review ? result.review->target_path : result.file_target.filename;
  ExtensionAPI *ext = ext_registry.FindByPath(path);

  current_text = BuildSideText(result.buffer, result.Hunks(), HunkChoice::CURRENT);
  incoming_text = BuildSideText(result.buffer, result.Hunks(), HunkChoice::INCOMING);
  current.LoadReadOnly(ext, path, current_text);
  incoming.LoadReadOnly(ext, path, incoming_text);
  // The sides follow the result's scroll: its scrollbars scroll them all.
  for (Editor *side : {&current, &incoming}) side->show_vscrollbar = side->show_hscrollbar = false;

  if (is_review) {
    current_label = "Original";
    incoming_label = "Claude's proposal";
  } else {
    const ConflictBlock *first = result.conflict_blocks.empty() ? nullptr : &result.conflict_blocks.front();
    current_label = "Current";
    incoming_label = "Incoming";
    if (first && !first->ours_label.empty()) current_label += " (" + first->ours_label + ")";
    if (first && !first->theirs_label.empty()) incoming_label += " (" + first->theirs_label + ")";
  }
}

void MergeView::Layout(Editor &result, Rect bounds)
{
  F32 text_h = _MvUiTextH(*result.res);
  F32 header_h = text_h + 8.0f;
  F32 bar_h = text_h + 16.0f;
  full = bounds;
  header = {bounds.x, bounds.y, bounds.w, header_h};
  bar = {bounds.x, bounds.y + bounds.h - bar_h, bounds.w, bar_h};
  F32 body_y = bounds.y + header_h;
  F32 body_h = std::max(0.0f, bounds.h - header_h - bar_h);
  F32 pane_w = std::max(0.0f, (bounds.w - kGapW * 2) / 3.0f);

  left      = {bounds.x, body_y, pane_w, body_h};
  gap_left  = {left.x + left.w, body_y, kGapW, body_h};
  mid       = {gap_left.x + kGapW, body_y, pane_w, body_h};
  gap_right = {mid.x + mid.w, body_y, kGapW, body_h};
  right     = {gap_right.x + kGapW, body_y, std::max(0.0f, bounds.x + bounds.w - (gap_right.x + kGapW)), body_h};

  result.rect = mid;
  current.SetRect(left);
  incoming.SetRect(right);
}

void MergeView::Realign(Editor &result)
{
  if (aligned && aligned_revision == result.buffer.revision) return;
  aligned = true;
  aligned_revision = result.buffer.revision;

  left_chunks = AlignSide(current_text, result.buffer, result.Hunks(), HunkChoice::CURRENT);
  right_chunks = AlignSide(incoming_text, result.buffer, result.Hunks(), HunkChoice::INCOMING);

  // Tint each side's lines that differ from the result.
  auto tint = [&](Editor &side, const std::vector<AlignChunk> &chunks, HunkSideKind kind) {
    side.display_hunks.clear();
    for (const AlignChunk &c : chunks) {
      if (c.equal || c.side_from >= c.side_to) continue;
      side.display_hunks.push_back({{c.side_from, c.side_to}, {{kind}}});
    }
  };
  tint(current, left_chunks, is_review ? HunkSideKind::ORIGINAL : HunkSideKind::OURS);
  tint(incoming, right_chunks, is_review ? HunkSideKind::PROPOSED : HunkSideKind::THEIRS);
}

void MergeView::SyncScroll(Editor &result, Editor &side, const std::vector<AlignChunk> &chunks, F32 line_height)
{
  if (line_height <= 0) return;
  F32 top_line = result.view.scroll / line_height;
  F32 scroll = std::max(0.0f, MapResultLineToSide(chunks, top_line) * line_height);
  side.view.scroll = side.target_scroll = scroll;
  side.view.scroll_x = side.target_scroll_x = result.view.scroll_x;
}

void MergeView::DrawConnectors(Editor &result, Editor &side, const std::vector<AlignChunk> &chunks,
                               Rect gap, bool side_is_left, GfxBuilder &gfx, ResourcePack &res, F32 line_height)
{
  Rgba color = _MvSideColor(is_review, side_is_left);
  Rgba faint = (color & 0xFFFFFF00) | 0x80;
  F32 side_x = side_is_left ? gap.x : gap.x + gap.w - 3.0f;
  F32 result_x = side_is_left ? gap.x + gap.w - 3.0f : gap.x;

  gfx.BeginClip(gap);
  for (int i = 0; i < (int)chunks.size(); i++) {
    const AlignChunk &c = chunks[i];
    if (c.equal) continue;
    F32 sy0 = side.LineRect(res, c.side_from).y;
    F32 sy1 = std::max(sy0 + 2.0f, side.LineRect(res, c.side_to).y);
    F32 ry0 = result.LineRect(res, c.result_from).y;
    F32 ry1 = std::max(ry0 + 2.0f, result.LineRect(res, c.result_to).y);
    if (std::max(sy1, ry1) < gap.y || std::min(sy0, ry0) > gap.y + gap.h) continue;

    gfx.AddRect(color, {side_x, sy0, 3.0f, sy1 - sy0});
    gfx.AddRect(faint, {result_x, ry0, 3.0f, ry1 - ry0});

    // Take this chunk's side: » from the left, « from the right.
    Rect button = {gap.x + 7.0f, sy0 + 1.0f, gap.w - 14.0f, line_height - 2.0f};
    if (button.y < gap.y || button.y + button.h > gap.y + gap.h) continue;
    gfx.AddRect(faint, button);
    _MvText(gfx, res, side_is_left ? "\xc2\xbb" : "\xc2\xab", 0xFFFFFFFF, button, 0.5f);
    hits.push_back({button, side_is_left ? HitKind::TAKE_CURRENT : HitKind::TAKE_INCOMING, i});
  }
  gfx.EndClip();
}

void MergeView::Draw(Editor &result, GfxBuilder &gfx, ResourcePack &res)
{
  hits.clear();
  Realign(result);

  TTF_Font *font = res.GetFont("font.code");
  F32 line_height = font ? TTF_GetFontSize(font) * 1.5f : 0.0f;

  gfx.AddRect(Th(kBackground), full);
  gfx.AddRect(Th(kChrome), header);
  gfx.AddRect(Th(kChrome), bar);

  // Header: what each pane is, and a way out.
  _MvText(gfx, res, current_label, _MvSideColor(is_review, true), {left.x + 8, header.y, left.w - 16, header.h}, 0.0f);
  _MvText(gfx, res, "Result", Th(kLabel), {mid.x + 8, header.y, mid.w - 16, header.h}, 0.0f);
  _MvText(gfx, res, incoming_label, _MvSideColor(is_review, false), {right.x + 8, header.y, right.w - 16, header.h}, 0.0f);

  // Result first: it settles its own scroll this frame, the sides follow it.
  result.DrawContent(gfx, res);
  SyncScroll(result, current, left_chunks, line_height);
  SyncScroll(result, incoming, right_chunks, line_height);
  current.Draw(gfx, res);
  incoming.Draw(gfx, res);

  DrawConnectors(result, current, left_chunks, gap_left, true, gfx, res, line_height);
  DrawConnectors(result, incoming, right_chunks, gap_right, false, gfx, res, line_height);

  // Bar: take one side everywhere, how much is left, and a way out.
  size_t left_count = result.Hunks().size();
  F32 by = bar.y + 4.0f, bh = bar.h - 8.0f;
  F32 x = bar.x + 8.0f;
  if (left_count > 0) {
    Rect all_current = _MvButton(gfx, res, is_review ? "Reject All" : "Accept All Current",
                                 0x2D8A46FF, x, by, bh);
    hits.push_back({all_current, HitKind::ALL_CURRENT});
    x += all_current.w + 6.0f;
    Rect all_incoming = _MvButton(gfx, res, is_review ? "Accept All" : "Accept All Incoming",
                                  0x2F6FCCFF, x, by, bh);
    hits.push_back({all_incoming, HitKind::ALL_INCOMING});
    x += all_incoming.w + 6.0f;
  }
  // A review is finished from here too (its own bar would not fit the pane).
  if (is_review) {
    Rect save = _MvButton(gfx, res, "Save", 0x2D8A46FF, x, by, bh);
    hits.push_back({save, HitKind::SAVE});
    x += save.w + 6.0f;
    Rect discard = _MvButton(gfx, res, "Discard", 0xB0413EFF, x, by, bh);
    hits.push_back({discard, HitKind::DISCARD});
    x += discard.w + 6.0f;
  }
  // Left, with the other buttons: the window's zoom controls float over the
  // bottom-right corner.
  Rect close = _MvButton(gfx, res, "Close", 0x444444FF, x, by, bh);
  hits.push_back({close, HitKind::CLOSE});
  x += close.w + 12.0f;
  std::string status;
  if (left_count == 0) {
    status = is_review ? "All changes reviewed" : "All conflicts resolved \xe2\x80\x94 save to finish";
  } else {
    status = std::to_string(left_count) + (is_review ? (left_count == 1 ? " change" : " changes")
                                                     : (left_count == 1 ? " conflict" : " conflicts")) + " left";
  }
  _MvText(gfx, res, status, Th(kLabel), {x, bar.y, std::max(0.0f, bar.x + bar.w - x - 8), bar.h}, 0.0f);
}

void MergeView::Take(Editor &result, HitKind kind, int chunk_index)
{
  bool from_current = kind == HitKind::TAKE_CURRENT;
  const auto &chunks = from_current ? left_chunks : right_chunks;
  if (chunk_index < 0 || chunk_index >= (int)chunks.size()) return;
  AlignChunk c = chunks[chunk_index];
  if (c.IsHunk()) {
    result.ResolveHunkAt(c.hunk, from_current ? HunkChoice::CURRENT : HunkChoice::INCOMING);
    return;
  }
  // Not a hunk any more (already resolved, or edited): copy that side's lines
  // over the result's.
  Editor &side = from_current ? current : incoming;
  BufferRange lines = side.buffer.SanitizeRange({{c.side_from, 0}, {c.side_to, 0}});
  std::string text = side.buffer.GetRange(lines);
  // The side's last line may lack its newline; mid-file it still needs one.
  if (!text.empty() && text.back() != '\n' && c.result_to < (I32)result.buffer.lines.size() - 1) {
    text += '\n';
  }
  result.ReplaceLines(c.result_from, c.result_to, text);
}

auto MergeView::Event(Editor &result, SDL_Event &event) -> Input
{
  F32 x = 0, y = 0;
  switch (event.type) {
  case SDL_EVENT_MOUSE_BUTTON_DOWN:
  case SDL_EVENT_MOUSE_BUTTON_UP:
    x = event.button.x; y = event.button.y; break;
  case SDL_EVENT_MOUSE_MOTION:
    x = event.motion.x; y = event.motion.y; break;
  case SDL_EVENT_MOUSE_WHEEL:
    x = event.wheel.mouse_x; y = event.wheel.mouse_y; break;
  default:
    return Input::NONE;
  }
  if (!_MvContains(full, x, y)) return Input::NONE;

  // The window only hit-tests the editor's rect (the middle pane); scrolling
  // over a side should scroll the result, which the sides follow.
  result.is_hovered = true;

  if (event.type != SDL_EVENT_MOUSE_BUTTON_DOWN || event.button.button != SDL_BUTTON_LEFT) {
    return Input::NONE;
  }
  for (const Hit &hit : hits) {
    if (!_MvContains(hit.rect, x, y)) continue;
    // Acting changes the result, so every hit (chunk and hunk indices) is
    // stale until the next Draw; a second click in the same frame must not
    // land on whatever moved into the same index.
    Hit clicked = hit;
    hits.clear();
    result.review_hits.clear();
    switch (clicked.kind) {
    case HitKind::CLOSE:         return Input::CLOSE;
    // FinishReview marks the review done; the app closes the whole tab
    // (merge view and all) after this frame.
    case HitKind::SAVE:          result.FinishReview(true); break;
    case HitKind::DISCARD:       result.FinishReview(false); break;
    case HitKind::ALL_CURRENT:   result.ResolveAllHunks(HunkChoice::CURRENT); break;
    case HitKind::ALL_INCOMING:  result.ResolveAllHunks(HunkChoice::INCOMING); break;
    case HitKind::TAKE_CURRENT:
    case HitKind::TAKE_INCOMING: Take(result, clicked.kind, clicked.chunk); break;
    }
    return Input::HANDLED;
  }
  // Clicks on the side panes, gaps, header and bar stay here; the middle
  // pane is the result editor's own.
  return _MvContains(mid, x, y) ? Input::NONE : Input::HANDLED;
}
