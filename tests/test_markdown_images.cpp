// Markdown images drawn from files: ResolveImagePath finds an image's file
// from its src and the markdown's folder, FileImages loads it into the
// window's pack and notices when it changes, and a MARKDOWN element lays an
// image block out as one line the image's size (fitted to the width).

#include "test_common.hpp"
#include "test_app.hpp"
#include "Ext/LuaRunner.hpp"
#include "Ext/LuaHostApi.hpp"
#include "Gfx/FileImages.hpp"
#include "UI/Builder.hpp"
#include "UI/DeclarativeUi.hpp"
#include "UI/Layout.hpp"
#include "Redactor/MarkdownView.hpp"
#include "Redactor/RedactorWindow.hpp"
#include "TextEngine/Editor.hpp"
#include <cassert>
#include <cmath>
#include <fstream>
#include <iterator>
#include <filesystem>
#include <string>
#include <vector>

namespace {

// A w x h BMP at `path` (SDL_image reads BMP like any other format).
void _WriteImage(const std::filesystem::path &path, int w, int h)
{
  SDL_Surface *surface = SDL_CreateSurface(w, h, SDL_PIXELFORMAT_RGBA8888);
  assert(surface);
  SDL_FillSurfaceRect(surface, nullptr, 0xFF8800FF);
  bool saved = SDL_SaveBMP(surface, path.string().c_str());
  SDL_DestroySurface(surface);
  assert(saved);
}

// The MARKDOWN element's lines when `source` is laid out `width` wide with
// images under `base`.
std::vector<MdLine> _Lay(ResourcePack &res, const std::string &source, const std::string &base, F32 width)
{
  FocusManager focus = FocusManager::Create();
  UiBuilder ui = UiBuilder::BeginRoot(&focus, &res, width, 2000.0f);
  ui.BeginColumn();
  ui.SetDims(ui.DimProp(1), ui.DimProp(1));
  ui.Markdown(source, 0xDDDDDDFF, base);
  ui.End();
  ui.End();
  UiBuilderResult built = ui.Leak();
  LayoutResult layout;
  Layout(&built, &focus, 1.0f, &layout);
  std::vector<MdLine> lines;
  for (UZ i = 0; i < layout.count; i++) {
    LayoutResultObj *obj = &layout.results[i];
    if (obj->element->media_type != UiMediaType::MARKDOWN) continue;
    for (UZ l = 0; l < obj->wrap_count; l++) lines.push_back(layout.md_lines[obj->wrap_first + l]);
  }
  built.Free();
  return lines;
}

} // namespace

// Relative paths are under the base (percent-escapes read, a query or
// fragment dropped); absolute paths and file:// URLs stand alone; web and
// data URLs, bare fragments, and relative paths with no base aren't files.
void test_markdown_image_paths_resolve()
{
  namespace fs = std::filesystem;
  std::string base = (fs::path("/") / "docs" / "guide").string();
  auto under = [&](const char *rel) { return (fs::path(base) / rel).lexically_normal().string(); };

  assert(ResolveImagePath(base, "img/a.png") == under("img/a.png"));
  assert(ResolveImagePath(base, "./img/../b.png") == under("b.png"));
  assert(ResolveImagePath(base, "my%20pic.png") == under("my pic.png"));
  assert(ResolveImagePath(base, "a.png?v=2#top") == under("a.png"));
  assert(ResolveImagePath("", "img/a.png").empty());

#ifndef _WIN32
  assert(ResolveImagePath(base, "/opt/x.png") == "/opt/x.png");
  assert(ResolveImagePath("", "file:///opt/my%20x.png") == "/opt/my x.png");
#endif
  assert(ResolveImagePath(base, "https://example.com/a.png").empty());
  assert(ResolveImagePath(base, "data:image/png;base64,AAAA").empty());
  assert(ResolveImagePath(base, "//cdn.example.com/a.png").empty());
  assert(ResolveImagePath(base, "#anchor").empty());
  assert(ResolveImagePath(base, "").empty());
}
REGISTER_TEST(test_markdown_image_paths_resolve);

// An image alone in its paragraph is laid out the image's size, shrunk to the
// width; one that can't be loaded (missing, not an image, a web URL) is its
// alt text. Its texture is in the window's pack under the id the line names.
void test_markdown_element_draws_images()
{
  TestApp t;
  ResourcePack &res = t.Window().res.pack;
  assert(res.renderer);
  std::filesystem::path dir = t.workspace / "docs";
  std::filesystem::create_directories(dir / "img");
  _WriteImage(dir / "img" / "wide.bmp", 1000, 100);
  _WriteImage(dir / "img" / "small.bmp", 40, 30);
  {
    std::ofstream(dir / "img" / "broken.png") << "not a png";
  }

  const std::string source =
    "# Title\n\n"
    "![wide](img/wide.bmp)\n\n"
    "![small](img/small.bmp)\n\n"
    "![missing](img/none.png)\n\n"
    "![broken](img/broken.png)\n\n"
    "![web](https://example.com/a.png)\n";
  std::vector<MdLine> lines = _Lay(res, source, dir.string(), 500);

  std::vector<const MdLine *> images;
  std::vector<std::string> texts;
  for (const MdLine &line : lines) {
    if (line.kind == MdLineKind::IMAGE) images.push_back(&line);
    else {
      std::string text;
      for (const MdSegment &seg : line.segments) text += seg.text;
      texts.push_back(text);
    }
  }
  assert(images.size() == 2);
  assert(images[0]->image_w == 500 && images[0]->image_h == 50);
  assert(images[0]->segments.size() == 1 && images[0]->segments[0].text == "wide");
  assert(images[1]->image_w == 40 && images[1]->image_h == 30);
  assert(texts == (std::vector<std::string>{"Title", "missing", "broken", "web"}));

  const FileImages::Entry *wide = res.file_images.Get(res, images[0]->image);
  assert(wide && wide->w == 1000 && wide->h == 100);
  assert(res.GetImage(wide->res_id) && res.GetImage(wide->res_id)->texture);

  // Without a base, the relative paths aren't found.
  lines = _Lay(res, source, "", 500);
  for (const MdLine &line : lines) assert(line.kind != MdLineKind::IMAGE);
}
REGISTER_TEST(test_markdown_element_draws_images);

// An image edited after it was shown is loaded again when it's next looked at
// (after recheck_ms): its new size lays the markdown out again, and its
// texture has a new id so the screen redraws it. One that goes away shows as
// its alt text; one that appears later shows.
void test_markdown_images_follow_their_files()
{
  TestApp t;
  ResourcePack &res = t.Window().res.pack;
  res.file_images.recheck_ms = 0;
  std::filesystem::path pic = t.workspace / "pic.bmp";
  _WriteImage(pic, 60, 20);
  const std::string source = "![pic](pic.bmp)\n";
  std::string base = t.workspace.string();

  std::vector<MdLine> lines = _Lay(res, source, base, 400);
  assert(lines.size() == 1 && lines[0].kind == MdLineKind::IMAGE && lines[0].image_w == 60);
  std::string first_id = res.file_images.Get(res, lines[0].image)->res_id;
  U64 generation = res.file_images.generation;

  // A file's time can have a coarse resolution: make sure it moves.
  _WriteImage(pic, 80, 40);
  std::filesystem::last_write_time(pic, std::filesystem::last_write_time(pic) + std::chrono::seconds(2));
  const FileImages::Entry *edited = res.file_images.Get(res, lines[0].image);
  assert(edited && edited->w == 80 && edited->res_id != first_id);
  assert(res.file_images.generation > generation);
  assert(!res.GetImage(first_id)); // the old texture is freed
  lines = _Lay(res, source, base, 400);
  assert(lines.size() == 1 && lines[0].image_w == 80 && lines[0].image_h == 40);

  std::filesystem::remove(pic);
  lines = _Lay(res, source, base, 400);
  // The layout was cached at this generation: looking the image up (as
  // drawing does) notices it went away, and the next layout shows the alt.
  assert(!res.file_images.Get(res, lines[0].image));
  lines = _Lay(res, source, base, 400);
  assert(lines.size() == 1 && lines[0].kind == MdLineKind::TEXT);

  _WriteImage(pic, 10, 10);
  // Nothing draws a text line's image, so a new document (an edit, as a
  // preview makes) is what finds it.
  lines = _Lay(res, source + "\n", base, 400);
  assert(lines.size() == 1 && lines[0].kind == MdLineKind::IMAGE && lines[0].image_w == 10);
}
REGISTER_TEST(test_markdown_images_follow_their_files);

// The bundled markdown-preview plugin shows an image next to the open file:
// a frame of its panel draws the image's texture, inside the panel, at the
// image's size.
void test_markdown_preview_panel_draws_image()
{
  auto read = [](const char *path) {
    std::ifstream in(path, std::ios::binary);
    assert(in && "run from the checkout, where extensions/ is");
    return std::string(std::istreambuf_iterator<char>(in), {});
  };
  TestApp::UserConfig("extensions_enabled = [\"markdown-preview\"]");
  TestApp t({{"README.md", "# Doc\n\n![logo](img/logo.bmp)\n\nafter\n"},
             {"plugins/markdown-preview/plugin.toml", read("extensions/markdown-preview/plugin.toml")},
             {"plugins/markdown-preview/main.lua", read("extensions/markdown-preview/main.lua")}},
            "README.md");
  std::filesystem::create_directories(t.workspace / "img");
  _WriteImage(t.workspace / "img" / "logo.bmp", 64, 32);
  assert(t.FramesUntil([&] { return t.ActiveEditor() != nullptr; }));
  t.app->ext_host.LoadDirectoryWithRegistry((t.workspace / "plugins").string(), &t.app->commands);

  RedactorWindow &w = t.Window();
  w.layout.show_sidebar = true;
  w.layout.show_sidebar_panel = true;
  w.sidebar_view = SidebarViewKind::PLUGIN_PANEL;
  w.plugin_panel = "markdown-preview/preview";
  assert(t.FramesUntil([&] { return t.app->ext_host.panels["markdown-preview/preview"].has_root; }));

  const GfxCmd *drawn = nullptr;
  assert(t.FramesUntil([&] {
    for (const GfxCmd &cmd : w.gfx_buffer.commands) {
      if (cmd.type == GfxCmd::Type::IMAGE && cmd.resource_path.substr(0, 7) == "md.img.") drawn = &cmd;
    }
    return drawn != nullptr;
  }));
  SDL_FRect panel = w.layout.sidebar_panel_rect;
  assert(drawn->rect.x >= panel.x && drawn->rect.x + drawn->rect.w <= panel.x + panel.w + 0.5f);
  // 64 x 32 layout units, drawn at the window's scale (unless the panel is
  // narrower, when it keeps its shape).
  assert(std::abs(drawn->rect.w - 2 * drawn->rect.h) < 1.0f);
  assert(drawn->rect.w <= 64 * w.scale + 0.5f && drawn->rect.w > 0);
  assert(w.res.pack.GetImage(drawn->resource_path));
}
REGISTER_TEST(test_markdown_preview_panel_draws_image);

// MarkdownView (Agent replies, extension READMEs, hover docs) draws an image
// block from its file under options.image_base: one image element the
// image's size (shrunk to the width), in a row with an ID so it's clickable,
// and ContentHeight/ContentWidth count it. Without the base it's alt text.
// Its link opens the image in the editor's image view.
void test_markdown_view_draws_images()
{
  TestApp t({{"notes.txt", "x\n"}}, "notes.txt");
  std::filesystem::create_directories(t.workspace / "img");
  _WriteImage(t.workspace / "img" / "chart.bmp", 300, 150);
  assert(t.FramesUntil([&] { return t.ActiveEditor() != nullptr; }));
  RedactorWindow &w = t.Window();
  const std::string text = "Here:\n\n![chart](img/chart.bmp)\n\nDone.";

  // One frame's worth: Put inside a screen, laid out; the image elements.
  struct Drawn { std::string res; Rect rect; U64 row_hash; };
  auto draw = [&](MarkdownView &md, F32 width, const std::string &base) {
    w.res.pack.SetFontPhase(FontPhase::LAYOUT);
    UiBuilder ui = UiBuilder::BeginRoot(&w.focus, &w.res.pack, 1000, 1000, &w.ui_arena);
      ui.BeginScreen();
      ui.SetDims(ui.DimProp(1), ui.DimProp(1));
      MarkdownView::Options options;
      options.image_base = base;
      options.on_link = [](const std::string &) {};
      md.Put(w, ui, 7, text, width, options);
      ui.End();
    ui.End();
    w.res.pack.SetFontPhase(FontPhase::RENDER);
    UiBuilderResult result = ui.Leak();
    LayoutResult layout;
    Layout(&result, &w.focus, 1.0f, &layout);
    std::vector<Drawn> images;
    for (UZ i = 0; i < layout.count; i++) {
      LayoutResultObj *obj = &layout.results[i];
      if (obj->element->media_type != UiMediaType::IMAGE) continue;
      std::string res(obj->element->resource);
      if (res.rfind("md.img.", 0) != 0) continue;
      images.push_back({res, obj->rect, obj->element->parent ? obj->element->parent->hash : 0});
    }
    result.Free();
    return images;
  };

  MarkdownView md;
  std::vector<Drawn> images = draw(md, 200, t.workspace.string());
  assert(images.size() == 1);
  assert(std::abs(images[0].rect.w - 200) < 0.5f && std::abs(images[0].rect.h - 100) < 0.5f);
  assert(images[0].row_hash != 0); // clickable
  assert(w.res.pack.GetImage(images[0].res));

  // The measuring calls see it too: ContentWidth fits it, ContentHeight has it.
  {
    UiBuilder ui = UiBuilder::BeginRoot(&w.focus, &w.res.pack, 800, 600);
    MarkdownView fresh;
    F32 width = fresh.ContentWidth(w, ui, 1, text, 600, false, t.workspace.string());
    assert(width >= 300 && width <= 301);
    assert(fresh.ContentHeight(ui, 1) >= 150);
    ui.End();
    ui.Leak().Free();
  }

  // Copied, it's its alt text, or as HTML the image by its source.
  MdSelection all;
  all.anchor = {0, 0};
  all.cursor = {(int)md.cache[7].lines.size() - 1, md.cache[7].line_text.back().size()};
  std::string copied = md.SelectedText(7, all);
  assert(copied.find("chart") != std::string::npos && copied.find("Done.") != std::string::npos);
  std::string html = md.SelectedHtml(7, all);
  assert(html.find("<p><img src=\"img/chart.bmp\" alt=\"chart\"></p>") != std::string::npos);
  assert(html.find("<p>Done.</p>") != std::string::npos);

  // No base: the relative path isn't found, and the alt text is drawn.
  MarkdownView plain;
  assert(draw(plain, 200, "").empty());

  // The image's link opens it in the editor's image view.
  MarkdownView::OpenLink(w, "img/chart.bmp", {t.workspace.string()});
  assert(t.FramesUntil([&] { return t.ActiveEditor() && t.ActiveEditor()->IsImage(); }));
}
REGISTER_TEST(test_markdown_view_draws_images);

// ui.markdown's second argument carries the folder relative images are in,
// and the panel's widget hands it to the builder.
void test_lua_ui_markdown_image_base()
{
  auto runner = RefCnt<LuaRunner>::Make();
  runner->self_ref = runner;
  runner->plugin_name = "md_base";
  assert(runner->Init("md_base.lua"));
  assert(runner->RegisterHostModules());
  LuaHostApi::SetActiveRunner(runner);
  assert(runner->LoadScript("md_base.lua", R"lua(
    local ui = require("redactor.ui")
    function check()
      local t = ui.markdown("![x](x.png)", { base = "/some/dir" })
      assert(t.kind == "markdown" and t.base == "/some/dir")
      assert(ui.markdown("text").base == nil)
      assert(ui.markdown("text", {}).base == nil)
      return true
    end
  )lua"));
  assert(runner->CallEntry("check"));
  LuaHostApi::SetActiveRunner({});
}
REGISTER_TEST(test_lua_ui_markdown_image_base);
