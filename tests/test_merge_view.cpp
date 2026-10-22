#include "test_common.hpp"
#include "TextEngine/Editor.hpp"
#include "TextEngine/MergeView.hpp"
#include "Ext/ExtensionRegistry.hpp"
#include "Ext/HighlightScopes.hpp"
#include "Gfx/ResourcePack.hpp"
#include "Services/LspService.hpp"
#include <cassert>
#include <string>

// An editor with `text` in an 900x600 pane, no fonts loaded (text measures
// 8 px per byte, 16 px high; the code font is missing, so line height is 0).
struct MergeFixture
{
  LspService lsp{std::vector<LspLaunch>{}};
  HighlightScopes hl;
  ResourcePack res;
  ExtensionRegistry registry;
  Editor ed{lsp, hl, res, registry};
  GfxBuffer gfx_buf = {};

  explicit MergeFixture(std::string_view conflicted)
  {
    ed.rect = {0, 0, 900, 600};
    ed.ReplaceLines(0, 0, std::string(conflicted));
  }
  MergeView &mv() { return *ed.merge_view; }
  void Draw()
  {
    GfxBuilder gfx = GfxBuilder::Begin(&gfx_buf);
    ed.Draw(gfx, res);
  }
  std::string Text() { return ed.buffer.GetRange(ed.buffer.GetWholeRange()); }
  const MergeView::Hit *Find(MergeView::HitKind kind)
  {
    for (const MergeView::Hit &h : mv().hits) {
      if (h.kind == kind) return &h;
    }
    return nullptr;
  }
  static SDL_Event Mouse(F32 x, F32 y, Uint8 button = SDL_BUTTON_LEFT)
  {
    SDL_Event ev{};
    ev.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
    ev.button.button = button;
    ev.button.clicks = 1;
    ev.button.x = x;
    ev.button.y = y;
    return ev;
  }
  static SDL_Event Mouse(const Rect &r, Uint8 button = SDL_BUTTON_LEFT)
  {
    return Mouse(r.x + r.w / 2, r.y + r.h / 2, button);
  }
  // The index of the first chunk that differs from the result.
  static int FirstChanged(const std::vector<AlignChunk> &chunks)
  {
    for (int i = 0; i < (int)chunks.size(); i++) {
      if (!chunks[i].equal) return i;
    }
    return -1;
  }
};

static const char *kConflict = "top\n<<<<<<< HEAD\nours\n=======\ntheirs\n>>>>>>> branch\nbottom\n";

// Opening splits the conflict into the two sides, labelled with the markers'
// refs, and lays the three panes out left to right inside the pane.
void test_merge_view_opens_with_sides_and_layout()
{
  MergeFixture f(kConflict);
  assert(f.ed.OpenMergeView(f.registry));
  MergeView &mv = f.mv();
  assert(!mv.is_review);
  assert(mv.current_text == "top\nours\nbottom\n");
  assert(mv.incoming_text == "top\ntheirs\nbottom\n");
  assert(mv.current_label == "Current (HEAD)");
  assert(mv.incoming_label == "Incoming (branch)");

  assert(mv.full.w == 900 && mv.full.h == 600);
  assert(mv.left.x == 0);
  assert(mv.left.x + mv.left.w <= mv.gap_left.x + 0.01f);
  assert(mv.gap_left.x + mv.gap_left.w <= mv.mid.x + 0.01f);
  assert(mv.mid.x + mv.mid.w <= mv.gap_right.x + 0.01f);
  assert(mv.gap_right.x + mv.gap_right.w <= mv.right.x + 0.01f);
  assert(mv.right.x + mv.right.w <= 900.01f);
  assert(mv.left.w == mv.mid.w);
  // The result editor lives in the middle pane while the view is open.
  assert(f.ed.rect.x == mv.mid.x && f.ed.rect.w == mv.mid.w);
  assert(mv.header.y == 0 && mv.bar.y + mv.bar.h == 600);
  assert(mv.left.y == mv.header.h);

  // Closing hands the whole pane back.
  f.ed.CloseMergeView();
  assert(!f.ed.merge_view);
  assert(f.ed.rect.w == 900);
}
REGISTER_TEST(test_merge_view_opens_with_sides_and_layout);

// Without labels on the markers the headers are just the side names; a view
// can't open on a file with nothing to resolve.
void test_merge_view_unlabelled_and_nothing_to_open()
{
  MergeFixture f("a\n<<<<<<<\nx\n=======\ny\n>>>>>>>\nb\n");
  assert(f.ed.OpenMergeView(f.registry));
  assert(f.mv().current_label == "Current");
  assert(f.mv().incoming_label == "Incoming");

  MergeFixture clean("no conflicts here\n");
  assert(!clean.ed.OpenMergeView(clean.registry));
  assert(!clean.ed.merge_view);
}
REGISTER_TEST(test_merge_view_unlabelled_and_nothing_to_open);

// Drawing aligns the sides to the result and lists the controls it drew: the
// take-all buttons while hunks are left, and the way out.
void test_merge_view_draw_aligns_and_lists_controls()
{
  MergeFixture f(kConflict);
  assert(f.ed.OpenMergeView(f.registry));
  MergeView &mv = f.mv();
  assert(!mv.aligned);
  f.Draw();
  assert(mv.aligned && mv.aligned_revision == f.ed.buffer.revision);

  assert(f.Find(MergeView::HitKind::ALL_CURRENT));
  assert(f.Find(MergeView::HitKind::ALL_INCOMING));
  assert(f.Find(MergeView::HitKind::CLOSE));
  // Only a review has Save and Discard.
  assert(!f.Find(MergeView::HitKind::SAVE));
  assert(!f.Find(MergeView::HitKind::DISCARD));

  int left_changed = MergeFixture::FirstChanged(mv.left_chunks);
  int right_changed = MergeFixture::FirstChanged(mv.right_chunks);
  assert(left_changed >= 0 && mv.left_chunks[left_changed].IsHunk());
  assert(right_changed >= 0 && mv.right_chunks[right_changed].IsHunk());
  // Each side tints just the lines that differ from the result.
  assert(mv.current.display_hunks.size() == 1);
  assert(mv.incoming.display_hunks.size() == 1);

  // Nothing changed, so the next frame keeps the alignment.
  U64 revision = mv.aligned_revision;
  f.Draw();
  assert(mv.aligned_revision == revision);
}
REGISTER_TEST(test_merge_view_draw_aligns_and_lists_controls);

// Mouse events over the view: the sides, gaps, header and bar are the view's;
// the middle pane stays the result editor's; anything else isn't a mouse
// event over the view at all.
void test_merge_view_event_routing()
{
  MergeFixture f(kConflict);
  assert(f.ed.OpenMergeView(f.registry));
  MergeView &mv = f.mv();
  f.Draw();

  using Input = MergeView::Input;
  SDL_Event key{};
  key.type = SDL_EVENT_KEY_DOWN;
  assert(mv.Event(f.ed, key) == Input::NONE);

  SDL_Event outside = MergeFixture::Mouse(2000, 2000);
  assert(mv.Event(f.ed, outside) == Input::NONE);

  // Scrolling over a side makes the result the hovered editor.
  f.ed.is_hovered = false;
  SDL_Event wheel{};
  wheel.type = SDL_EVENT_MOUSE_WHEEL;
  wheel.wheel.mouse_x = mv.right.x + 5;
  wheel.wheel.mouse_y = mv.right.y + 5;
  assert(mv.Event(f.ed, wheel) == Input::NONE);
  assert(f.ed.is_hovered);

  SDL_Event motion{};
  motion.type = SDL_EVENT_MOUSE_MOTION;
  motion.motion.x = mv.left.x + 5;
  motion.motion.y = mv.left.y + 5;
  f.ed.is_hovered = false;
  assert(mv.Event(f.ed, motion) == Input::NONE);
  assert(f.ed.is_hovered);

  // A click on a side pane, a gap or the header is swallowed; one in the
  // middle pane is the result's own.
  SDL_Event on_left = MergeFixture::Mouse(mv.left.x + 2, mv.left.y + 2);
  SDL_Event on_gap = MergeFixture::Mouse(mv.gap_left.x + 2, mv.gap_left.y + 2);
  SDL_Event on_header = MergeFixture::Mouse(mv.header.x + 2, mv.header.y + 2);
  SDL_Event on_mid = MergeFixture::Mouse(mv.mid.x + 2, mv.mid.y + 2);
  assert(mv.Event(f.ed, on_left) == Input::HANDLED);
  assert(mv.Event(f.ed, on_gap) == Input::HANDLED);
  assert(mv.Event(f.ed, on_header) == Input::HANDLED);
  assert(mv.Event(f.ed, on_mid) == Input::NONE);

  // Mouse-up, and a right click on a control, run nothing.
  const MergeView::Hit *close = f.Find(MergeView::HitKind::CLOSE);
  assert(close);
  SDL_Event up = MergeFixture::Mouse(close->rect);
  up.type = SDL_EVENT_MOUSE_BUTTON_UP;
  assert(mv.Event(f.ed, up) == Input::NONE);
  SDL_Event right_click = MergeFixture::Mouse(close->rect, SDL_BUTTON_RIGHT);
  assert(mv.Event(f.ed, right_click) == Input::NONE);
  assert(f.ed.merge_view);
}
REGISTER_TEST(test_merge_view_event_routing);

// Close asks the editor to drop the view, which hands it the whole pane.
void test_merge_view_close_button()
{
  MergeFixture f(kConflict);
  assert(f.ed.OpenMergeView(f.registry));
  f.Draw();
  const MergeView::Hit *close = f.Find(MergeView::HitKind::CLOSE);
  assert(close);
  SDL_Event click = MergeFixture::Mouse(close->rect);
  f.ed.is_hovered = true;
  assert(f.ed.Event(click, f.res));
  assert(!f.ed.merge_view);
  assert(f.ed.rect.w == 900);
  // The conflict is still there, unresolved.
  assert(f.Text() == kConflict);
}
REGISTER_TEST(test_merge_view_close_button);

// Take-all resolves every hunk for that side and clears the hits, which are
// stale after the change; the bar then says nothing is left.
void test_merge_view_take_all()
{
  for (bool incoming : {false, true}) {
    MergeFixture f(kConflict);
    assert(f.ed.OpenMergeView(f.registry));
    f.Draw();
    const MergeView::Hit *all = f.Find(incoming ? MergeView::HitKind::ALL_INCOMING : MergeView::HitKind::ALL_CURRENT);
    assert(all);
    SDL_Event click = MergeFixture::Mouse(all->rect);
    assert(f.mv().Event(f.ed, click) == MergeView::Input::HANDLED);
    assert(f.mv().hits.empty());
    assert(f.ed.Hunks().empty());
    assert(f.Text() == (incoming ? "top\ntheirs\nbottom\n" : "top\nours\nbottom\n"));

    f.Draw();
    assert(!f.Find(MergeView::HitKind::ALL_CURRENT));
    assert(!f.Find(MergeView::HitKind::ALL_INCOMING));
    assert(f.Find(MergeView::HitKind::CLOSE));
    assert(f.mv().left_chunks.size() >= 1);
  }
}
REGISTER_TEST(test_merge_view_take_all);

// A chunk's » / « button takes that side of one hunk. With the code font
// missing the buttons have no height, so the hit is added by hand, as Draw
// would for a real font.
void test_merge_view_take_chunk_resolves_hunk()
{
  for (bool incoming : {false, true}) {
    MergeFixture f(kConflict);
    assert(f.ed.OpenMergeView(f.registry));
    f.Draw();
    const auto &chunks = incoming ? f.mv().right_chunks : f.mv().left_chunks;
    int index = MergeFixture::FirstChanged(chunks);
    assert(index >= 0);

    f.mv().hits.push_back({f.mv().gap_left,
                           incoming ? MergeView::HitKind::TAKE_INCOMING : MergeView::HitKind::TAKE_CURRENT, index});
    SDL_Event click = MergeFixture::Mouse(f.mv().gap_left);
    assert(f.mv().Event(f.ed, click) == MergeView::Input::HANDLED);
    assert(f.ed.Hunks().empty());
    assert(f.Text() == (incoming ? "top\ntheirs\nbottom\n" : "top\nours\nbottom\n"));
  }
}
REGISTER_TEST(test_merge_view_take_chunk_resolves_hunk);

// Once a chunk is no longer a hunk (resolved, then edited), taking it copies
// that side's lines over the result's.
void test_merge_view_take_chunk_after_edit_copies_side()
{
  for (bool incoming : {false, true}) {
    MergeFixture f(kConflict);
    assert(f.ed.OpenMergeView(f.registry));
    f.Draw();
    assert(f.ed.ResolveAllHunks(HunkChoice::CURRENT));
    f.ed.ReplaceLines(1, 2, "edited\n");
    assert(f.Text() == "top\nedited\nbottom\n");
    f.Draw();  // realigns to the new text

    const auto &chunks = incoming ? f.mv().right_chunks : f.mv().left_chunks;
    int index = MergeFixture::FirstChanged(chunks);
    assert(index >= 0 && !chunks[index].IsHunk());

    f.mv().hits.push_back({f.mv().gap_left,
                           incoming ? MergeView::HitKind::TAKE_INCOMING : MergeView::HitKind::TAKE_CURRENT, index});
    SDL_Event click = MergeFixture::Mouse(f.mv().gap_left);
    assert(f.mv().Event(f.ed, click) == MergeView::Input::HANDLED);
    assert(f.Text() == (incoming ? "top\ntheirs\nbottom\n" : "top\nours\nbottom\n"));
  }
}
REGISTER_TEST(test_merge_view_take_chunk_after_edit_copies_side);

// A side's last line may have no newline; copied mid-file it still gets one,
// and copied at the end of the file it keeps none.
void test_merge_view_take_chunk_newline_handling()
{
  MergeFixture f("a\n<<<<<<< x\nours\n=======\ntheirs\n>>>>>>> y\nb\n");
  assert(f.ed.OpenMergeView(f.registry));
  f.Draw();
  assert(f.ed.ResolveAllHunks(HunkChoice::INCOMING));
  f.ed.ReplaceLines(1, 2, "edited\n");
  f.Draw();
  int index = MergeFixture::FirstChanged(f.mv().left_chunks);
  assert(index >= 0 && !f.mv().left_chunks[index].IsHunk());

  // Out-of-range chunk indices are ignored.
  for (int bad : {-1, 999}) {
    f.mv().hits.push_back({f.mv().gap_left, MergeView::HitKind::TAKE_CURRENT, bad});
    SDL_Event click = MergeFixture::Mouse(f.mv().gap_left);
    assert(f.mv().Event(f.ed, click) == MergeView::Input::HANDLED);
    assert(f.Text() == "a\nedited\nb\n");
    f.Draw();
  }

  f.mv().hits.push_back({f.mv().gap_left, MergeView::HitKind::TAKE_CURRENT, index});
  SDL_Event click = MergeFixture::Mouse(f.mv().gap_left);
  assert(f.mv().Event(f.ed, click) == MergeView::Input::HANDLED);
  assert(f.Text() == "a\nours\nb\n");
}
REGISTER_TEST(test_merge_view_take_chunk_newline_handling);

// A review opens the same view with its own labels, and finishing it works
// from the view's bar.
void test_merge_view_review_labels_and_finish()
{
  for (bool save : {true, false}) {
    LspService lsp{std::vector<LspLaunch>{}};
    HighlightScopes hl;
    ResourcePack res;
    ExtensionRegistry registry;
    Editor ed(lsp, hl, res, registry);
    GfxBuffer gfx_buf = {};
    ed.rect = {0, 0, 900, 600};
    ed.StartReview("rv.txt", "Review", nullptr, "a\nb\nc\n", "a\nB\nc\n");
    ed.review->write_file = false;
    ReviewOutcome outcome = ReviewOutcome::CLOSED;
    std::string final_text;
    ed.review->on_finish = [&](ReviewOutcome o, const std::string &t) {
      outcome = o;
      final_text = t;
    };
    assert(ed.OpenMergeView(registry));
    MergeView &mv = *ed.merge_view;
    assert(mv.is_review);
    assert(mv.current_label == "Original");
    assert(mv.incoming_label == "Claude's proposal");
    assert(mv.current_text == "a\nb\nc\n");
    assert(mv.incoming_text == "a\nB\nc\n");

    {
      GfxBuilder gfx = GfxBuilder::Begin(&gfx_buf);
      ed.Draw(gfx, res);
    }
    auto find = [&](MergeView::HitKind kind) -> const MergeView::Hit * {
      for (const MergeView::Hit &h : mv.hits) {
        if (h.kind == kind) return &h;
      }
      return nullptr;
    };
    assert(find(MergeView::HitKind::ALL_CURRENT) && find(MergeView::HitKind::ALL_INCOMING));
    assert(find(MergeView::HitKind::CLOSE));
    const MergeView::Hit *finish = find(save ? MergeView::HitKind::SAVE : MergeView::HitKind::DISCARD);
    assert(finish);
    SDL_Event click = MergeFixture::Mouse(finish->rect);
    assert(mv.Event(ed, click) == MergeView::Input::HANDLED);
    assert(outcome == (save ? ReviewOutcome::SAVED : ReviewOutcome::REJECTED));
    assert(mv.hits.empty());
  }
}
REGISTER_TEST(test_merge_view_review_labels_and_finish);
