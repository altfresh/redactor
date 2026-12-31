// Render-on-demand (e-ink / low-power), opt-in via --render-on-demand.
// When on, the loop presents only after input / during animation / while async
// work is pending, so an idle window refreshes zero times. Default mode draws
// every tick as always.
#include "test_app.hpp"
#include "UI/Theme.hpp"
#include "Ext/HighlightScopes.hpp"

namespace {

// Gray level of an 0xRRGGBBAA color (its R channel); only meaningful when gray.
int _Lum(Rgba c) { return (int)((c >> 24) & 0xFF); }
bool _IsGray(Rgba c) { return ((c >> 24) & 0xFF) == ((c >> 16) & 0xFF) && ((c >> 16) & 0xFF) == ((c >> 8) & 0xFF); }

Rgba _ScopeColor(RedactorApp *app, const char *scope)
{
  return app->hl.GetOr(app->hl.Map(scope), {0}).color;
}

Editor *_Open(TestApp &t, const std::string &file = "notes.txt")
{
  assert(t.FramesUntil([&] { return t.ActiveEditor() != nullptr; }));
  t.Frames(2);
  Editor *editor = t.ActiveEditor();
  assert(std::filesystem::path(editor->file_target.filename).filename() == file);
  editor->is_focused = true;
  return editor;
}

// Runs a window of iterations; returns how many of them actually drew.
U64 _DrawnOver(TestApp &t, int iters)
{
  U64 before = t.app->frames_drawn;
  for (int i = 0; i < iters; i++) t.Frames(1);
  return t.app->frames_drawn - before;
}

// Default mode (no flag): every iteration draws.
void test_app_render_default_draws_every_tick()
{
  TestApp t({{"notes.txt", "hi\n"}}, "notes.txt");
  _Open(t);
  assert(!t.app->render_on_demand);
  // 10 iterations, 10 draws — the loop never skips in default mode.
  assert(_DrawnOver(t, 10) == 10);
}
REGISTER_TEST(test_app_render_default_draws_every_tick);

// Render-on-demand: quiesces to zero draws when idle, wakes on input.
void test_app_render_on_demand_quiesces_and_wakes()
{
  TestApp t({{"notes.txt", "hi\n"}}, "notes.txt", {"--render-on-demand=80"});
  _Open(t);
  assert(t.app->render_on_demand);

  // Let the UI settle: run windows of iterations until one draws nothing (the
  // settle window has lapsed and no toast/scroll animation remains).
  int tries = 0;
  while (_DrawnOver(t, 12) > 0 && tries < 60) tries++;
  assert(tries < 60);  // it must reach a quiet state

  // Now fully idle: a stretch of iterations presents nothing at all.
  assert(_DrawnOver(t, 12) == 0);

  // Input wakes it: a cursor move draws again.
  U64 before = t.app->frames_drawn;
  t.Key(SDLK_RIGHT);
  assert(t.app->frames_drawn > before);

  // ...and it quiesces again afterwards.
  tries = 0;
  while (_DrawnOver(t, 12) > 0 && tries < 60) tries++;
  assert(tries < 60);
  assert(_DrawnOver(t, 12) == 0);
}
REGISTER_TEST(test_app_render_on_demand_quiesces_and_wakes);

// A file queued while the window is idle (a file dialog's answer) opens
// without any input.
void test_app_render_on_demand_opens_file_when_idle()
{
  TestApp t({{"notes.txt", "hi\n"}, {"other.txt", "yo\n"}}, "notes.txt", {"--render-on-demand=80"});
  _Open(t);
  int tries = 0;
  while (_DrawnOver(t, 12) > 0 && tries < 60) tries++;
  assert(tries < 60);

  OpenFile(t.Window(), (t.workspace / "other.txt").string());
  assert(t.FramesUntil([&] {
    return std::filesystem::path(t.ActiveEditor()->file_target.filename).filename() == "other.txt";
  }));
}
REGISTER_TEST(test_app_render_on_demand_opens_file_when_idle);

// --eink display profile: render-on-demand + paper theme + reduce-motion.
void test_app_eink_profile()
{
  {
    TestApp t({{"notes.txt", "hi\n"}}, "notes.txt", {"--eink"});
    _Open(t);
    assert(t.app->eink);
    assert(t.app->render_on_demand);          // e-ink implies render-on-demand
    assert(GetUiTheme() == UiTheme::LIGHT);    // paper theme
    assert(ReduceMotion());                    // snap scrolling, no idle motion
    assert(!t.app->config.terminal_cursor_blink);

    // Grayscale syntax: tokens separate by darkness, not hue.
    Rgba comment = _ScopeColor(t.app.get(), "editor.scope.comment");
    Rgba keyword = _ScopeColor(t.app.get(), "editor.scope.keyword");
    Rgba str     = _ScopeColor(t.app.get(), "editor.scope.string");
    assert(_IsGray(comment) && _IsGray(keyword) && _IsGray(str));
    // Comments recede (lightest); code keywords are the most prominent (darkest);
    // strings sit between them.
    assert(_Lum(comment) > _Lum(str));
    assert(_Lum(str) > _Lum(keyword));

    // Second axis beyond darkness: weight/shape. Keywords/types bold; comments
    // and strings italic. (See the font.code.* variants for how it renders.)
    auto style = [&](const char *scope) { return t.app->hl.GetOr(t.app->hl.Map(scope), {0}); };
    assert(style("editor.scope.keyword").bold && !style("editor.scope.keyword").italic);
    assert(style("editor.scope.type").bold);
    assert(style("editor.scope.comment").italic && !style("editor.scope.comment").bold);
    assert(style("editor.scope.string").italic);
  }
  {
    // A plain app leaves the display globals off (per-construction reset).
    TestApp t({{"notes.txt", "hi\n"}}, "notes.txt");
    _Open(t);
    assert(!t.app->eink);
    assert(GetUiTheme() == UiTheme::DARK);
    assert(!ReduceMotion());
  }
}
REGISTER_TEST(test_app_eink_profile);

} // namespace
