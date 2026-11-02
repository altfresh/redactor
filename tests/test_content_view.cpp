// Editor::content_view: the one view (table, image or hex) shown in place of
// the text. Pins what the editor does the same for each: which accessor sees
// it, whether the text is still the tab's content, that it takes every event,
// that it hides the scope bars, and that it's dropped (with what it holds)
// when the tab changes what it shows or closes.

#include "test_common.hpp"
#include "test_app.hpp"
#include "Ext/ExtensionRegistry.hpp"
#include "Ext/HighlightScopes.hpp"
#include "Gfx/ResourcePack.hpp"
#include "Redactor/RedactorWindow.hpp"
#include "Services/LspService.hpp"
#include "TextEngine/Editor.hpp"
#include <cassert>
#include <filesystem>
#include <fstream>
#include <string>

namespace {

struct Headless
{
  LspService lsp{std::vector<LspLaunch>{}};
  HighlightScopes hl;
  ResourcePack res;
  ExtensionRegistry registry;
};

std::filesystem::path _WriteFile(const std::filesystem::path &dir, const char *name, const std::string &bytes)
{
  std::filesystem::path path = dir / name;
  std::ofstream(path, std::ios::binary) << bytes;
  return path;
}

std::string _Text(const Editor &ed) { return ed.buffer.GetRange(ed.buffer.GetWholeRange()); }

SDL_Event _TextInput(const char *text)
{
  SDL_Event e = {};
  e.type = SDL_EVENT_TEXT_INPUT;
  e.text.text = text;
  return e;
}

SDL_Event _KeyDown(SDL_Keycode key)
{
  SDL_Event e = {};
  e.type = SDL_EVENT_KEY_DOWN;
  e.key.key = key;
  e.key.down = true;
  return e;
}

}  // namespace

// Each kind is seen by its own accessor and no other; a table keeps the text
// as the tab's content, an image or hexdump doesn't.
void test_content_view_accessors_per_kind()
{
  Headless h;
  std::filesystem::path dir = TestTempDir("content_view_kinds");

  Editor text(h.lsp, h.hl, h.res, h.registry);
  assert(!text.content_view && text.HasTextContent());
  assert(!text.Table() && !text.Image() && !text.Hex());

  Editor table(h.lsp, h.hl, h.res, h.registry);
  table.buffer.Insert({0, 0}, "a,b\n1,2\n");
  table.ShowAsTable(h.res);
  assert(table.Table() && table.IsTableShown());
  assert(!table.Image() && !table.Hex());
  assert(table.HasTextContent());

  Editor image(h.lsp, h.hl, h.res, h.registry, (dir / "missing.png").string());  // a failed load keeps the view
  assert(image.Image() && image.IsImage());
  assert(!image.Table() && !image.Hex());
  assert(!image.HasTextContent() && !image.TracksDisk());

  Editor hex(h.lsp, h.hl, h.res, h.registry, _WriteFile(dir, "blob.bin", std::string("\x00\x01\x02\x03", 4)).string());
  assert(hex.Hex() && hex.IsHex());
  assert(!hex.Table() && !hex.Image());
  assert(!hex.HasTextContent() && !hex.TracksDisk());
}
REGISTER_TEST(test_content_view_accessors_per_kind);

// Typing in an image tab never reaches the (empty) text behind it. The table
// and hex tests check the same for theirs.
void test_content_view_takes_every_event()
{
  Headless h;
  std::filesystem::path dir = TestTempDir("content_view_events");
  std::string png = _WriteFile(dir, "a.png", "not a png").string();
  Editor image(h.lsp, h.hl, h.res, h.registry, png);
  image.is_focused = image.is_hovered = true;
  image.rect = {0, 0, 800, 600};
  SDL_Event typed = _TextInput("x");
  image.Event(typed, h.res);
  SDL_Event enter = _KeyDown(SDLK_RETURN);
  image.Event(enter, h.res);
  assert(_Text(image).empty() && !image.is_dirty);
}
REGISTER_TEST(test_content_view_takes_every_event);

// The breadcrumb bar is for text being edited: a view keeps the whole rect.
void test_content_view_has_no_scope_bars()
{
  Headless h;
  std::filesystem::path dir = TestTempDir("content_view_bars");
  auto with_bars = [](Editor &ed) {
    ed.rect = {0, 0, 800, 600};
    ed.show_breadcrumbs = true;
    return ed.TextRect().y != ed.rect.y;
  };

  Editor text(h.lsp, h.hl, h.res, h.registry);
  text.buffer.Insert({0, 0}, "a,b\n1,2\n");
  assert(with_bars(text));
  text.ShowAsTable(h.res);
  assert(!with_bars(text));

  Editor image(h.lsp, h.hl, h.res, h.registry, (dir / "missing.png").string());
  assert(!with_bars(image));
  Editor hex(h.lsp, h.hl, h.res, h.registry, _WriteFile(dir, "blob.bin", std::string("\x00\x01", 2)).string());
  assert(!with_bars(hex));
}
REGISTER_TEST(test_content_view_has_no_scope_bars);

// An image or hex tab has no text to make a table of: ShowAsTable leaves the
// view it has.
void test_show_as_table_keeps_image_and_hex()
{
  Headless h;
  std::filesystem::path dir = TestTempDir("content_view_no_table");
  Editor image(h.lsp, h.hl, h.res, h.registry, (dir / "missing.png").string());
  image.ShowAsTable(h.res);
  assert(image.IsImage() && !image.IsTableShown());

  Editor hex(h.lsp, h.hl, h.res, h.registry, _WriteFile(dir, "blob.bin", std::string("\x00\x01", 2)).string());
  hex.ShowAsTable(h.res);
  assert(hex.IsHex() && !hex.IsTableShown());
}
REGISTER_TEST(test_show_as_table_keeps_image_and_hex);

// Reopening a table's file as hex drops the table; back as text, a .csv or
// .tsv can be a table again, with the text as it was.
void test_reopen_table_as_hex_and_back()
{
  Headless h;
  std::filesystem::path dir = TestTempDir("content_view_reopen");
  for (const char *name : {"t.csv", "t.tsv"}) {
    std::string body = std::string(name).ends_with(".tsv") ? "a\tb\n1\t2\n" : "a,b\n1,2\n";
    Editor ed(h.lsp, h.hl, h.res, h.registry, _WriteFile(dir, name, body).string(), body);
    assert(ed.CanShowTable());
    ed.ShowAsTable(h.res);
    assert(ed.IsTableShown());

    assert(ed.ReopenAsHex());
    assert(ed.IsHex() && !ed.IsTableShown() && !ed.CanShowTable());

    assert(ed.ReopenAsText());
    assert(!ed.content_view && ed.CanShowTable());
    assert(_Text(ed) == body);
    ed.ShowAsTable(h.res);
    assert(ed.IsTableShown());
  }
}
REGISTER_TEST(test_reopen_table_as_hex_and_back);

// The image's texture lives in the window's pack under the view's id; it goes
// when the view does, whether the tab closes or turns to hex.
void test_image_view_frees_its_texture()
{
  TestApp t;
  ResourcePack &res = t.Window().res.pack;
  assert(res.renderer);
  LspService lsp{std::vector<LspLaunch>{}};
  HighlightScopes hl;
  ExtensionRegistry registry;

  // A PNG: the vendored SDL_image is built without BMP.
  std::filesystem::path png = t.workspace / "logo.png";
  std::filesystem::copy_file("assets/logo.png", png);

  std::string id;
  {
    Editor ed(lsp, hl, res, registry, png.string());
    assert(ed.IsImage() && ed.Image()->loaded);
    id = ed.Image()->image_res_id;
    assert(res.GetImage(id));
  }
  assert(!res.GetImage(id));

  Editor ed(lsp, hl, res, registry, png.string());
  id = ed.Image()->image_res_id;
  assert(res.GetImage(id));
  assert(ed.ReopenAsHex());
  assert(ed.IsHex() && !ed.IsImage());
  assert(!res.GetImage(id));
}
REGISTER_TEST(test_image_view_frees_its_texture);
