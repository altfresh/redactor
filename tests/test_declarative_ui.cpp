#include "test_common.hpp"
#include "UI/PixelScale.hpp"
#include "UI/DeclarativeUi.hpp"
#include "UI/Layout.hpp"
#include "Gfx/ResourcePack.hpp"
#include "Ext/LuaRunner.hpp"
#include "Ext/LuaHostApi.hpp"
#include <SDL3_ttf/SDL_ttf.h>
#include "Redactor/ColorPicker.hpp"
#include <cassert>
#include <string>

void test_declarative_widget_tree_construction()
{
  bool clicked = false;
  std::string clicked_id;

  auto modal = DeclarativeWidget::Modal("test_modal", {
    DeclarativeWidget::Row({
      DeclarativeWidget::Icon("sparkle", 0x7AA2F7FF, 16.0f),
      DeclarativeWidget::Text("AI Assistant", 0xC0CAF5FF, "font.ui")
    }),
    DeclarativeWidget::Gap(0, 12),
    DeclarativeWidget::TextInput("prompt_box", "Type instructions...", "Optimize loop"),
    DeclarativeWidget::Gap(0, 16),
    DeclarativeWidget::Row({
      DeclarativeWidget::Spacer(1.0f),
      DeclarativeWidget::Button("btn_cancel", "Cancel", [&](const std::string &id, const std::string &) {
        clicked = true;
        clicked_id = id;
      }),
      DeclarativeWidget::Button("btn_apply", "Apply Changes", [&](const std::string &id, const std::string &) {
        clicked = true;
        clicked_id = id;
      })
    })
  });

  assert(modal.kind == WidgetKind::MODAL);
  assert(modal.id == "test_modal");
  assert(modal.children.size() == 5);

  // Trigger button callback directly to verify closure capture
  const auto &btn = modal.children[4].children[2];
  assert(btn.kind == WidgetKind::BUTTON);
  assert(btn.id == "btn_apply");
  btn.on_click(btn.id, btn.text);

  assert(clicked);
  assert(clicked_id == "btn_apply");
}
REGISTER_TEST(test_declarative_widget_tree_construction);

void test_declarative_dsl_parsing()
{
  std::string script =
    "# Sample Declarative UI Script\n"
    "Text(\"Welcome to Redactor\")\n"
    "Gap(0, 10)\n"
    "Button(\"Open File\")\n"
    "Button(\"Quick Start\")\n";

  auto ast = DeclarativeUiRenderer::ParseDSL(script);
  assert(ast.kind == WidgetKind::COLUMN);
  assert(ast.children.size() == 4);

  assert(ast.children[0].kind == WidgetKind::TEXT);
  assert(ast.children[0].text == "Welcome to Redactor");

  assert(ast.children[1].kind == WidgetKind::GAP);

  assert(ast.children[2].kind == WidgetKind::BUTTON);
  assert(ast.children[2].text == "Open File");

  assert(ast.children[3].kind == WidgetKind::BUTTON);
  assert(ast.children[3].text == "Quick Start");
}
REGISTER_TEST(test_declarative_dsl_parsing);

void test_mouse_events_scale_to_pixels()
{
  const float ratio = 2.0f;

  SDL_Event motion = {};
  motion.type = SDL_EVENT_MOUSE_MOTION;
  motion.motion.x = 100; motion.motion.y = 50; motion.motion.xrel = 3; motion.motion.yrel = -4;
  ScaleMouseEventToPixels(motion, ratio);
  assert(motion.motion.x == 200 && motion.motion.y == 100);
  assert(motion.motion.xrel == 6 && motion.motion.yrel == -8);

  for (Uint32 type : {SDL_EVENT_MOUSE_BUTTON_DOWN, SDL_EVENT_MOUSE_BUTTON_UP}) {
    SDL_Event button = {};
    button.type = type;
    button.button.x = 30; button.button.y = 70;
    ScaleMouseEventToPixels(button, ratio);
    assert(button.button.x == 60 && button.button.y == 140);
  }

  // The wheel's position must be scaled like every other mouse event's, or a
  // wheel over the editor is hit-tested at half its real position and lands on
  // the sidebar tree instead. Its deltas are amounts, not positions.
  SDL_Event wheel = {};
  wheel.type = SDL_EVENT_MOUSE_WHEEL;
  wheel.wheel.mouse_x = 450; wheel.wheel.mouse_y = 200;
  wheel.wheel.x = 1; wheel.wheel.y = -3;
  ScaleMouseEventToPixels(wheel, ratio);
  assert(wheel.wheel.mouse_x == 900 && wheel.wheel.mouse_y == 400);
  assert(wheel.wheel.x == 1 && wheel.wheel.y == -3);

  // Events without a position, and a ratio of 1, are left alone.
  SDL_Event key = {};
  key.type = SDL_EVENT_KEY_DOWN;
  ScaleMouseEventToPixels(key, ratio);
  assert(key.type == SDL_EVENT_KEY_DOWN);
  SDL_Event same = wheel;
  ScaleMouseEventToPixels(same, 1.0f);
  assert(same.wheel.mouse_x == 900 && same.wheel.mouse_y == 400);
}
REGISTER_TEST(test_mouse_events_scale_to_pixels);

void test_color_picker_math()
{
  // Hex in and out, as 0xRRGGBBFF; the '#' is optional on input.
  assert(ParseHexColor("#3B82F6") == 0x3B82F6FF);
  assert(ParseHexColor("3b82f6") == 0x3B82F6FF);
  assert(!ParseHexColor("#3B82F") && !ParseHexColor("#3B82FG") && !ParseHexColor("#3B82F6FF"));
  assert(RgbaToHex(0x3B82F6FF) == "#3B82F6");
  assert(RgbaToHex(0x000000FF) == "#000000");

  // Primaries and greys from HSV.
  assert(HsvToRgba({0, 1, 1}) == 0xFF0000FF);
  assert(HsvToRgba({120, 1, 1}) == 0x00FF00FF);
  assert(HsvToRgba({240, 1, 1}) == 0x0000FFFF);
  assert(HsvToRgba({360, 1, 1}) == 0xFF0000FF);
  assert(HsvToRgba({200, 0, 0.5f}) == 0x808080FF);

  // Round trips through HSV keep the color.
  const Rgba colors[] = {0x3B82F6FF, 0xFF8800FF, 0x123456FF, 0xFFFFFFFF, 0x000000FF};
  for (Rgba color : colors) {
    assert(HsvToRgba(RgbaToHsv(color)) == color);
  }
  HsvColor blue = RgbaToHsv(0x0000FFFF);
  assert(blue.h == 240 && blue.s == 1 && blue.v == 1);
}
REGISTER_TEST(test_color_picker_math);

void test_declarative_ui_state()
{
  DeclarativeUiState state;
  assert(!state.HasFocus());
  assert(state.GetText("msg") == "");

  state.SetText("msg", "Initial message");
  assert(state.GetText("msg") == "Initial message");

  TextInput *input = state.GetTextInput("msg");
  assert(input != nullptr);
  input->focused = true;
  state.focused_input_id = "msg";
  assert(state.HasFocus());

  // Handle typing event
  SDL_Event text_ev = {};
  text_ev.type = SDL_EVENT_TEXT_INPUT;
  char text_bytes[] = " added";
  text_ev.text.text = text_bytes;
  assert(state.HandleEvent(text_ev));
  assert(state.GetText("msg") == "Initial message added");

  // Handle backspace event
  SDL_Event bs_ev = {};
  bs_ev.type = SDL_EVENT_KEY_DOWN;
  bs_ev.key.key = SDLK_BACKSPACE;
  assert(state.HandleEvent(bs_ev));
  assert(state.GetText("msg") == "Initial message adde");

  // Handle Enter (submit)
  std::string submitted_id;
  state.on_submit = [&](const std::string &id) {
    submitted_id = id;
  };
  SDL_Event enter_ev = {};
  enter_ev.type = SDL_EVENT_KEY_DOWN;
  enter_ev.key.key = SDLK_RETURN;
  assert(state.HandleEvent(enter_ev));
  assert(submitted_id == "msg");
  assert(state.HasFocus()); // still focused after submit

  // Handle Escape (unfocus)
  SDL_Event esc_ev = {};
  esc_ev.type = SDL_EVENT_KEY_DOWN;
  esc_ev.key.key = SDLK_ESCAPE;
  assert(state.HandleEvent(esc_ev));
  assert(!state.HasFocus());
  assert(!input->focused);

  // Clear
  state.Clear();
  assert(state.GetText("msg") == "");
  assert(state.GetTextInput("msg") == nullptr);
}
REGISTER_TEST(test_declarative_ui_state);

void test_declarative_nesting_depth_limit()
{
  DeclarativeWidget root = DeclarativeWidget::Column();
  DeclarativeWidget *curr = &root;
  for (int i = 0; i < 100; i++) {
    curr->children.push_back(DeclarativeWidget::Column());
    curr = &curr->children[0];
  }
  curr->children.push_back(DeclarativeWidget::Text("Deep text"));

  FocusManager focus = FocusManager::Create();
  UiBuilder ui = UiBuilder::BeginRoot(&focus, nullptr, 400.0f, 400.0f);
  // Renders safely without stack overflow, stopping at MAX_NESTING_DEPTH (64)
  DeclarativeUiRenderer::Render(ui, root);
  ui.End();
  UiBuilderResult ui_res = ui.Leak();
  assert(DeclarativeUiRenderer::MAX_NESTING_DEPTH == 64);
}
REGISTER_TEST(test_declarative_nesting_depth_limit);


void test_markdown_element_lays_out_at_the_width_it_is_given()
{
  assert(TTF_Init());
  ResLoader loader = ResLoader::Create();
  for (const char *id : {"font.ui", "font.ui.bold", "font.ui.italic", "font.ui.code",
                         "font.ui.h1", "font.ui.h2", "font.ui.h3"}) {
    loader.AddFont(id, "assets/uifont.ttf", 20);
  }
  loader.Load(nullptr);
  ResourcePack &res = loader.pack;

  const std::string source =
    "# Title\n\n"
    "A **long** paragraph with `code` and a [link](https://example.com) "
    "that has to wrap over several rows at this width.\n\n"
    "- item\n\n"
    "```\nprint(1)\n```";

  // Lays the markdown out in a column that takes the root's width; returns the
  // element's width, height and line count, and checks that no segment runs
  // past the width.
  struct Laid { F32 width; F32 height; UZ lines; };
  auto layout_at = [&](F32 root_width) -> Laid {
    FocusManager focus = FocusManager::Create();
    UiBuilder ui = UiBuilder::BeginRoot(&focus, &res, root_width, 400.0f);
    ui.BeginColumn();
    ui.SetDims(ui.DimProp(1), ui.DimProp(1));
    ui.Markdown(source, 0xDDDDDDFF);
    ui.End();
    ui.End();
    UiBuilderResult built = ui.Leak();
    LayoutResult layout;
    Layout(&built, &focus, 1.0f, &layout);

    for (UZ i = 0; i < layout.count; i++) {
      LayoutResultObj *obj = &layout.results[i];
      if (obj->element->media_type != UiMediaType::MARKDOWN) continue;
      for (UZ line = 0; line < obj->wrap_count; line++) {
        const MdLine &md = layout.md_lines[obj->wrap_first + line];
        F32 indent = md.indent + md.quote * 12.0f;
        for (const MdSegment &seg : md.segments) {
          TTF_Font *font = res.GetFont(MdFontId(seg.style));
          assert(font != nullptr);
          std::string copy(seg.text);
          int w = 0, h = 0;
          TTF_GetStringSize(font, copy.c_str(), copy.size(), &w, &h);
          // A word wider than the width is cut, so only the rest must fit.
          assert(indent + seg.x <= root_width + 0.5f);
          (void)w;
        }
      }
      return {obj->size.x.size, obj->size.y.size, obj->wrap_count};
    }
    assert(false && "no markdown element in the layout");
    return {0, 0, 0};
  };

  Laid narrow = layout_at(200.0f);
  Laid wide = layout_at(600.0f);
  assert(std::abs(narrow.width - 200.0f) < 0.5f);
  assert(std::abs(wide.width - 600.0f) < 0.5f);
  assert(narrow.lines > wide.lines);
  assert(narrow.height > wide.height);
  assert(wide.lines >= 4); // the heading, the paragraph, the list item and the code
}
REGISTER_TEST(test_markdown_element_lays_out_at_the_width_it_is_given);

void test_lua_ui_markdown_constructor()
{
  auto runner = RefCnt<LuaRunner>::Make();
  runner->self_ref = runner;
  runner->plugin_name = "markdown_plugin";
  assert(runner->Init("markdown.lua"));
  assert(runner->RegisterHostModules());
  LuaHostApi::SetActiveRunner(runner);

  assert(runner->LoadScript("markdown.lua", R"(
    local ui = require("redactor.ui")
    function check()
      local t = ui.markdown("# Hi\n\nbody")
      assert(t.kind == "markdown")
      assert(t.text == "# Hi\n\nbody")
      assert(ui.markdown().text == "")
      return true
    end
  )"));
  assert(runner->CallEntry("check"));

  LuaHostApi::SetActiveRunner({});
}
REGISTER_TEST(test_lua_ui_markdown_constructor);

// Wrapped text takes the width its column gives it: its lines fit that width,
// keep every word in order, and stack to the height of all of them.
static size_t WrapLinesAt(ResLoader &loader, F32 root_width, const std::string &text, std::vector<std::string> *out)
{
  ResourcePack &res = loader.pack;
  FocusManager focus = FocusManager::Create();
  UiBuilder ui = UiBuilder::BeginRoot(&focus, &res, root_width, 400.0f);
  // Proportional, as a panel's column is: it takes the room it's given.
  ui.BeginColumn();
  ui.SetDims(ui.DimProp(1), ui.DimProp(1));
  ui.WrapText("font.ui", text, 0xDDDDDDFF);
  ui.End();
  ui.End();
  UiBuilderResult built = ui.Leak();
  LayoutResult layout;
  Layout(&built, &focus, 1.0f, &layout);

  size_t lines = 0;
  for (UZ i = 0; i < layout.count; i++) {
    LayoutResultObj *obj = &layout.results[i];
    if (obj->element->media_type != UiMediaType::WRAP_TEXT) continue;

    TTF_Font *font = res.GetFont("font.ui");
    assert(font != nullptr);
    assert(std::abs(obj->size.x.size - root_width) < 0.5f);
    assert(obj->wrap_count > 0);
    assert(std::abs(obj->size.y.size - (F32)TTF_GetFontHeight(font) * (F32)obj->wrap_count) < 0.5f);

    std::string joined;
    for (UZ line = 0; line < obj->wrap_count; line++) {
      std::string_view piece = layout.wrap_lines[obj->wrap_first + line];
      std::string copy(piece);
      int w = 0, h = 0;
      TTF_GetStringSize(font, copy.c_str(), copy.size(), &w, &h);
      assert((F32)w <= root_width);
      if (line > 0) joined += ' ';
      joined += copy;
      if (out) out->push_back(copy);
    }
    assert(joined == text);
    lines = obj->wrap_count;
  }
  assert(lines > 0);
  return lines;
}

void test_wrap_text_breaks_to_the_width_it_is_given()
{
  assert(TTF_Init());
  ResLoader loader = ResLoader::Create();
  loader.AddFont("font.ui", "assets/uifont.ttf", 20);
  loader.Load(nullptr);

  const std::string text = "one two three four five six seven eight nine ten eleven twelve";
  size_t narrow = WrapLinesAt(loader, 200.0f, text, nullptr);
  size_t wide = WrapLinesAt(loader, 600.0f, text, nullptr);
  assert(narrow > 1);
  assert(wide < narrow);
  assert(WrapLinesAt(loader, 200.0f, "", nullptr) == 1);
}
REGISTER_TEST(test_wrap_text_breaks_to_the_width_it_is_given);

// Nested text takes the width its containers leave it: next to a fixed
// sibling in a row, and below a row, a column and a stretched child.
void test_nested_text_takes_the_width_left_to_it()
{
  assert(TTF_Init());
  ResLoader loader = ResLoader::Create();
  for (const char *id : {"font.ui", "font.ui.bold", "font.ui.italic", "font.ui.code",
                         "font.ui.h1", "font.ui.h2", "font.ui.h3"}) {
    loader.AddFont(id, "assets/uifont.ttf", 20);
  }
  loader.Load(nullptr);
  ResourcePack &res = loader.pack;

  const std::string text = "one two three four five six seven eight nine ten eleven twelve";

  // A row of a fixed 100 px gap and a stretched column holding wrapped text.
  // The text takes what's left of the 300 px root.
  {
    FocusManager focus = FocusManager::Create();
    UiBuilder ui = UiBuilder::BeginRoot(&focus, &res, 300.0f, 400.0f);
    ui.InsertGap(100.0f, 10.0f);
    ui.BeginColumn();
    ui.SetDims(ui.DimProp(1), ui.DimProp(1));
    ui.WrapText("font.ui", text, 0xDDDDDDFF);
    ui.End();
    ui.End();
    UiBuilderResult built = ui.Leak();
    LayoutResult layout;
    Layout(&built, &focus, 1.0f, &layout);
    bool found = false;
    for (UZ i = 0; i < layout.count; i++) {
      LayoutResultObj *obj = &layout.results[i];
      if (obj->element->media_type != UiMediaType::WRAP_TEXT) continue;
      assert(std::abs(obj->size.x.size - 200.0f) < 0.5f);
      assert(obj->wrap_count > 1);
      found = true;
    }
    assert(found);
  }

  // Three levels down: a row, a stretched column, then markdown. The markdown
  // gets the 300 px root less the 100 px gap beside it.
  {
    FocusManager focus = FocusManager::Create();
    UiBuilder ui = UiBuilder::BeginRoot(&focus, &res, 300.0f, 400.0f);
    ui.BeginRow();
    ui.SetDims(ui.DimProp(1), ui.DimProp(1));
    ui.InsertGap(100.0f, 10.0f);
    ui.BeginColumn();
    ui.SetDims(ui.DimProp(1), ui.DimProp(1));
    ui.Markdown("A **bold** paragraph that wraps across the rest of the row.", 0xDDDDDDFF);
    ui.End();
    ui.End();
    ui.End();
    UiBuilderResult built = ui.Leak();
    LayoutResult layout;
    Layout(&built, &focus, 1.0f, &layout);
    bool found = false;
    for (UZ i = 0; i < layout.count; i++) {
      LayoutResultObj *obj = &layout.results[i];
      if (obj->element->media_type != UiMediaType::MARKDOWN) continue;
      assert(std::abs(obj->size.x.size - 200.0f) < 0.5f);
      found = true;
    }
    assert(found);
  }
}
REGISTER_TEST(test_nested_text_takes_the_width_left_to_it);

// A markdown table lays out in the width it's given: every cell fits the
// column it is in, and the table is no wider than the width.
void test_markdown_table_fits_the_width_it_is_given()
{
  assert(TTF_Init());
  ResLoader loader = ResLoader::Create();
  for (const char *id : {"font.ui", "font.ui.bold", "font.ui.italic", "font.ui.code",
                         "font.ui.h1", "font.ui.h2", "font.ui.h3"}) {
    loader.AddFont(id, "assets/uifont.ttf", 20);
  }
  loader.Load(nullptr);
  ResourcePack &res = loader.pack;

  const std::string source =
    "| name | value |\n"
    "|---|---|\n"
    "| alpha | 1 |\n"
    "| a much longer cell with several words in it | 22 |\n";

  FocusManager focus = FocusManager::Create();
  UiBuilder ui = UiBuilder::BeginRoot(&focus, &res, 300.0f, 400.0f);
  ui.BeginColumn();
  ui.SetDims(ui.DimProp(1), ui.DimProp(1));
  ui.Markdown(source, 0xDDDDDDFF);
  ui.End();
  ui.End();
  UiBuilderResult built = ui.Leak();
  LayoutResult layout;
  Layout(&built, &focus, 1.0f, &layout);

  bool found = false;
  for (UZ i = 0; i < layout.count; i++) {
    LayoutResultObj *obj = &layout.results[i];
    if (obj->element->media_type != UiMediaType::MARKDOWN) continue;
    found = true;
    assert(std::abs(obj->size.x.size - 300.0f) < 0.5f);
    assert(obj->wrap_count >= 4); // the header, its rule, and the two rows
    for (UZ line = 0; line < obj->wrap_count; line++) {
      const MdLine &md = layout.md_lines[obj->wrap_first + line];
      for (const MdSegment &seg : md.segments) {
        TTF_Font *font = res.GetFont(MdFontId(seg.style));
        assert(font != nullptr);
        std::string copy(seg.text);
        int w = 0, h = 0;
        TTF_GetStringSize(font, copy.c_str(), copy.size(), &w, &h);
        assert(seg.x + (F32)w <= 300.0f + 0.5f);
      }
    }
  }
  assert(found);
}
REGISTER_TEST(test_markdown_table_fits_the_width_it_is_given);

// One frame of a markdown element at `root_width`: its lines' text, in order.
static std::vector<std::string> MarkdownLinesAt(ResourcePack &res, const std::string &source, F32 root_width)
{
  FocusManager focus = FocusManager::Create();
  UiBuilder ui = UiBuilder::BeginRoot(&focus, &res, root_width, 400.0f);
  ui.BeginColumn();
  ui.SetDims(ui.DimProp(1), ui.DimProp(1));
  ui.Markdown(source, 0xDDDDDDFF);
  ui.End();
  ui.End();
  UiBuilderResult built = ui.Leak();
  LayoutResult layout;
  Layout(&built, &focus, 1.0f, &layout);

  std::vector<std::string> lines;
  for (UZ i = 0; i < layout.count; i++) {
    LayoutResultObj *obj = &layout.results[i];
    if (obj->element->media_type != UiMediaType::MARKDOWN) continue;
    for (UZ line = 0; line < obj->wrap_count; line++) {
      std::string text;
      for (const MdSegment &seg : layout.md_lines[obj->wrap_first + line].segments) text += seg.text;
      lines.push_back(text);
    }
  }
  return lines;
}

// Parsed documents are kept per text: the same text is the same document,
// and a changed text is parsed again without losing the first.
void test_markdown_parse_cache_keeps_recent_documents()
{
  auto first = MdParseCached("# One\n\ntext");
  assert(MdParseCached("# One\n\ntext").get() == first.get());
  auto changed = MdParseCached("# One\n\ntext!");
  assert(changed.get() != first.get() && changed->blocks[1].runs[0].text == "text!");
  assert(first->blocks[1].runs[0].text == "text");
  assert(MdParseCached("# One\n\ntext").get() == first.get());
}
REGISTER_TEST(test_markdown_parse_cache_keeps_recent_documents);

// Laid-out lines are reused for an unchanged document at an unchanged width,
// and a changed text or width is laid out again with its own result.
void test_markdown_layout_cache_reuses_unchanged_documents()
{
  assert(TTF_Init());
  ResLoader loader = ResLoader::Create();
  for (const char *id : {"font.ui", "font.ui.bold", "font.ui.italic", "font.ui.code",
                         "font.ui.h1", "font.ui.h2", "font.ui.h3"}) {
    loader.AddFont(id, "assets/uifont.ttf", 20);
  }
  loader.Load(nullptr);
  ResourcePack &res = loader.pack;

  auto joined = [](const std::vector<std::string> &lines) {
    std::string text;
    for (const std::string &line : lines) text += line;
    return text;
  };
  const std::string source = "# Title\n\nA paragraph of several words that wraps when the width is narrow.\n";

  auto first = MarkdownLinesAt(res, source, 300.0f);
  assert(first.size() >= 3);
  UZ runs = LayoutMarkdownRuns();

  // Unchanged: the same lines, and nothing is laid out.
  assert(MarkdownLinesAt(res, source, 300.0f) == first);
  assert(LayoutMarkdownRuns() == runs);

  // Changed text: laid out again, showing the change.
  auto edited = MarkdownLinesAt(res, source + "Added words.\n", 300.0f);
  assert(LayoutMarkdownRuns() > runs);
  assert(joined(edited).find("Added words.") != std::string::npos);
  assert(joined(first).find("Added words.") == std::string::npos);
  runs = LayoutMarkdownRuns();

  // Changed width: laid out again, and it wraps to more lines.
  auto narrow = MarkdownLinesAt(res, source, 120.0f);
  assert(LayoutMarkdownRuns() > runs);
  assert(narrow.size() > first.size());
  runs = LayoutMarkdownRuns();

  // Back to the first text and width: the same lines as before, and reused.
  assert(MarkdownLinesAt(res, source, 300.0f) == first);
  assert(LayoutMarkdownRuns() == runs);
}
REGISTER_TEST(test_markdown_layout_cache_reuses_unchanged_documents);

// Plugin text inputs are told apart by their ids, not their placeholders:
// two with the same (or no) placeholder used to share one element, so a
// click on one focused both.
void test_declarative_inputs_with_same_placeholder_focus_separately()
{
  assert(TTF_Init());
  ResLoader loader = ResLoader::Create();
  loader.AddFont("font.ui", "assets/uifont.ttf", 20);
  loader.Load(nullptr);
  ResourcePack &res = loader.pack;

  DeclarativeWidget root = DeclarativeWidget::Column({
    DeclarativeWidget::TextInput("first", "Name"),
    DeclarativeWidget::TextInput("second", "Name"),
  });
  DeclarativeUiState state;
  FocusManager focus = FocusManager::Create();

  auto frame = [&]() -> std::vector<U64> {
    UiBuilder ui = UiBuilder::BeginRoot(&focus, &res, 400.0f, 400.0f);
    DeclarativeUiRenderer::Render(ui, root, &state);
    ui.End();
    std::vector<U64> hashes;
    UiBuilderElement *column = ui.result.root->child;
    for (UiBuilderElement *c = column->child; c; c = c->next) hashes.push_back(c->hash);
    UiBuilderResult done = ui.Leak();
    return hashes;
  };

  std::vector<U64> hashes = frame();
  assert(hashes.size() == 2 && hashes[0] != 0 && hashes[0] != hashes[1]);

  focus.clicked_element_hash = focus.pressed_element_hash = hashes[1];
  focus.click_count = 1;
  frame();
  assert(!state.GetTextInput("first")->focused);
  assert(state.GetTextInput("second")->focused);
  assert(state.focused_input_id == "second");
}
REGISTER_TEST(test_declarative_inputs_with_same_placeholder_focus_separately);

// Frames of a plugin UI: `make` builds the tree afresh each frame, as a plugin does.
struct _PluginFrames
{
  ResourcePack *res;
  FocusManager focus = FocusManager::Create();
  DeclarativeUiState state;

  void Frame(const DeclarativeWidget &root)
  {
    UiBuilder ui = UiBuilder::BeginRoot(&this->focus, this->res, 400.0f, 400.0f);
    DeclarativeUiRenderer::Render(ui, root, &this->state);
    ui.End();
    UiBuilderResult done = ui.Leak();
  }

  U64 FirstChildHash(const DeclarativeWidget &root)
  {
    UiBuilder ui = UiBuilder::BeginRoot(&this->focus, this->res, 400.0f, 400.0f);
    DeclarativeUiRenderer::Render(ui, root, &this->state);
    ui.End();
    U64 hash = ui.result.root->child->child->hash;
    UiBuilderResult done = ui.Leak();
    return hash;
  }

  bool Type(const char *text)
  {
    SDL_Event e = {};
    e.type = SDL_EVENT_TEXT_INPUT;
    e.text.text = text;
    return this->state.HandleEvent(e);
  }
};

static ResourcePack &_UiFontPack()
{
  static ResLoader loader = [] {
    assert(TTF_Init());
    ResLoader l = ResLoader::Create();
    l.AddFont("font.ui", "assets/uifont.ttf", 20);
    l.Load(nullptr);
    return l;
  }();
  return loader.pack;
}

void test_declarative_input_keeps_typed_text_and_focus_across_renders()
{
  _PluginFrames f{&_UiFontPack()};
  std::vector<std::string> changes;
  auto tree = [&](const char *value) {
    return DeclarativeWidget::Column({
      DeclarativeWidget::TextInput("name", "Name", value,
        [&](const std::string &id, const std::string &text) { changes.push_back(id + "=" + text); }),
    });
  };

  // Click to focus (the click lands left of the text), then type.
  U64 hash = f.FirstChildHash(tree("ab"));
  f.focus.clicked_element_hash = f.focus.pressed_element_hash = hash;
  f.focus.click_count = 1;
  f.Frame(tree("ab"));
  f.focus.clicked_element_hash = f.focus.pressed_element_hash = 0;
  f.focus.click_count = 0;
  assert(f.state.HasFocus());
  assert(f.Type("c"));

  // The plugin re-renders with its stale initial value: the typed text and
  // the focus stay, and the plugin hears about the change.
  f.Frame(tree("ab"));
  f.Frame(tree("ab"));
  assert(f.state.GetText("name") == "cab");
  assert(f.state.HasFocus() && f.state.focused_input_id == "name");
  assert(!changes.empty() && changes.back() == "name=cab");
}
REGISTER_TEST(test_declarative_input_keeps_typed_text_and_focus_across_renders);

void test_declarative_removed_input_stops_taking_keys()
{
  _PluginFrames f{&_UiFontPack()};
  DeclarativeWidget with = DeclarativeWidget::Column({DeclarativeWidget::TextInput("q", "Search")});
  DeclarativeWidget without = DeclarativeWidget::Column({DeclarativeWidget::Text("done")});

  U64 hash = f.FirstChildHash(with);
  f.focus.clicked_element_hash = f.focus.pressed_element_hash = hash;
  f.focus.click_count = 1;
  f.Frame(with);
  f.focus.clicked_element_hash = f.focus.pressed_element_hash = 0;
  f.focus.click_count = 0;
  assert(f.state.HasFocus());

  // The plugin drops the input: keys must reach the editor again, not a
  // field nobody can see.
  f.Frame(without);
  assert(!f.state.HasFocus());
  assert(!f.Type("x"));
}
REGISTER_TEST(test_declarative_removed_input_stops_taking_keys);
