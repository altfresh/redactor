// The web tab's view: what it makes of typed addresses, and how it talks to its
// helper, here fake_web_helper.py, which speaks the redactor-web protocol offline.
#include "test_common.hpp"
#include "test_app.hpp"
#include "TextEngine/Editor.hpp"
#include "TextEngine/WebPageView.hpp"
#include "Ext/ExtensionRegistry.hpp"
#include "Ext/HighlightScopes.hpp"
#include "Gfx/ResourcePack.hpp"
#include "Services/LspService.hpp"
#include <cassert>
#include <filesystem>
#include <functional>
#include <string>

namespace fs = std::filesystem;

void test_web_address_bar_input_becomes_url()
{
  LspService lsp(std::vector<LspLaunch>{});
  HighlightScopes hl;
  ResourcePack res;
  ExtensionRegistry registry;
  Editor ed(lsp, hl, res, registry);
  WebPageView web;
  web.Open(ed, "");
  assert(!ed.file_target.is_file && ed.file_target.filename.empty() && ed.read_only);
  assert(web.TabTitle() == "New Tab");

  // Not started yet: Navigate only remembers where to go.
  auto go = [&](const char *typed) {
    web.Navigate(typed);
    return web.url;
  };
  assert(go("example.com") == "https://example.com");
  assert(go("  example.com/a?b=c  ") == "https://example.com/a?b=c");
  assert(go("http://example.com") == "http://example.com");
  assert(go("localhost:8000") == "http://localhost:8000");
  assert(go("/tmp/page.html") == "file:///tmp/page.html");
  assert(go("about:blank") == "about:blank");
  assert(go("servo browser") == "https://html.duckduckgo.com/html/?q=servo+browser");
  assert(go("c++") == "https://html.duckduckgo.com/html/?q=c%2B%2B");
  assert(web.address.buf == web.url);
  // Blank input keeps the page.
  assert(go("   ") == "https://html.duckduckgo.com/html/?q=c%2B%2B");
  assert(web.TabTitle() == web.url);
}
REGISTER_TEST(test_web_address_bar_input_becomes_url);

void test_web_view_follows_its_helper()
{
  if (std::system("python3 --version > /dev/null 2>&1") != 0) TestSkip("no python3 for the fake web helper");
  fs::path script = fs::path(__FILE__).parent_path() / "fake_web_helper.py";

  LspService lsp(std::vector<LspLaunch>{});
  HighlightScopes hl;
  ResourcePack res;  // no renderer: frames are acknowledged but not shown
  ExtensionRegistry registry;
  Editor ed(lsp, hl, res, registry);
  ed.content_view = Box<WebPageView>::Make();
  WebPageView &web = *ed.Web();
  web.helper_command = {"python3", "-I", script.string()};
  web.Open(ed, "");
  web.Navigate("first.test");

  GfxBuffer buf;
  auto draw_until = [&](const std::function<bool()> &done) {
    for (int i = 0; i < 500; i++) {
      buf.Reset();
      GfxBuilder gfx = GfxBuilder::Begin(&buf);
      web.Draw(ed, {0, 0, 64, 48}, gfx, res);
      gfx.End();
      if (done()) return true;
      SDL_Delay(10);
    }
    return false;
  };

  // The first draw starts the helper at the page; its events update the view.
  assert(draw_until([&] { return web.title == "Page first.test"; }));
  assert(web.url == "https://first.test");
  assert(web.address.buf == "https://first.test");
  assert(web.TabTitle() == "Page first.test");
  // Its frame was answered: the helper reports history after each frame_done.
  assert(draw_until([&] { return web.can_go_forward; }));
  assert(draw_until([&] { return !web.loading; }));

  // A typed address goes to the running helper.
  web.Navigate("second.test");
  assert(draw_until([&] { return web.title == "Page second.test"; }));
  assert(draw_until([&] { return web.can_go_back; }));

  // While the address bar is being typed in, the page's url doesn't overwrite it.
  web.address.focused = true;
  web.address.buf = "half typ";
  web.Navigate("third.test");
  web.address.buf = "half typ";
  assert(draw_until([&] { return web.title == "Page third.test"; }));
  assert(web.address.buf == "half typ");
  web.address.focused = false;

  // A helper that dies is reported, with its last words, and Reload starts a new one.
  web.Navigate("crash.test");
  assert(draw_until([&] { return !web.error_msg.empty(); }));
  assert(web.error_msg.find("exited") != std::string::npos);
  assert(web.error_msg.find("boom") != std::string::npos);
  web.Navigate("fourth.test");
  assert(draw_until([&] { return web.title == "Page fourth.test"; }));
  assert(web.error_msg.empty());

  ed.content_view = Box<ContentView>();  // stops the helper
}
REGISTER_TEST(test_web_view_follows_its_helper);

// An empty tab starts no helper; the first address starts one at it. (Servo's
// own blank first page would replace a `load` sent while it is still loading.)
// The helper here doesn't exist, so starting it shows up as an error.
void test_web_view_starts_its_helper_at_the_first_address()
{
  LspService lsp(std::vector<LspLaunch>{});
  HighlightScopes hl;
  ResourcePack res;
  ExtensionRegistry registry;
  Editor ed(lsp, hl, res, registry);
  ed.content_view = Box<WebPageView>::Make();
  WebPageView &web = *ed.Web();
  web.helper_command = {"/nonexistent/redactor-web"};
  web.Open(ed, "");

  GfxBuffer buf;
  auto draw = [&](int frames) {
    for (int i = 0; i < frames; i++) {
      buf.Reset();
      GfxBuilder gfx = GfxBuilder::Begin(&buf);
      web.Draw(ed, {0, 0, 64, 48}, gfx, res);
      gfx.End();
      SDL_Delay(10);
    }
  };
  draw(50);
  assert(web.error_msg.empty());

  web.Navigate("first.test");
  for (int i = 0; i < 100 && web.error_msg.empty(); i++) draw(1);
  assert(!web.error_msg.empty());
}
REGISTER_TEST(test_web_view_starts_its_helper_at_the_first_address);

// The web keys are registered first, so they must pass on outside a web tab:
// in a text tab Alt+Left/Right still go back and forward, and Ctrl+L still
// selects the line.
void test_web_keys_keep_their_meaning_in_text_tabs()
{
  const std::string text = "one\ntwo\nthree\nfour\n";
  TestApp t({{"a.txt", text}}, "a.txt");
  RedactorWindow &w = t.Window();
  Editor *ed = nullptr;
  assert(t.FramesUntil([&] { return (ed = w.GetEditor()) != nullptr; }));
  assert(!ed->Web() && !w.TextFieldHasKeys());
  const RedactorWindow::NavLocation there = {ed->file_target.filename, {3, 0}};

  w.nav_back_stack = {there};
  w.nav_forward_stack.clear();
  t.Key(SDLK_LEFT, SDL_KMOD_ALT);
  t.Frames(2);
  assert(w.nav_back_stack.empty() && w.nav_forward_stack.size() == 1);
  assert(ed->cursor_a.line == 3);

  t.Key(SDLK_RIGHT, SDL_KMOD_ALT);
  t.Frames(2);
  assert(w.nav_forward_stack.empty() && w.nav_back_stack.size() == 1);

  ed->cursor_a = ed->cursor_b = {1, 1};
  t.Key(SDLK_L, SDL_KMOD_CTRL);
  t.Frames(2);
  assert(ed->cursor_a != ed->cursor_b);
  assert(TestApp::Text(*ed) == text);
}
REGISTER_TEST(test_web_keys_keep_their_meaning_in_text_tabs);
