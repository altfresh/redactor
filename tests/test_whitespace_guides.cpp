// Whitespace marks and indent guides, drawn over the text through the real
// app's fonts; and new editors starting with the editor settings (#468).
#include "test_app.hpp"

namespace {

Editor *_Open(TestApp &t)
{
  assert(t.FramesUntil([&] { return t.ActiveEditor() != nullptr; }));
  t.Frames(3);
  return t.ActiveEditor();
}

struct Frame
{
  std::vector<GfxCmd> rects;
  std::vector<GfxCmd> texts;
};

Frame _Draw(TestApp &t, Editor *ed)
{
  GfxBuffer buf = {};
  GfxBuilder gfx = GfxBuilder::Begin(&buf);
  ed->DrawContent(gfx, t.Window().res.pack);
  Frame frame;
  for (const GfxCmd &cmd : buf.commands) {
    if (cmd.type == GfxCmd::Type::RECT) frame.rects.push_back(cmd);
    if (cmd.type == GfxCmd::Type::TEXT) frame.texts.push_back(cmd);
  }
  // The text of a cmd lives in the buffer: copy it before the buffer goes.
  for (GfxCmd &cmd : frame.texts) cmd.text = std::string_view();
  return frame;
}

// The rects in `with` that `without` has none like: what a setting added.
// Colors are compared without their alpha: the focused cursor pulses (its
// alpha follows the clock), so it can differ between two draws a few
// milliseconds apart without anything having been added.
std::vector<GfxCmd> _Added(const Frame &without, const Frame &with)
{
  std::vector<GfxCmd> pool = without.rects, added;
  for (const GfxCmd &cmd : with.rects) {
    // Alpha aside: the focused cursor's blink changes it between two draws.
    auto same = [&](const GfxCmd &o) {
      return (o.color | 0xFF) == (cmd.color | 0xFF) && o.rect.x == cmd.rect.x && o.rect.y == cmd.rect.y && o.rect.w == cmd.rect.w && o.rect.h == cmd.rect.h;
    };
    auto it = std::find_if(pool.begin(), pool.end(), same);
    if (it != pool.end()) pool.erase(it);
    else added.push_back(cmd);
  }
  return added;
}

bool _Near(F32 a, F32 b, F32 slack = 1.0f) { return a > b - slack && a < b + slack; }

} // namespace

// An editor opened after the settings were chosen starts with them; before, only
// the editors already open followed a change, so a setting meant nothing for
// the next tab or after a restart.
void test_new_editors_start_with_the_editor_settings()
{
  TestApp t({{"a.txt", "x\n"}, {"b.txt", "y\n"}}, "a.txt");
  Editor *a = _Open(t);
  assert(!a->word_wrap && a->auto_close_pairs && !a->show_whitespace && !a->show_indent_guides);

  t.app->config.editor.word_wrap = true;
  t.app->config.editor.auto_close_pairs = false;
  t.app->config.editor.show_whitespace = true;
  t.app->config.editor.indent_guides = true;
  OpenFile(t.Window(), (t.workspace / "b.txt").string());
  assert(t.FramesUntil([&] { return t.ActiveEditor() && t.ActiveEditor() != a; }));
  Editor *b = t.ActiveEditor();
  assert(b->word_wrap && !b->auto_close_pairs && b->show_whitespace && b->show_indent_guides);
  t.app->config.editor.word_wrap = false;
  OpenEmptyFile(t.Window());
  assert(t.FramesUntil([&] { return t.ActiveEditor() && t.ActiveEditor() != b; }));
  assert(!t.ActiveEditor()->word_wrap && t.ActiveEditor()->show_whitespace);
}
REGISTER_TEST(test_new_editors_start_with_the_editor_settings);

// Spaces get a dot centered in their cell, tabs a line across theirs ending in
// a tick; a line with none gets nothing.
void test_show_whitespace_marks()
{
  TestApp t({{"a.txt", "a\n    b\n\t\tc\nx  \n"}}, "a.txt");
  Editor *ed = _Open(t);
  ResourcePack &res = t.Window().res.pack;
  const F32 cell = GetTextSize(res, "font.code", std::string(64, 'M')).x / 64.0f;
  assert(cell > 3);

  Frame off = _Draw(t, ed);
  ed->show_whitespace = true;
  std::vector<GfxCmd> added = _Added(off, _Draw(t, ed));

  std::vector<GfxCmd> dots, lines, ticks;
  for (const GfxCmd &cmd : added) {
    if (cmd.rect.w == cmd.rect.h) dots.push_back(cmd);
    else if (cmd.rect.w > cmd.rect.h) lines.push_back(cmd);
    else ticks.push_back(cmd);
  }
  assert(dots.size() == 6);            // four spaces of line 2, two trailing on line 4
  assert(lines.size() == 2 && ticks.size() == 2);

  // Line 2: the dots are in the cells of its four leading spaces.
  std::sort(dots.begin(), dots.end(), [](const GfxCmd &a, const GfxCmd &b) {
    return a.rect.y != b.rect.y ? a.rect.y < b.rect.y : a.rect.x < b.rect.x;
  });
  F32 step = dots[1].rect.x - dots[0].rect.x;
  assert(_Near(step, cell));
  for (int k = 1; k < 4; k++) assert(_Near(dots[k].rect.x - dots[0].rect.x, k * cell));
  assert(dots[0].rect.y == dots[3].rect.y && dots[4].rect.y == dots[5].rect.y && dots[4].rect.y > dots[0].rect.y);
  // The tabs are two tab stops wide each, side by side.
  std::sort(lines.begin(), lines.end(), [](const GfxCmd &a, const GfxCmd &b) { return a.rect.x < b.rect.x; });
  F32 tab_w = res.tab_width * cell;
  assert(_Near(lines[1].rect.x - lines[0].rect.x, tab_w));
  assert(lines[0].rect.w < tab_w && lines[0].rect.w > tab_w - 6);

  // The setting off again: back to the plain frame.
  ed->show_whitespace = false;
  assert(_Added(off, _Draw(t, ed)).empty());
}
REGISTER_TEST(test_show_whitespace_marks);

// A guide at the left edge of each level of indentation; an empty line inside
// a block keeps the guides of the block, one outside has none.
void test_indent_guides()
{
  TestApp t({{"a.txt", "a\n    b\n        c\n\n    d\n\ne\n"}}, "a.txt");
  Editor *ed = _Open(t);
  ResourcePack &res = t.Window().res.pack;
  const F32 cell = GetTextSize(res, "font.code", std::string(64, 'M')).x / 64.0f;
  assert(ed->doc_info.indent_style == DocIndentStyle::SPACES && ed->doc_info.indent_size == 4);

  Frame off = _Draw(t, ed);
  ed->show_indent_guides = true;
  std::vector<GfxCmd> guides = _Added(off, _Draw(t, ed));
  // Line 2: one; line 3: two; the empty line 4 (between 8 and 4 columns): one;
  // line 5: one; the empty line 6 and the others: none.
  assert(guides.size() == 5);
  for (const GfxCmd &g : guides) assert(g.rect.w == 1.0f && g.rect.h > 10.0f);
  std::sort(guides.begin(), guides.end(), [](const GfxCmd &a, const GfxCmd &b) {
    return a.rect.y != b.rect.y ? a.rect.y < b.rect.y : a.rect.x < b.rect.x;
  });
  F32 origin = guides[0].rect.x;
  assert(_Near(guides[2].rect.x, origin + 4 * cell));   // line 3's second level
  assert(guides[1].rect.y == guides[2].rect.y && guides[3].rect.y > guides[2].rect.y);
  assert(_Near(guides[3].rect.x, origin) && _Near(guides[4].rect.x, origin));

  // Wrapped text draws them too, on the row each line starts.
  ed->word_wrap = true;
  ed->show_indent_guides = false;
  Frame wrapped_plain = _Draw(t, ed);
  ed->show_indent_guides = true;
  assert(_Added(wrapped_plain, _Draw(t, ed)).size() == 5);
}
REGISTER_TEST(test_indent_guides);

// Both on, the two marks don't disturb each other or the text.
void test_whitespace_and_guides_together()
{
  TestApp t({{"a.txt", "a\n    b\n"}}, "a.txt");
  Editor *ed = _Open(t);
  Frame off = _Draw(t, ed);
  ed->show_whitespace = true;
  size_t ws = _Added(off, _Draw(t, ed)).size();
  ed->show_indent_guides = true;
  ed->show_whitespace = false;
  size_t guides = _Added(off, _Draw(t, ed)).size();
  ed->show_whitespace = true;
  assert(ws == 4 && guides == 1);
  assert(_Added(off, _Draw(t, ed)).size() == ws + guides);
}
REGISTER_TEST(test_whitespace_and_guides_together);
