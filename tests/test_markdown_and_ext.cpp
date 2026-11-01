#include "test_common.hpp"
#include "test_app.hpp"
#include "Ext/Treesitter.hpp"
#include "Ext/HighlightScopes.hpp"
#include "Redactor/Config.hpp"
#include "Redactor/MarkdownView.hpp"
#include "TextEngine/Buffer.hpp"
#include "TextEngine/FoldDetector.hpp"
#include "TextEngine/MdTableParser.hpp"
#include "UI/Builder.hpp"
#include "UI/Layout.hpp"
#include <cassert>
#include <string>
#include <vector>
#include <set>
#include <functional>
#include <tuple>

void test_treesitter_sync_edits()
{
  HighlightScopes hl;
  TreeSitter ts(TreeSitter::Language::CPP);

  Buffer buf;
  buf.Insert({0, 0}, "int main() {\n    return 0;\n}\n");

  // Initial parse
  ts.Reparse(hl, buf);
  assert(ts.tree != nullptr);
  auto segments_initial = ts.GetSegments();
  assert(!segments_initial.empty());

  // Incremental insert: add variable declaration
  std::string inserted_text = "    int x = 42;\n";
  BufferCurs edit_from = {1, 0};
  BufferCurs edit_to = buf.Insert(edit_from, inserted_text);

  TextEdit insert_edit = {
    .kind = TextEdit::Kind::INSERT,
    .range = {edit_from, edit_to},
    .value = inserted_text
  };

  ts.Edit(hl, buf, insert_edit);
  assert(ts.tree != nullptr);
  auto segments_after_insert = ts.GetSegments();
  assert(segments_after_insert.size() >= segments_initial.size());

  // Incremental remove: remove the inserted line
  BufferRange remove_range = {edit_from, edit_to};
  buf.Remove(remove_range);

  TextEdit remove_edit = {
    .kind = TextEdit::Kind::REMOVE,
    .range = remove_range,
    .value = inserted_text
  };

  ts.Edit(hl, buf, remove_edit);
  assert(ts.tree != nullptr);
  auto segments_after_remove = ts.GetSegments();
  assert(!segments_after_remove.empty());
}
REGISTER_TEST(test_treesitter_sync_edits);

// Segment columns are characters, like every BufferCurs: a multi-byte
// character is one column, and a line that starts with one is still colored.
void test_treesitter_segments_count_characters()
{
  HighlightScopes hl;
  for (auto &[scope, color] : Config::ThemeColors("light")) hl.Register(scope, {.color = color});
  TreeSitter ts(TreeSitter::Language::CPP);
  Buffer buf;
  buf.Insert({0, 0}, "int \xC3\xA9 = 1; return 2;\n\xC3\xA9 = 3;\n");
  ts.Reparse(hl, buf);
  auto lines = ts.GetSegments();
  assert(lines.size() >= 2);
  for (int l = 0; l < 2; l++) {
    assert(!lines[l].segments.empty());
    int last = 0;
    for (const TextSeg &seg : lines[l].segments) {
      if (seg.range.from.line != l) continue;
      assert(seg.range.from.column >= last && seg.range.to.column >= seg.range.from.column);
      if (seg.range.to.line == l) last = seg.range.to.column;
    }
    assert(last == buf.LineLength(l)); // in bytes it would be one more
  }
  // The keyword `return` is characters 11-17 (bytes 12-18).
  bool found = false;
  for (const TextSeg &seg : lines[0].segments) found |= seg.range.from.column == 11 && seg.range.to.column == 17;
  assert(found);
}
REGISTER_TEST(test_treesitter_segments_count_characters);

void test_html_highlighting()
{
  HighlightScopes hl;
  hl.Register("editor.scope.tag", {0xFF7777FF});
  hl.Register("editor.scope.attribute", {0x77FFFFFF});
  hl.Register("editor.scope.string", {0xFFFF77FF});
  hl.Register("editor.scope.comment", {0x888888FF});

  TreeSitter ts(TreeSitter::Language::HTML);

  Buffer buf;
  buf.Insert({0, 0}, "<!DOCTYPE html>\n<html>\n<head>\n  <title>Test</title>\n</head>\n<body>\n  <div id=\"app\" class=\"main\">\n    <!-- greeting -->\n    <h1>Hello World</h1>\n  </div>\n</body>\n</html>\n");

  ts.Reparse(hl, buf);
  assert(ts.tree != nullptr);

  auto segments = ts.GetSegments();
  assert(!segments.empty());

  bool found_tag_color = false;
  bool found_attribute_color = false;
  for (const auto &line : segments) {
    for (const auto &seg : line.segments) {
      if (seg.color == 0xFF7777FF) found_tag_color = true;
      if (seg.color == 0x77FFFFFF) found_attribute_color = true;
    }
  }

  assert(found_tag_color);
  assert(found_attribute_color);
}
REGISTER_TEST(test_html_highlighting);

void test_python_highlighting()
{
  HighlightScopes hl;
  hl.Register("editor.scope.keyword", {0xFF7777FF});
  hl.Register("editor.scope.function", {0x77FFFFFF});
  hl.Register("editor.scope.string", {0xFFFF77FF});
  hl.Register("editor.scope.comment", {0x888888FF});

  TreeSitter ts(TreeSitter::Language::PYTHON);

  Buffer buf;
  buf.Insert({0, 0}, "def calculate_sum(a, b):\n    # compute sum\n    return a + b\n");

  ts.Reparse(hl, buf);
  assert(ts.tree != nullptr);

  auto segments = ts.GetSegments();
  assert(!segments.empty());

  bool found_keyword = false;
  bool found_function = false;
  bool found_comment = false;
  for (const auto &line : segments) {
    for (const auto &seg : line.segments) {
      if (seg.color == 0xFF7777FF) found_keyword = true;
      if (seg.color == 0x77FFFFFF) found_function = true;
      if (seg.color == 0x888888FF) found_comment = true;
    }
  }

  assert(found_keyword);
  assert(found_function);
  assert(found_comment);
}
REGISTER_TEST(test_python_highlighting);

void test_php_highlighting()
{
  HighlightScopes hl;
  hl.Register("editor.scope.keyword", {0xFF7777FF});
  hl.Register("editor.scope.function", {0x77FFFFFF});
  hl.Register("editor.scope.string", {0xFFFF77FF});
  hl.Register("editor.scope.comment", {0x888888FF});
  hl.Register("editor.scope.tag", {0xFFAAAAFF});

  TreeSitter ts(TreeSitter::Language::PHP);

  Buffer buf;
  buf.Insert({0, 0}, "<?php\n// User service\nfunction getUser($id) {\n    return \"User \" . $id;\n}\n");

  ts.Reparse(hl, buf);
  assert(ts.tree != nullptr);

  auto segments = ts.GetSegments();
  assert(!segments.empty());

  bool found_keyword = false;
  bool found_function = false;
  bool found_comment = false;
  bool found_tag = false;
  for (const auto &line : segments) {
    for (const auto &seg : line.segments) {
      if (seg.color == 0xFF7777FF) found_keyword = true;
      if (seg.color == 0x77FFFFFF) found_function = true;
      if (seg.color == 0x888888FF) found_comment = true;
      if (seg.color == 0xFFAAAAFF) found_tag = true;
    }
  }

  assert(found_keyword);
  assert(found_function);
  assert(found_comment);
  assert(found_tag);
}
REGISTER_TEST(test_php_highlighting);

void test_sql_highlighting()
{
  HighlightScopes hl;
  hl.Register("editor.scope.keyword", {0xFF7777FF});
  hl.Register("editor.scope.string", {0xFFFF77FF});
  hl.Register("editor.scope.comment", {0x888888FF});

  TreeSitter ts(TreeSitter::Language::SQL);

  Buffer buf;
  buf.Insert({0, 0}, "-- Get active users\nSELECT id, name FROM users WHERE status = 'active';\n");

  ts.Reparse(hl, buf);
  assert(ts.tree != nullptr);

  auto segments = ts.GetSegments();
  assert(!segments.empty());

  bool found_keyword = false;
  bool found_string = false;
  bool found_comment = false;
  for (const auto &line : segments) {
    for (const auto &seg : line.segments) {
      if (seg.color == 0xFF7777FF) found_keyword = true;
      if (seg.color == 0xFFFF77FF) found_string = true;
      if (seg.color == 0x888888FF) found_comment = true;
    }
  }

  assert(found_keyword);
  assert(found_string);
  assert(found_comment);
}
REGISTER_TEST(test_sql_highlighting);

// Color of the segment covering (line, column); 0 if nothing paints it.
static Rgba HighlightColorAt(const std::vector<TextLine> &lines, int line, int column)
{
  if (line < 0 || line >= (int)lines.size()) return 0;
  for (const auto &seg : lines[line].segments) {
    if (seg.range.from.column <= column && column < seg.range.to.column) return seg.color;
  }
  return 0;
}

void test_json_highlighting()
{
  HighlightScopes hl;
  hl.Register("editor.scope.attribute", {0x11111111});
  hl.Register("editor.scope.string", {0x22222222});
  hl.Register("editor.scope.constant", {0x33333333});
  hl.Register("editor.scope.keyword", {0x44444444});
  hl.Register("editor.scope.comment", {0x55555555});
  hl.Register("editor.scope.punctuation.bracket", {0x66666666});

  TreeSitter ts(TreeSitter::Language::JSON);

  Buffer buf;
  buf.Insert({0, 0}, "{\n  \"name\": \"redactor\",\n  \"n\": 42,\n  \"ok\": true // note\n}\n");

  ts.Reparse(hl, buf);
  assert(ts.tree != nullptr);
  const auto &lines = ts.GetSegments();

  assert(HighlightColorAt(lines, 0, 0) == 0x66666666); // {
  assert(HighlightColorAt(lines, 1, 3) == 0x11111111); // key "name"
  assert(HighlightColorAt(lines, 1, 12) == 0x22222222); // value "redactor"
  assert(HighlightColorAt(lines, 2, 8) == 0x33333333); // 42
  assert(HighlightColorAt(lines, 3, 9) == 0x44444444); // true
  assert(HighlightColorAt(lines, 3, 17) == 0x55555555); // // note
}
REGISTER_TEST(test_json_highlighting);

void test_css_highlighting()
{
  HighlightScopes hl;
  hl.Register("editor.scope.tag", {0x11111111});
  hl.Register("editor.scope.function", {0x22222222});
  hl.Register("editor.scope.keyword", {0x33333333});
  hl.Register("editor.scope.attribute", {0x44444444});
  hl.Register("editor.scope.constant", {0x55555555});
  hl.Register("editor.scope.string", {0x66666666});
  hl.Register("editor.scope.type", {0x77777777});
  hl.Register("editor.scope.comment", {0x88888888});
  hl.Register("editor.scope.punctuation.bracket", {0x99999999});

  TreeSitter ts(TreeSitter::Language::CSS);

  Buffer buf;
  buf.Insert({0, 0}, "/* card */\na.link:hover {\n  color: #fff;\n  margin: 10px;\n  content: \"x\";\n}\n");

  ts.Reparse(hl, buf);
  assert(ts.tree != nullptr);
  const auto &lines = ts.GetSegments();

  assert(HighlightColorAt(lines, 0, 4) == 0x88888888);  // comment
  assert(HighlightColorAt(lines, 1, 0) == 0x11111111);  // a (tag)
  assert(HighlightColorAt(lines, 1, 3) == 0x22222222);  // link (class)
  assert(HighlightColorAt(lines, 1, 8) == 0x33333333);  // hover (pseudo-class)
  assert(HighlightColorAt(lines, 1, 13) == 0x99999999); // {
  assert(HighlightColorAt(lines, 2, 3) == 0x44444444);  // color (property)
  assert(HighlightColorAt(lines, 2, 10) == 0x55555555); // #fff
  assert(HighlightColorAt(lines, 3, 10) == 0x55555555); // 10
  assert(HighlightColorAt(lines, 3, 12) == 0x77777777); // px
  assert(HighlightColorAt(lines, 4, 12) == 0x66666666); // "x"
}
REGISTER_TEST(test_css_highlighting);

void test_scss_highlighting()
{
  HighlightScopes hl;
  hl.Register("editor.scope.tag", {0x11111111});
  hl.Register("editor.scope.function", {0x22222222});
  hl.Register("editor.scope.keyword", {0x33333333});
  hl.Register("editor.scope.attribute", {0x44444444});
  hl.Register("editor.scope.constant", {0x55555555});
  hl.Register("editor.scope.type", {0x77777777});
  hl.Register("editor.scope.comment", {0x88888888});
  hl.Register("editor.scope.variable", {0x99999999});
  hl.Register("editor.scope.punctuation.special", {0xAAAAAAAA});

  TreeSitter ts(TreeSitter::Language::SCSS);

  Buffer buf;
  buf.Insert({0, 0}, "// vars\n$primary: #333;\n@mixin box($n) { width: $n; }\n.card {\n  @include box(10px);\n  &:hover { color: $primary; }\n  #{$sel} { margin: 2px; }\n  %ph { color: red; }\n}\n");

  ts.Reparse(hl, buf);
  assert(ts.tree != nullptr);
  const auto &lines = ts.GetSegments();

  assert(HighlightColorAt(lines, 0, 3) == 0x88888888);  // // comment
  assert(HighlightColorAt(lines, 1, 1) == 0x99999999);  // $primary (declaration)
  assert(HighlightColorAt(lines, 1, 11) == 0x55555555); // #333
  assert(HighlightColorAt(lines, 2, 1) == 0x33333333);  // @mixin
  assert(HighlightColorAt(lines, 2, 8) == 0x22222222);  // box (mixin name)
  assert(HighlightColorAt(lines, 2, 11) == 0x99999999); // $n (parameter)
  assert(HighlightColorAt(lines, 3, 2) == 0x22222222);  // card (class)
  assert(HighlightColorAt(lines, 4, 3) == 0x33333333);  // @include
  assert(HighlightColorAt(lines, 4, 12) == 0x22222222); // box (included mixin)
  assert(HighlightColorAt(lines, 4, 15) == 0x55555555); // 10
  assert(HighlightColorAt(lines, 4, 17) == 0x77777777); // px
  assert(HighlightColorAt(lines, 5, 2) == 0x11111111);  // &
  assert(HighlightColorAt(lines, 5, 6) == 0x33333333);  // hover (pseudo-class)
  assert(HighlightColorAt(lines, 5, 22) == 0x99999999); // $primary (use)
  assert(HighlightColorAt(lines, 6, 2) == 0xAAAAAAAA);  // #{
  assert(HighlightColorAt(lines, 6, 4) == 0x99999999);  // $sel
  assert(HighlightColorAt(lines, 7, 3) == 0x22222222);  // %ph (placeholder)
  assert(HighlightColorAt(lines, 7, 8) == 0x44444444);  // color (property)
}
REGISTER_TEST(test_scss_highlighting);

void test_toml_highlighting()
{
  HighlightScopes hl;
  hl.Register("editor.scope.attribute", {0x11111111});
  hl.Register("editor.scope.string", {0x22222222});
  hl.Register("editor.scope.constant", {0x33333333});
  hl.Register("editor.scope.keyword", {0x44444444});
  hl.Register("editor.scope.comment", {0x55555555});
  hl.Register("editor.scope.type", {0x66666666});

  TreeSitter ts(TreeSitter::Language::TOML);

  Buffer buf;
  buf.Insert({0, 0}, "# settings\ntitle = \"redactor\"\n[server.http]\nport = 8080\nenabled = true\n");

  ts.Reparse(hl, buf);
  assert(ts.tree != nullptr);
  const auto &lines = ts.GetSegments();

  assert(HighlightColorAt(lines, 0, 2) == 0x55555555); // # settings
  assert(HighlightColorAt(lines, 1, 1) == 0x11111111); // key title
  assert(HighlightColorAt(lines, 1, 10) == 0x22222222); // "redactor"
  assert(HighlightColorAt(lines, 2, 2) == 0x66666666); // table header server
  assert(HighlightColorAt(lines, 3, 8) == 0x33333333); // 8080
  assert(HighlightColorAt(lines, 4, 11) == 0x44444444); // true
}
REGISTER_TEST(test_toml_highlighting);

void test_astro_highlighting()
{
  HighlightScopes hl;
  hl.Register("editor.scope.tag", {0x11111111});
  hl.Register("editor.scope.attribute", {0x22222222});
  hl.Register("editor.scope.string", {0x33333333});
  hl.Register("editor.scope.punctuation.special", {0x44444444});
  hl.Register("editor.scope.punctuation.bracket", {0x55555555});
  hl.Register("editor.scope.keyword", {0x66666666});
  hl.Register("editor.scope.function", {0x77777777});
  hl.Register("editor.scope.constant", {0x88888888});
  hl.Register("editor.scope.variable", {0x99999999});

  TreeSitter ts(TreeSitter::Language::ASTRO);

  Buffer buf;
  buf.Insert({0, 0}, "---\nconst title = \"x\";\n---\n<div class=\"a\">{title}</div>\n<script>\n  const n = \"y\";\n</script>\n<style>\n  .box { color: #fff; }\n</style>\n<style lang=\"scss\">\n  .a { width: $v; }\n</style>\n<style lang=scss>\n  .a { width: $v; }\n</style>\n<style>\n  .a { width: $v; }\n</style>\n<style media=\"scss\">\n  .a { width: $v; }\n</style>\n<style lang=\"stylus\">\n  .box { color: #fff; }\n</style>\n");

  ts.Reparse(hl, buf);
  assert(ts.tree != nullptr);
  const auto &lines = ts.GetSegments();

  assert(HighlightColorAt(lines, 0, 0) == 0x44444444);  // --- fence
  assert(HighlightColorAt(lines, 3, 0) == 0x55555555);  // <
  assert(HighlightColorAt(lines, 3, 2) == 0x11111111);  // div
  assert(HighlightColorAt(lines, 3, 6) == 0x22222222);  // class
  assert(HighlightColorAt(lines, 3, 12) == 0x33333333); // a
  assert(HighlightColorAt(lines, 3, 15) == 0x44444444); // {

  // The frontmatter and <script> are highlighted as TypeScript
  assert(HighlightColorAt(lines, 1, 0) == 0x66666666);  // const
  assert(HighlightColorAt(lines, 1, 15) == 0x33333333); // "x"
  assert(HighlightColorAt(lines, 5, 13) == 0x33333333); // "y" inside <script>

  // <style> is highlighted as CSS
  assert(HighlightColorAt(lines, 8, 4) == 0x77777777);  // box (class name)
  assert(HighlightColorAt(lines, 8, 17) == 0x88888888); // #fff

  // lang="scss" (quoted or not) switches the <style> to SCSS; a plain <style> stays CSS
  assert(HighlightColorAt(lines, 11, 14) == 0x99999999); // $v in <style lang="scss">
  assert(HighlightColorAt(lines, 14, 14) == 0x99999999); // $v in <style lang=scss>
  assert(HighlightColorAt(lines, 17, 14) != 0x99999999); // $v in a plain <style>

  // #eq? @_attribute "lang": another attribute's value is not a language name...
  assert(HighlightColorAt(lines, 20, 14) != 0x99999999); // $v in <style media="scss">
  // ...and a language that isn't in the table leaves the CSS default
  assert(HighlightColorAt(lines, 23, 4) == 0x77777777);  // box in <style lang="stylus">

  // Nothing outside the injected ranges picks up TypeScript colors
  assert(HighlightColorAt(lines, 3, 8) != 0x66666666);
}
REGISTER_TEST(test_astro_highlighting);

// Injections come from extensions/treesitter/<language>/injections.scm, and an inner
// parser is only created once a document actually embeds that language.
void test_injections_are_data_driven_and_lazy()
{
  HighlightScopes hl;
  hl.Register("editor.scope.keyword", {0x66666666});
  hl.Register("editor.scope.string", {0x33333333});

  {
    TreeSitter ts(TreeSitter::Language::ASTRO);
    assert(ts.injection_query != nullptr);

    Buffer buf;
    buf.Insert({0, 0}, "<p>no embedded code</p>\n");
    ts.Reparse(hl, buf);
    assert(ts.injected.empty());
  }

  {
    TreeSitter ts(TreeSitter::Language::ASTRO);
    Buffer buf;
    buf.Insert({0, 0}, "---\nconst a = 1;\n---\n<p/>\n");
    ts.Reparse(hl, buf);
    assert(ts.injected.size() == 1);
    assert(ts.injected.count(TreeSitter::Language::JSTS) == 1);
  }

  // Languages without an injections.scm have no injection query at all
  {
    TreeSitter ts(TreeSitter::Language::CSS);
    assert(ts.injection_query == nullptr);
  }
}
REGISTER_TEST(test_injections_are_data_driven_and_lazy);

// Editing inside an injected range re-highlights it through the incremental path.
void test_injection_survives_edits()
{
  HighlightScopes hl;
  hl.Register("editor.scope.string", {0x33333333});

  TreeSitter ts(TreeSitter::Language::ASTRO);

  Buffer buf;
  buf.Insert({0, 0}, "---\nconst a = 1;\n---\n<p/>\n");
  ts.Reparse(hl, buf);
  assert(HighlightColorAt(ts.GetSegments(), 1, 12) != 0x33333333);

  // Turn `1` into "x": insert a quote on each side
  BufferCurs from = {1, 10};
  BufferCurs to = buf.Insert(from, "\"x\" + ");
  TextEdit edit = {
    .kind = TextEdit::Kind::INSERT,
    .range = {from, to},
    .value = "\"x\" + "
  };
  ts.Edit(hl, buf, edit);

  assert(HighlightColorAt(ts.GetSegments(), 1, 11) == 0x33333333); // the x in "x"
}
REGISTER_TEST(test_injection_survives_edits);

// Highlight queries put a general pattern first and specific ones after it, and
// filter some with predicates: the later pattern wins where captures overlap, and
// a pattern whose #match? fails paints nothing.
void test_highlight_pattern_order_and_predicates()
{
  HighlightScopes hl;
  hl.Register("editor.scope.variable", {0x11111111});
  hl.Register("editor.scope.function", {0x22222222});
  hl.Register("editor.scope.constant", {0x33333333});

  TreeSitter ts(TreeSitter::Language::PYTHON);
  Buffer buf;
  buf.Insert({0, 0}, "def greet(name):\n    MAX = name\n");
  ts.Reparse(hl, buf);
  const auto &lines = ts.GetSegments();

  // (function_definition name: (identifier) @function) comes after (identifier)
  // @variable, though its match starts earlier (at `def`)
  assert(HighlightColorAt(lines, 0, 4) == 0x22222222);  // greet
  // ((identifier) @constant (#match? @constant "^[A-Z][A-Z_0-9]*$")) only for MAX
  assert(HighlightColorAt(lines, 0, 10) == 0x11111111); // name
  assert(HighlightColorAt(lines, 1, 4) == 0x33333333);  // MAX
  assert(HighlightColorAt(lines, 1, 10) == 0x11111111); // name
}
REGISTER_TEST(test_highlight_pattern_order_and_predicates);

// Calls visit on every node of tree, depth first.
static void _ForEachNode(TSTree *tree, const std::function<void(TSNode)> &visit)
{
  TSTreeCursor cursor = ts_tree_cursor_new(ts_tree_root_node(tree));
  for (;;) {
    visit(ts_tree_cursor_current_node(&cursor));
    if (ts_tree_cursor_goto_first_child(&cursor)) continue;
    while (!ts_tree_cursor_goto_next_sibling(&cursor)) {
      if (!ts_tree_cursor_goto_parent(&cursor)) {
        ts_tree_cursor_delete(&cursor);
        return;
      }
    }
  }
}

// The row and byte column of a byte offset in text.
static TSPoint _PointAt(const std::string &text, uint32_t byte)
{
  TSPoint point = {0, 0};
  for (uint32_t i = 0; i < byte && i < text.size(); i++) {
    if (text[i] == '\n') {
      point.row++;
      point.column = 0;
    } else {
      point.column++;
    }
  }
  return point;
}

static bool _SamePoint(TSPoint a, TSPoint b) { return a.row == b.row && a.column == b.column; }

// TSPoint columns are bytes, not characters (#153). After ts_tree_edit, the old
// tree's points must agree with its bytes in the new text: that's the tree
// ts_tree_get_changed_ranges compares. The tree the incremental parse gives
// must be the one a fresh parse gives.
void test_treesitter_edit_points_are_bytes()
{
  HighlightScopes hl;
  hl.Register("editor.scope.variable", {0x11111111});

  // Lines 0 and 1 have different numbers of multi-byte characters, so a
  // character-column error on one doesn't cancel the other's.
  const char *start = "/* čšž */ int a = 1; int b = 2;\n/* ďť */ int c = 3; int d = 4;\nint e = 5;\n";
  auto check = [&](TextEdit::Kind kind, BufferRange range, std::string text) {
    TreeSitter ts(TreeSitter::Language::CPP);
    Buffer buf;
    buf.Insert({0, 0}, start);
    ts.Reparse(hl, buf);

    if (kind == TextEdit::Kind::INSERT) {
      range.to = buf.Insert(range.from, text);
    } else {
      text = buf.GetRange(range);
      buf.Remove(range);
    }
    TextEdit edit = {kind, range, text};
    std::string new_text = buf.GetRange(buf.GetWholeRange());

    TSTree *edited = ts_tree_copy(ts.tree);
    TSInputEdit input = TreeSitter::InputEdit(buf, edit);
    ts_tree_edit(edited, &input);
    _ForEachNode(edited, [&](TSNode node) {
      assert(_SamePoint(ts_node_start_point(node), _PointAt(new_text, ts_node_start_byte(node))));
      assert(_SamePoint(ts_node_end_point(node), _PointAt(new_text, ts_node_end_byte(node))));
    });
    ts_tree_delete(edited);

    ts.Edit(hl, buf, edit);
    TreeSitter fresh(TreeSitter::Language::CPP);
    fresh.Reparse(hl, buf);
    std::vector<std::tuple<TSSymbol, uint32_t, uint32_t, uint32_t, uint32_t>> got, want;
    auto collect = [](auto &out) {
      return [&out](TSNode n) {
        out.emplace_back(ts_node_symbol(n), ts_node_start_byte(n), ts_node_end_byte(n),
                         ts_node_start_point(n).column, ts_node_end_point(n).column);
      };
    };
    _ForEachNode(ts.tree, collect(got));
    _ForEachNode(fresh.tree, collect(want));
    assert(got == want);
  };

  // Insert on the line after "čšž": "a" becomes "abc".
  check(TextEdit::Kind::INSERT, {{0, 15}, {}}, "bc");
  // Insert lines ending in multi-byte text, before " int b = 2;".
  check(TextEdit::Kind::INSERT, {{0, 20}, {}}, " /* ľ */\n/* é */");
  // Remove within the line, after "čšž": "int a = 1; " goes.
  check(TextEdit::Kind::REMOVE, {{0, 10}, {0, 21}}, "");
  // Remove across lines, ending after "ďť", before " int c = 3;". The old end
  // point is on a line that no longer exists once the text is gone.
  check(TextEdit::Kind::REMOVE, {{0, 21}, {1, 8}}, "");
}
REGISTER_TEST(test_treesitter_edit_points_are_bytes);

// Edits a multi-line buffer one step at a time and checks that the incremental tree and
// highlighting match a fresh parse after every step. The file has no trailing newline, so
// tree-sitter's reads run off the end of the last line.
void test_treesitter_incremental_matches_fresh_parse()
{
  HighlightScopes hl;
  hl.Register("editor.scope.keyword", {0xFF0000FF});
  hl.Register("editor.scope.type", {0x00FF00FF});
  hl.Register("editor.scope.function", {0x0000FFFF});

  Buffer buf;
  buf.Insert({0, 0}, "#include <vector>\nint main() {\n    return 0;\n}\nint last = 1;");
  TreeSitter ts(TreeSitter::Language::CPP);
  ts.Reparse(hl, buf);

  auto verify = [&]() {
    TreeSitter fresh(TreeSitter::Language::CPP);
    fresh.Reparse(hl, buf);
    std::vector<std::tuple<TSSymbol, uint32_t, uint32_t>> got, want;
    auto collect = [](auto &out) {
      return [&out](TSNode n) {
        out.emplace_back(ts_node_symbol(n), ts_node_start_byte(n), ts_node_end_byte(n));
      };
    };
    _ForEachNode(ts.tree, collect(got));
    _ForEachNode(fresh.tree, collect(want));
    assert(got == want);

    const auto &lines = ts.GetSegments();
    const auto &fresh_lines = fresh.GetSegments();
    assert(lines.size() == fresh_lines.size());
    assert(lines.size() == buf.lines.size());
    for (size_t l = 0; l < lines.size(); l++) {
      assert(lines[l].segments.size() == fresh_lines[l].segments.size());
      for (size_t s = 0; s < lines[l].segments.size(); s++) {
        const TextSeg &a = lines[l].segments[s];
        const TextSeg &b = fresh_lines[l].segments[s];
        assert(a.range.from == b.range.from && a.range.to == b.range.to && a.color == b.color);
      }
    }
  };

  auto insert = [&](BufferCurs at, std::string text) {
    BufferCurs to = buf.Insert(at, text);
    ts.Edit(hl, buf, TextEdit{.kind = TextEdit::Kind::INSERT, .range = {at, to}, .value = text});
    verify();
  };
  auto remove = [&](BufferRange range) {
    std::string text = buf.GetRange(range);
    buf.Remove(range);
    ts.Edit(hl, buf, TextEdit{.kind = TextEdit::Kind::REMOVE, .range = range, .value = text});
    verify();
  };

  // Insert across lines at the very end, where the last line has no newline after it.
  insert({4, 13}, "\n    int y = 3;");
  // Insert at the start of the last line.
  insert({4, 0}, "void f() {}\n");
  // Insert a new last line that ends in a newline, so the file now ends with one.
  int last = (int)buf.lines.size() - 1;
  insert({last, (int)buf.lines[last].length}, "\n");
  // Remove across lines, from inside the function to inside the last line.
  remove({{1, 4}, {3, 1}});
  // Remove the newline that ends the file, so the last line has none after it again.
  last = (int)buf.lines.size() - 1;
  remove({{last - 1, (int)buf.lines[last - 1].length}, {last, 0}});
  // Remove the final character of the file.
  last = (int)buf.lines.size() - 1;
  remove({{last, (int)buf.lines[last].length - 1}, {last, (int)buf.lines[last].length}});
}
REGISTER_TEST(test_treesitter_incremental_matches_fresh_parse);

#include "Ext/UmkaExtension.hpp"

void test_umka_extension()
{
  HighlightScopes hl;
  hl.Register("editor.scope.keyword", {0xFF7777FF});
  hl.Register("editor.scope.type", {0x77FF77FF});
  hl.Register("editor.scope.function", {0x77FFFFFF});
  hl.Register("editor.scope.string", {0xFFFF77FF});
  hl.Register("editor.scope.number", {0xFFAAAAFF});
  hl.Register("editor.scope.comment", {0x888888FF});
  hl.Register("editor.scope.operator", {0xFF8800FF});

  UmkaExtension ext;
  Buffer buf;
  buf.Insert({0, 0},
    "import \"std.um\"\n\n"
    "// Compute factorial in Umka\n"
    "fn fact(n: int): int {\n"
    "    /* base case */\n"
    "    if n <= 1 { return 1 }\n"
    "    return n * fact(n - 1)\n"
    "}\n\n"
    "fn main() {\n"
    "    msg := `Result:`\n"
    "    printf(\"%s %d\\n\", msg, fact(5))\n"
    "}\n");

  DocumentInfo doc{
    .buffer = buf,
    .cursor = {0, 0},
    .filename = "main.um",
    .file_extension = ".um",
    .hl = hl
  };

  auto state = ext.CreateState(doc);
  assert(state);

  ext.OnBufferOpen(*state, doc);
  const auto &lines = ext.GetHighlights(*state, doc);
  assert(lines.size() == buf.lines.size());

  bool found_kw = false, found_type = false, found_fn = false, found_str = false, found_comment = false, found_op = false;
  for (const auto &line : lines) {
    for (const auto &seg : line.segments) {
      if (seg.color == 0xFF7777FF) found_kw = true;
      if (seg.color == 0x77FF77FF) found_type = true;
      if (seg.color == 0x77FFFFFF) found_fn = true;
      if (seg.color == 0xFFFF77FF) found_str = true;
      if (seg.color == 0x888888FF) found_comment = true;
      if (seg.color == 0xFF8800FF) found_op = true;
    }
  }

  assert(found_kw);
  assert(found_type);
  assert(found_fn);
  assert(found_str);
  assert(found_comment);
  assert(found_op);

  // Test completions
  auto completions = ext.GetCompletions(*state, doc);
  assert(!completions.empty());
  assert(std::find(completions.begin(), completions.end(), "fn") != completions.end());
  assert(std::find(completions.begin(), completions.end(), "int") != completions.end());
  assert(std::find(completions.begin(), completions.end(), "printf") != completions.end());
}
REGISTER_TEST(test_umka_extension);

void test_collapsible_sections()
{
  // Brace-based fold detection (C++/JS style)
  {
    Buffer buf;
    buf.Insert({}, "void foo() {\n  int x = 1;\n  int y = 2;\n}\n");
    auto folds = DetectFoldRanges(buf);
    bool found = false;
    for (const auto &fr : folds) {
      if (fr.start_line == 0 && fr.end_line == 3) { found = true; break; }
    }
    assert(found && "brace fold from line 0 to 3");
  }

  // Markdown heading fold
  {
    Buffer buf;
    buf.Insert({}, "# Section 1\n\nSome text here.\nMore text.\n\n## Subsection\n\nSub content.\n\n# Section 2\n\nAnother section.\n");
    auto folds = DetectFoldRanges(buf);

    // Section 1 should fold from line 0 to before "# Section 2"
    bool found_h1 = false;
    for (const auto &fr : folds) {
      if (fr.start_line == 0 && fr.end_line >= 7) { found_h1 = true; break; }
    }
    assert(found_h1 && "h1 fold from line 0");

    // Section 2 should fold from its heading to end
    bool found_h1_2 = false;
    for (const auto &fr : folds) {
      if (fr.start_line == 9) { found_h1_2 = true; break; }
    }
    assert(found_h1_2 && "second h1 fold at line 9");
  }

  // IsLineFolded logic: lines inside a folded range should be hidden
  {
    FoldRange fr { 2, 6 };
    std::vector<FoldRange> ranges = { fr };
    std::set<I32> folded = { 2 };

    auto is_hidden = [&](I32 line) -> bool {
      for (const auto &r : ranges) {
        if (folded.count(r.start_line) && line > r.start_line && line <= r.end_line)
          return true;
      }
      return false;
    };

    assert(!is_hidden(2));  // start line always visible
    assert(is_hidden(3));
    assert(is_hidden(6));
    assert(!is_hidden(7));
    assert(!is_hidden(1));
  }
}
REGISTER_TEST(test_collapsible_sections);

void test_md_table_embed()
{
  // Basic GFM pipe table
  {
    const char *md =
      "| Name   | Age |\n"
      "|--------|-----|\n"
      "| Alice  | 30  |\n"
      "| Bob    | 25  |\n";

    Buffer buf;
    buf.Insert({}, md);
    auto tables = ParseMdTables(buf);
    assert(tables.size() == 1);
    const auto &t = tables[0];
    assert(t.start_line == 0);
    assert(t.end_line == 3);
    assert(t.table.rows == 3); // header + 2 data rows
    assert(t.table.cols == 2);
    assert(t.table.Get(0, 0) == "Name");
    assert(t.table.Get(1, 0) == "Age");
    assert(t.table.Get(0, 1) == "Alice");
    assert(t.table.Get(1, 1) == "30");
    assert(t.table.Get(0, 2) == "Bob");
    assert(t.table.Get(1, 2) == "25");
  }

  // Table embedded in surrounding text
  {
    const char *md =
      "Some intro text\n"
      "\n"
      "| Col1 | Col2 | Col3 |\n"
      "|------|------|------|\n"
      "| A    | B    | C    |\n"
      "\n"
      "Some trailing text\n";

    Buffer buf;
    buf.Insert({}, md);
    auto tables = ParseMdTables(buf);
    assert(tables.size() == 1);
    const auto &t = tables[0];
    assert(t.start_line == 2);
    assert(t.end_line == 4);
    assert(t.table.rows == 2); // header + 1 data row
    assert(t.table.cols == 3);
    assert(t.table.Get(0, 0) == "Col1");
    assert(t.table.Get(2, 1) == "C");
  }

  // Multiple tables in one document
  {
    const char *md =
      "| A | B |\n"
      "|---|---|\n"
      "| 1 | 2 |\n"
      "\n"
      "| X | Y | Z |\n"
      "|---|---|---|\n"
      "| 7 | 8 | 9 |\n";

    Buffer buf;
    buf.Insert({}, md);
    auto tables = ParseMdTables(buf);
    assert(tables.size() == 2);
    assert(tables[0].table.cols == 2);
    assert(tables[1].table.cols == 3);
    assert(tables[1].table.Get(2, 1) == "9");
  }

  // No table (header without separator) should produce no blocks
  {
    const char *md =
      "| A | B |\n"
      "| C | D |\n";

    Buffer buf;
    buf.Insert({}, md);
    auto tables = ParseMdTables(buf);
    assert(tables.empty());
  }

  // Table with no data rows
  {
    const char *md =
      "| X | Y |\n"
      "|---|---|\n";

    Buffer buf;
    buf.Insert({}, md);
    auto tables = ParseMdTables(buf);
    assert(tables.size() == 1);
    assert(tables[0].table.rows == 1); // header only
    assert(tables[0].start_line == 0);
    assert(tables[0].end_line == 1);
  }
}
REGISTER_TEST(test_md_table_embed);

void test_rich_markdown()
{
  // Verify ByteOffsetToCursor roundtrip
  {
    Buffer buf;
    buf.Insert({}, "# Hello\n\nSome *italic* and **bold** text.\n\n> Blockquote line\n\n---\n");

    // Test roundtrip for a few known positions
    // Line 0 "# Hello" — byte 0 should map to {0, 0}
    BufferCurs c0 = buf.ByteOffsetToCursor(0);
    assert(c0.line == 0 && c0.column == 0);

    // "# Hello\n" = 8 bytes → byte 8 starts line 1 (empty)
    BufferCurs c1 = buf.ByteOffsetToCursor(8);
    assert(c1.line == 1);

    // Verify CursorToByteOffset is the inverse of ByteOffsetToCursor for a range
    for (int i = 0; i < (int)buf.GetWholeRange().to.line; i++) {
      BufferCurs curs = {i, 0};
      U64 byte_off = buf.CursorToByteOffset(curs);
      BufferCurs roundtrip = buf.ByteOffsetToCursor(byte_off);
      assert(roundtrip.line == i);
      assert(roundtrip.column == 0);
    }
  }
}
REGISTER_TEST(test_rich_markdown);

#include "Ext/ExtensionAPI.hpp"
#include "Ext/ExtensionRegistry.hpp"
#include "Ext/TreeSitterExtension.hpp"

void test_extension_registry()
{
  ExtensionRegistry registry;

  auto cpp_ext = Box<TreeSitterExtension>::Make(TreeSitter::Language::CPP);
  auto *raw_cpp = cpp_ext.get();
  registry.Register({".cpp", ".c", ".h", ".hpp"}, std::move(cpp_ext));

  auto jsts_ext = Box<TreeSitterExtension>::Make(TreeSitter::Language::JSTS);
  auto *raw_jsts = jsts_ext.get();
  registry.Register({".ts", ".js"}, std::move(jsts_ext));

  auto py_ext = Box<TreeSitterExtension>::Make(TreeSitter::Language::PYTHON);
  auto *raw_py = py_ext.get();
  registry.Register({".py", ".pyw", ".pyi"}, std::move(py_ext));

  auto php_ext = Box<TreeSitterExtension>::Make(TreeSitter::Language::PHP);
  auto *raw_php = php_ext.get();
  registry.Register({".php", ".phtml"}, std::move(php_ext));

  auto umka_ext = Box<UmkaExtension>::Make();
  auto *raw_umka = umka_ext.get();
  registry.Register({".um"}, std::move(umka_ext));

  auto fallback = Box<TreeSitterExtension>::Make(TreeSitter::Language::NONE);
  auto *raw_fallback = fallback.get();
  registry.Register({}, std::move(fallback));

  // Verify extension lookup by file extension
  assert(registry.FindByPath("main.cpp") == raw_cpp);
  assert(registry.FindByPath("src/math/vector.hpp") == raw_cpp);
  assert(registry.FindByPath("client/index.ts") == raw_jsts);
  assert(registry.FindByPath("app.js") == raw_jsts);
  assert(registry.FindByPath("script.py") == raw_py);
  assert(registry.FindByPath("types.pyi") == raw_py);
  assert(registry.FindByPath("index.php") == raw_php);
  assert(registry.FindByPath("template.phtml") == raw_php);
  assert(registry.FindByPath("game.um") == raw_umka);

  // An unregistered extension falls back to the one registered for none
  assert(registry.FindByPath("script.rb") == raw_fallback);
  assert(registry.FindByPath("Makefile") == raw_fallback);
  assert(registry.FindByPath("LICENSE") == raw_fallback);
}
REGISTER_TEST(test_extension_registry);

// Every row of the language table has to be usable: a grammar the runtime
// accepts, a query that compiles against it, and file extensions that route to it.
void test_language_table()
{
  HighlightScopes hl;

  ExtensionRegistry registry;
  RegisterTreeSitterExtensions(registry);

  std::set<int> languages_seen;
  std::set<std::string_view> names_seen;
  std::set<std::string_view> extensions_seen;

  const auto &table = TreeSitter::Languages();
  assert(!table.empty());

  for (const TreeSitter::LanguageInfo &info : table) {
    assert(info.grammar != nullptr);
    assert(languages_seen.insert((int)info.language).second); // one row per language
    assert(names_seen.insert(info.name).second);
    assert(TreeSitter::FindLanguage(info.language) == &info);

    uint32_t abi = ts_language_abi_version(info.grammar());
    assert(abi >= TREE_SITTER_MIN_COMPATIBLE_LANGUAGE_VERSION && abi <= TREE_SITTER_LANGUAGE_VERSION);

    // The constructor aborts if the query doesn't compile against the grammar.
    TreeSitter ts(info.language);
    // A language with an injections.scm must get a query out of it (a broken one is
    // only logged at runtime).
    if (info.language == TreeSitter::Language::ASTRO) {
      assert(ts.injection_query != nullptr);
    }
    Buffer buf;
    buf.Insert({0, 0}, "x");
    ts.Reparse(hl, buf);
    assert(ts.tree != nullptr);

    for (std::string_view ext : info.extensions) {
      assert(ext.starts_with('.'));
      assert(extensions_seen.insert(ext).second); // an extension can only belong to one language

      auto *found = dynamic_cast<TreeSitterExtension *>(registry.FindByPath("file" + std::string(ext)));
      assert(found != nullptr);
      assert(found->lang == info.language);
    }
  }

  // No fallback is registered here, so an unknown extension matches nothing.
  assert(registry.FindByPath("file.unknown") == nullptr);
}
REGISTER_TEST(test_language_table);

void test_custom_extension_api()
{
  struct MockExtState : ExtensionState {
    int open_count = 0;
    int edit_count = 0;
    int save_count = 0;
    int close_count = 0;
    std::string last_cmd;
    std::vector<TextLine> lines;
  };

  struct MockExtension : ExtensionAPI {
    auto CreateState(DocumentInfo &doc) -> Box<ExtensionState> override {
      auto s = Box<MockExtState>::Make();
      s->lines.resize(doc.buffer.lines.size());
      return s;
    }

    void OnBufferOpen(ExtensionState &state, DocumentInfo &/*doc*/) override {
      static_cast<MockExtState &>(state).open_count++;
    }

    void OnBufferEdit(ExtensionState &state, DocumentInfo &/*doc*/, const TextEdit &/*edit*/) override {
      static_cast<MockExtState &>(state).edit_count++;
    }

    void OnBufferSave(ExtensionState &state, DocumentInfo &/*doc*/) override {
      static_cast<MockExtState &>(state).save_count++;
    }

    void OnBufferClose(ExtensionState &state, DocumentInfo &/*doc*/) override {
      static_cast<MockExtState &>(state).close_count++;
    }

    auto GetHighlights(ExtensionState &state, DocumentInfo &doc) -> const std::vector<TextLine> & override {
      auto &s = static_cast<MockExtState &>(state);
      s.lines.resize(doc.buffer.lines.size());
      return s.lines;
    }

    auto GetCompletions(ExtensionState &/*state*/, DocumentInfo &/*doc*/) -> std::vector<std::string> override {
      return {"custom_keyword_a", "custom_keyword_b"};
    }

    auto GetDiagnostics(ExtensionState &/*state*/, DocumentInfo &/*doc*/) -> std::vector<LspDiagnostic> override {
      return { LspDiagnostic{ .msg = "custom lint warning", .line_start = 0, .line_end = 0, .severity = 2 } };
    }

    auto Format(ExtensionState &/*state*/, DocumentInfo &/*doc*/) -> std::vector<LspTextEdit> override {
      return { LspTextEdit{ .start_line = 0, .start_col = 0, .end_line = 0, .end_col = 0, .new_text = "// formatted\n" } };
    }

    auto ExecuteCommand(ExtensionState &state, DocumentInfo &/*doc*/, std::string_view cmd) -> bool override {
      static_cast<MockExtState &>(state).last_cmd = cmd;
      return cmd == "run_custom_action";
    }
  };

  Buffer buf;
  buf.Insert({0, 0}, "hello custom extension\n");
  HighlightScopes hl;

  DocumentInfo doc{
    .buffer = buf,
    .cursor = {0, 0},
    .filename = "test.custom",
    .file_extension = ".custom",
    .hl = hl
  };

  MockExtension ext;
  auto state = ext.CreateState(doc);
  assert(state);

  auto &mstate = static_cast<MockExtState &>(*state);

  // 1. Test Lifecycle hooks
  ext.OnBufferOpen(*state, doc);
  assert(mstate.open_count == 1);

  TextEdit edit{ .kind = TextEdit::Kind::INSERT, .range = {{0, 0}, {0, 5}}, .value = "hello" };
  ext.OnBufferEdit(*state, doc, edit);
  assert(mstate.edit_count == 1);

  ext.OnBufferSave(*state, doc);
  assert(mstate.save_count == 1);

  // 2. Test GetHighlights
  const auto &hl_lines = ext.GetHighlights(*state, doc);
  assert(hl_lines.size() == buf.lines.size());

  // 3. Test GetCompletions
  auto completions = ext.GetCompletions(*state, doc);
  assert(completions.size() == 2);
  assert(completions[0] == "custom_keyword_a");

  // 4. Test GetDiagnostics
  auto diags = ext.GetDiagnostics(*state, doc);
  assert(diags.size() == 1);
  assert(diags[0].msg == "custom lint warning");

  // 5. Test Format
  auto format_edits = ext.Format(*state, doc);
  assert(format_edits.size() == 1);
  assert(format_edits[0].new_text == "// formatted\n");

  // 6. Test ExecuteCommand
  bool executed = ext.ExecuteCommand(*state, doc, "run_custom_action");
  assert(executed);
  assert(mstate.last_cmd == "run_custom_action");

  bool invalid_cmd = ext.ExecuteCommand(*state, doc, "unknown_action");
  assert(!invalid_cmd);

  ext.OnBufferClose(*state, doc);
  assert(mstate.close_count == 1);
}
REGISTER_TEST(test_custom_extension_api);

// The color the highlighter gave the text at (line, column).
static Rgba _ColorAt(const TreeSitter &ts, int line, int column)
{
  for (const TextSeg &seg : ts.GetSegments()[line].segments) {
    if (seg.range.from.column <= column && column < seg.range.to.column) return seg.color;
  }
  return 0;
}

void test_treesitter_bash_rust_go()
{
  // Their queries compile against the vendored grammars (a node type the
  // grammar doesn't have would fail the whole query), and keywords and
  // strings get the theme's colors.
  HighlightScopes hl;
  hl.Register("ui.text", {0x111111FF});
  hl.Register("editor.scope.keyword", {0x222222FF});
  hl.Register("editor.scope.string", {0x333333FF});
  struct Case { TreeSitter::Language lang; const char *code; int keyword_col; int string_col; };
  const Case cases[] = {
    {TreeSitter::Language::BASH, "if true; then echo \"hi\"; fi\n", 0, 20},
    {TreeSitter::Language::RUST, "fn main() { let s = \"hi\"; }\n", 0, 21},
    {TreeSitter::Language::GO, "func main() { s := \"hi\" }\n", 0, 20},
  };
  for (const Case &c : cases) {
    TreeSitter ts(c.lang);
    assert(ts.query != nullptr);
    Buffer buf;
    buf.Insert({0, 0}, c.code);
    ts.Reparse(hl, buf);
    assert(_ColorAt(ts, 0, c.keyword_col) == Rgba(0x222222FF));
    assert(_ColorAt(ts, 0, c.string_col) == Rgba(0x333333FF));
  }

  // Fence tags and file names find them.
  assert(TreeSitter::FindLanguageForFence("sh") == TreeSitter::Language::BASH);
  assert(TreeSitter::FindLanguageForFence("shell") == TreeSitter::Language::BASH);
  assert(TreeSitter::FindLanguageForFence("rs") == TreeSitter::Language::RUST);
  assert(TreeSitter::FindLanguageForFence("golang") == TreeSitter::Language::GO);
}

REGISTER_TEST(test_treesitter_bash_rust_go);

void test_treesitter_diff()
{
  // Added and removed lines get their own colors, the hunk header isn't either of them.
  HighlightScopes hl;
  hl.Register("ui.text", {0x111111FF});
  hl.Register("editor.scope.diff.plus", {0x222222FF});
  hl.Register("editor.scope.diff.minus", {0x333333FF});
  hl.Register("editor.scope.diff.delta", {0x444444FF});
  TreeSitter ts(TreeSitter::Language::DIFF);
  assert(ts.query != nullptr);
  Buffer buf;
  buf.Insert({0, 0},
    "diff --git a/f.txt b/f.txt\n"
    "--- a/f.txt\n"
    "+++ b/f.txt\n"
    "@@ -1,2 +1,2 @@\n"
    " keep\n"
    "-old line\n"
    "+new line\n");
  ts.Reparse(hl, buf);
  assert(_ColorAt(ts, 5, 3) == Rgba(0x333333FF));
  assert(_ColorAt(ts, 6, 3) == Rgba(0x222222FF));
  assert(_ColorAt(ts, 4, 2) != Rgba(0x222222FF) && _ColorAt(ts, 4, 2) != Rgba(0x333333FF));

  assert(TreeSitter::FindLanguageForFence("diff") == TreeSitter::Language::DIFF);
  assert(TreeSitter::FindLanguageForFence("patch") == TreeSitter::Language::DIFF);
}

REGISTER_TEST(test_treesitter_diff);

// A segment that runs past a newline (a markdown paragraph, a block comment) is split
// per line; each piece must run forward, or the minimap, which skips empty and
// reversed ranges, draws nothing for it.
void test_multiline_segments_run_forward()
{
  HighlightScopes hl;
  TreeSitter ts(TreeSitter::Language::MARKDOWN);

  Buffer buf;
  buf.Insert({0, 0}, "# Title\n\nplain paragraph text\nsecond line\n");

  ts.Reparse(hl, buf);
  const auto &lines = ts.GetSegments();

  for (const auto &line : lines) {
    for (const auto &seg : line.segments) {
      assert(seg.range.from.line == seg.range.to.line);
      assert(seg.range.from.column <= seg.range.to.column);
    }
  }
  assert(HighlightColorAt(lines, 2, 0) != 0);  // "plain paragraph text"
  assert(HighlightColorAt(lines, 2, 19) != 0);
  assert(HighlightColorAt(lines, 3, 0) != 0);  // "second line"
}
REGISTER_TEST(test_multiline_segments_run_forward);

// Markdown's inline syntax (`code`, *emphasis*, links) is highlighted by injecting the
// markdown-inline grammar into every `inline` node (markdown/injections.scm). An
// inline highlight recolors only its own columns, not the whole line around it.
void test_markdown_inline_highlight_recolors_only_its_span()
{
  HighlightScopes hl;
  hl.Register("ui.text", {0x11111111});
  hl.Register("editor.scope.text.literal", {0x22222222});
  TreeSitter ts(TreeSitter::Language::MARKDOWN);

  Buffer buf;
  buf.Insert({0, 0}, "run `make` now\n");

  ts.Reparse(hl, buf);
  const auto &lines = ts.GetSegments();

  assert(HighlightColorAt(lines, 0, 0) == 0x11111111);  // run
  assert(HighlightColorAt(lines, 0, 6) == 0x22222222);  // make
  assert(HighlightColorAt(lines, 0, 12) == 0x11111111); // now
}
REGISTER_TEST(test_markdown_inline_highlight_recolors_only_its_span);

// Inline highlights survive an incremental edit, cover every line of a paragraph, and
// sit on top of the block-level color (a heading's title) without replacing all of it.
// A capture the theme has no color for leaves the color under it alone.
void test_markdown_inline_highlights_layer_over_blocks()
{
  HighlightScopes hl;
  hl.Register("ui.text", {0x11111111});
  hl.Register("editor.scope.text.literal", {0x22222222});
  hl.Register("editor.scope.text.title", {0x33333333});
  TreeSitter ts(TreeSitter::Language::MARKDOWN);

  Buffer buf;
  buf.Insert({0, 0}, "# Use `make` *now*\n\nfirst line\nsecond `x` line\n");
  ts.Reparse(hl, buf);

  const auto &lines = ts.GetSegments();
  assert(HighlightColorAt(lines, 0, 2) == 0x33333333);  // Use
  assert(HighlightColorAt(lines, 0, 8) == 0x22222222);  // make
  assert(HighlightColorAt(lines, 0, 15) == 0x33333333); // now: no text.emphasis color
  assert(HighlightColorAt(lines, 3, 0) == 0x11111111);  // second
  assert(HighlightColorAt(lines, 3, 8) == 0x22222222);  // x, on a paragraph's 2nd line

  BufferCurs from = {2, 0};
  BufferCurs to = buf.Insert(from, "`y` ");
  ts.Edit(hl, buf, {.kind = TextEdit::Kind::INSERT, .range = {from, to}, .value = "`y` "});

  assert(HighlightColorAt(ts.GetSegments(), 2, 1) == 0x22222222);  // y
  assert(HighlightColorAt(ts.GetSegments(), 2, 4) == 0x11111111);  // first
}
REGISTER_TEST(test_markdown_inline_highlights_layer_over_blocks);

static void _AssertSegmentsMatchFresh(TreeSitter &ts, const HighlightScopes &hl, const Buffer &buf, TreeSitter::Language lang)
{
  TreeSitter fresh(lang);
  fresh.Reparse(hl, buf);

  const auto &got = ts.GetSegments();
  const auto &want = fresh.GetSegments();

  assert(got.size() == want.size());
  for (size_t i = 0; i < got.size(); i++) {
    if (got[i].segments.size() != want[i].segments.size()) {
      std::cout << "Line " << i << " segment count mismatch: got " << got[i].segments.size()
                << ", want " << want[i].segments.size() << "\n";
      std::cout << "Got segments on line " << i << ":\n";
      for (auto &s : got[i].segments) {
        std::cout << "  col [" << s.range.from.column << ", " << s.range.to.column << "] color " << std::hex << s.color << std::dec << "\n";
      }
      std::cout << "Want segments on line " << i << ":\n";
      for (auto &s : want[i].segments) {
        std::cout << "  col [" << s.range.from.column << ", " << s.range.to.column << "] color " << std::hex << s.color << std::dec << "\n";
      }
    }
    assert(got[i].segments.size() == want[i].segments.size());
    for (size_t j = 0; j < got[i].segments.size(); j++) {
      const auto &g = got[i].segments[j];
      const auto &w = want[i].segments[j];
      assert(g.color == w.color);
      assert(g.range.from.line == w.range.from.line);
      assert(g.range.from.column == w.range.from.column);
      assert(g.range.to.line == w.range.to.line);
      assert(g.range.to.column == w.range.to.column);
    }
  }
}

void test_treesitter_incremental_rehighlight_matches_fresh()
{
  HighlightScopes hl;
  hl.Register("ui.text", {0xCCCCCCFF});
  hl.Register("editor.scope.keyword", {0xFF0000FF});
  hl.Register("editor.scope.type", {0x00FF00FF});
  hl.Register("editor.scope.function", {0x0000FFFF});
  hl.Register("editor.scope.variable", {0xFFFF00FF});
  hl.Register("editor.scope.number", {0x00FFFFFF});

  TreeSitter ts(TreeSitter::Language::CPP);
  Buffer buf;
  buf.Insert({0, 0},
    "#include <vector>\n"
    "\n"
    "int add(int a, int b) {\n"
    "    return a + b;\n"
    "}\n"
    "\n"
    "int main() {\n"
    "    int x = add(1, 2);\n"
    "    return x;\n"
    "}\n"
  );
  ts.Reparse(hl, buf);
  _AssertSegmentsMatchFresh(ts, hl, buf, TreeSitter::Language::CPP);

  // 1. Single-line edit: add "_fast" to function name on line 2
  {
    BufferCurs from = {2, 7};
    BufferCurs to = buf.Insert(from, "_fast");
    ts.Edit(hl, buf, {.kind = TextEdit::Kind::INSERT, .range = {from, to}, .value = "_fast"});
    _AssertSegmentsMatchFresh(ts, hl, buf, TreeSitter::Language::CPP);
  }

  // 2. Multi-line insert: add a whole new function before main()
  {
    std::string new_func =
      "int sub(int a, int b) {\n"
      "    return a - b;\n"
      "}\n"
      "\n";
    BufferCurs from = {6, 0};
    BufferCurs to = buf.Insert(from, new_func);
    ts.Edit(hl, buf, {.kind = TextEdit::Kind::INSERT, .range = {from, to}, .value = new_func});
    _AssertSegmentsMatchFresh(ts, hl, buf, TreeSitter::Language::CPP);
  }

  // 3. Multi-line remove: delete the function just inserted
  {
    BufferRange range = {{6, 0}, {10, 0}};
    std::string removed = buf.GetRange(range);
    buf.Remove(range);
    ts.Edit(hl, buf, {.kind = TextEdit::Kind::REMOVE, .range = range, .value = removed});
    _AssertSegmentsMatchFresh(ts, hl, buf, TreeSitter::Language::CPP);
  }

  // 4. Single-line remove: remove "_fast"
  {
    BufferRange range = {{2, 7}, {2, 12}};
    std::string removed = buf.GetRange(range);
    buf.Remove(range);
    ts.Edit(hl, buf, {.kind = TextEdit::Kind::REMOVE, .range = range, .value = removed});
    _AssertSegmentsMatchFresh(ts, hl, buf, TreeSitter::Language::CPP);
  }

  // 5. Injections: Markdown with injected C++ code block
  {
    TreeSitter md_ts(TreeSitter::Language::MARKDOWN);
    Buffer md_buf;
    md_buf.Insert({0, 0},
      "# Section\n"
      "\n"
      "```cpp\n"
      "int foo = 42;\n"
      "```\n"
      "\n"
      "Footer text\n"
    );
    md_ts.Reparse(hl, md_buf);
    _AssertSegmentsMatchFresh(md_ts, hl, md_buf, TreeSitter::Language::MARKDOWN);

    // Edit inside the injected block
    BufferCurs from = {3, 4};
    BufferCurs to = md_buf.Insert(from, "bar_");
    md_ts.Edit(hl, md_buf, {.kind = TextEdit::Kind::INSERT, .range = {from, to}, .value = "bar_"});
    _AssertSegmentsMatchFresh(md_ts, hl, md_buf, TreeSitter::Language::MARKDOWN);
  }
}
REGISTER_TEST(test_treesitter_incremental_rehighlight_matches_fresh);

// MarkdownView (the Agent panel's replies, hover docs): drawn in a real frame of
// a test window, so its pieces have rects the way they do in the app.
namespace {

// Runs one frame on `w` that draws `text` with `md` as `key`, then lays it out,
// so the focus knows where each piece is. Returns the lines Put reports.
size_t _MdDraw(RedactorWindow &w, MarkdownView &md, U64 key, const std::string &text, F32 width,
               MarkdownView::Options options = {})
{
  w.focus.Clear();
  w.res.pack.SetFontPhase(FontPhase::LAYOUT);
  UiBuilder ui = UiBuilder::BeginRoot(&w.focus, &w.res.pack, width, 1000, &w.ui_arena);
    ui.BeginScreen();
    ui.SetDims(ui.DimProp(1), ui.DimProp(1));
    size_t lines = md.Put(w, ui, key, text, width, options);
    ui.End();
    ui.End();
  w.res.pack.SetFontPhase(FontPhase::RENDER);
  UiBuilderResult result = ui.Leak();
  // The window's frame adds each element's rect to the focus, as here.
  LayoutResult layout;
  Layout(&result, &w.focus, w.scale, &layout);
  for (UZ i = 0; i < layout.count; i++) {
    LayoutResultObj *obj = &layout.results[i];
    if (obj->element->hash != 0) w.focus.AddElement(obj->element->hash, obj->rect, obj->clip_rect, i);
  }
  result.Free();
  return lines;
}

// A builder for measuring only (no frame): what ContentHeight and friends take.
UiBuilder _MdMeasureUi(RedactorWindow &w)
{
  return UiBuilder::BeginRoot(&w.focus, &w.res.pack, 800, 600);
}

// The selection from line `a_line`, byte `a` to line `b_line`, byte `b`.
MdSelection _MdSel(int a_line, size_t a, int b_line, size_t b)
{
  MdSelection sel;
  sel.anchor = {a_line, a};
  sel.cursor = {b_line, b};
  return sel;
}

// The selection of all of `md`'s line `line` (its text as copied).
MdSelection _MdWhole(const MarkdownView &md, U64 key, int line)
{
  return _MdSel(line, 0, line, md.cache.at(key).line_text[line].size());
}

}

void test_md_view_position_at()
{
  TestApp t;
  RedactorWindow &w = t.Window();
  MarkdownView md;
  MarkdownView::Options selectable;
  selectable.selectable = true;
  const U64 key = 7;
  _MdDraw(w, md, key, "Hello world\n\nSecond line", 400, selectable);
  const MarkdownView::Cache &entry = md.cache.at(key);
  assert(entry.line_text.size() == 2);
  assert(entry.line_text[0] == "Hello world" && entry.line_text[1] == "Second line");

  // The rect of the first piece on `line` (the piece's element, as the focus has it).
  auto rect_on = [&](int line) {
    for (const MarkdownView::Piece &p : entry.pieces) {
      if (p.line == line) return w.focus.Get(p.hash)->rect;
    }
    assert(false && "no piece on the line");
    return Rect{};
  };
  Rect r0 = rect_on(0), r1 = rect_on(1);
  F32 mid0 = r0.y + r0.h / 2, mid1 = r1.y + r1.h / 2;

  // Inside the text: the boundary nearest the point. Left edge is the start,
  // right edge the end of the line.
  auto at = md.PositionAt(w.focus, w.res.pack, key, {r0.x + 1, mid0}, false);
  assert(at && *at == (MdPos{0, 0}));
  at = md.PositionAt(w.focus, w.res.pack, key, {r0.x + r0.w - 1, mid0}, false);
  assert(at && *at == (MdPos{0, 11}));
  at = md.PositionAt(w.focus, w.res.pack, key, {r1.x + 1, mid1}, false);
  assert(at && *at == (MdPos{1, 0}));

  // Past the end of the text, or below it: nothing, unless `nearest`.
  assert(!md.PositionAt(w.focus, w.res.pack, key, {r0.x + r0.w + 50, mid0}, false));
  assert(!md.PositionAt(w.focus, w.res.pack, key, {r1.x + 1, r1.y + r1.h + 40}, false));
  // With `nearest`, a drag past the text lands on the nearest row first, then
  // at the nearest end of it.
  at = md.PositionAt(w.focus, w.res.pack, key, {r0.x + r0.w + 50, mid0}, true);
  assert(at && *at == (MdPos{0, 11}));
  at = md.PositionAt(w.focus, w.res.pack, key, {r0.x - 40, r1.y + r1.h + 40}, true);
  assert(at && *at == (MdPos{1, 0}));
  // Above the first line: the first line's start.
  at = md.PositionAt(w.focus, w.res.pack, key, {r0.x - 40, r0.y - 40}, true);
  assert(at && *at == (MdPos{0, 0}));

  // Text that wasn't drawn selectable has no pieces, so no place.
  const U64 plain_key = 8;
  _MdDraw(w, md, plain_key, "Not selectable", 400);
  assert(!md.PositionAt(w.focus, w.res.pack, plain_key, {r0.x + 1, mid0}, true));
  // Nor does a key that was never drawn.
  assert(!md.PositionAt(w.focus, w.res.pack, 999, {r0.x + 1, mid0}, true));
}
REGISTER_TEST(test_md_view_position_at);

void test_md_view_selected_text()
{
  TestApp t;
  RedactorWindow &w = t.Window();
  MarkdownView md;
  const U64 key = 1;
  _MdDraw(w, md, key, "Hello world\n\nSecond line", 400);

  // Within a line, and across two paragraphs (joined by a line break).
  assert(md.SelectedText(key, _MdSel(0, 6, 0, 11)) == "world");
  assert(md.SelectedText(key, _MdSel(0, 6, 1, 6)) == "world\nSecond");
  // The same selection made backwards.
  assert(md.SelectedText(key, _MdSel(1, 6, 0, 6)) == "world\nSecond");
  // A selection past the line's end is clamped to it.
  assert(md.SelectedText(key, _MdSel(0, 0, 0, 999)) == "Hello world");
  // Nothing selected (anchor on cursor), or a key never drawn.
  assert(md.SelectedText(key, _MdSel(0, 3, 0, 3)).empty());
  assert(md.SelectedText(999, _MdSel(0, 0, 0, 5)).empty());

  // A wrapped paragraph copies as the one line it is: wraps are spaces.
  const std::string sentence = "alpha beta gamma delta epsilon zeta eta theta";
  _MdDraw(w, md, 2, sentence, 90);
  assert(md.cache.at(2).lines.size() > 1);
  const MarkdownView::Cache &wrapped = md.cache.at(2);
  assert(md.SelectedText(2, _MdSel(0, 0, (int)wrapped.lines.size() - 1,
                                   wrapped.line_text.back().size())) == sentence);

  // A hard break (two spaces then a newline) stays a line break.
  _MdDraw(w, md, 3, "first  \nsecond", 400);
  assert(md.SelectedText(3, _MdSel(0, 0, 1, 6)) == "first\nsecond");

  // A table row copies its cells separated by tabs.
  _MdDraw(w, md, 4, "| a | b |\n|---|---|\n| 1 | 2 |", 400);
  assert(md.SelectedText(4, _MdSel(0, 0, 1, md.cache.at(4).line_text[1].size())) == "a\tb\n1\t2");

  // Code keeps its lines.
  _MdDraw(w, md, 5, "```\nint x;\nint y;\n```", 400);
  assert(md.SelectedText(5, _MdSel(0, 0, 1, md.cache.at(5).line_text[1].size())) == "int x;\nint y;");
}
REGISTER_TEST(test_md_view_selected_text);

void test_md_view_selected_html()
{
  MarkdownView::Options selectable;
  selectable.selectable = true; // pieces are recorded only for a selectable reply
  TestApp t;
  RedactorWindow &w = t.Window();
  MarkdownView md;
  const U64 key = 1;

  // Styles as elements, and a link around its text.
  std::string text = "**bold** and `code` and [link](https://example.com)";
  _MdDraw(w, md, key, text, 400, selectable);
  assert(md.SelectedHtml(key, _MdWhole(md, key, 0)) ==
         "<p><strong>bold</strong> and <code>code</code> and <a href=\"https://example.com\">link</a></p>");

  // Text is escaped.
  _MdDraw(w, md, 2, "1 < 2 & 3 > 2", 400, selectable);
  assert(md.SelectedHtml(2, _MdWhole(md, 2, 0)) == "<p>1 &lt; 2 &amp; 3 &gt; 2</p>");

  // A part of a line: only that part is copied.
  _MdDraw(w, md, 3, "Hello world", 400, selectable);
  assert(md.SelectedHtml(3, _MdSel(0, 6, 0, 11)) == "<p>world</p>");

  // Paragraphs are blocks of their own; a hard break is a <br>.
  _MdDraw(w, md, 4, "one\n\ntwo", 400, selectable);
  assert(md.SelectedHtml(4, _MdSel(0, 0, 1, 3)) == "<p>one</p><p>two</p>");
  _MdDraw(w, md, 5, "a  \nb", 400, selectable);
  assert(md.SelectedHtml(5, _MdSel(0, 0, 1, 1)) == "<p>a<br>b</p>");

  // Headings take their level.
  _MdDraw(w, md, 6, "## Title", 400, selectable);
  // A heading's bold is its look, not the text's, so it isn't a <strong>.
  assert(md.SelectedHtml(6, _MdWhole(md, 6, 0)) == "<h2>Title</h2>");
  // Bold written inside a heading is still one.
  _MdDraw(w, md, 13, "## a **b**", 400, selectable);
  assert(md.SelectedHtml(13, _MdWhole(md, 13, 0)) == "<h2>a <strong>b</strong></h2>");

  // Lists: the bullet or number is the list's, and runs of items share one list.
  _MdDraw(w, md, 7, "- one\n- two", 400, selectable);
  assert(md.SelectedHtml(7, _MdSel(0, 0, 1, md.cache.at(7).line_text[1].size())) == "<ul><li>one</li><li>two</li></ul>");
  _MdDraw(w, md, 8, "1. first\n2. second", 400, selectable);
  assert(md.SelectedHtml(8, _MdSel(0, 0, 1, md.cache.at(8).line_text[1].size())) == "<ol><li>first</li><li>second</li></ol>");
  // A list closes before a paragraph after it.
  _MdDraw(w, md, 9, "- item\n\ntext", 400, selectable);
  assert(md.SelectedHtml(9, _MdSel(0, 0, 1, 4)) == "<ul><li>item</li></ul><p>text</p>");

  // A quote, a code block (escaped, language or not) and a table.
  _MdDraw(w, md, 10, "> quoted words", 400, selectable);
  assert(md.SelectedHtml(10, _MdWhole(md, 10, 0)) == "<blockquote><p>quoted words</p></blockquote>");
  _MdDraw(w, md, 11, "```cpp\nif (a < b) {}\n```", 400, selectable);
  assert(md.SelectedHtml(11, _MdWhole(md, 11, 0)) == "<pre><code>if (a &lt; b) {}</code></pre>");
  _MdDraw(w, md, 12, "| A | B |\n|---|---|\n| 1 | 2 |", 400, selectable);
  assert(md.SelectedHtml(12, _MdSel(0, 0, 1, md.cache.at(12).line_text[1].size())) ==
         "<table><tr><th>A</th><th>B</th></tr><tr><td>1</td><td>2</td></tr></table>");

  // Nothing selected, or never drawn.
  assert(md.SelectedHtml(key, _MdSel(0, 2, 0, 2)).empty());
  assert(md.SelectedHtml(999, _MdSel(0, 0, 0, 2)).empty());
}
REGISTER_TEST(test_md_view_selected_html);

void test_md_view_heading_top()
{
  TestApp t;
  RedactorWindow &w = t.Window();
  MarkdownView md;
  const U64 key = 1;
  _MdDraw(w, md, key, "Intro text\n\n# Setup\n\nbody\n\n## Usage\n\nmore", 400);
  UiBuilder ui = _MdMeasureUi(w);

  // A heading's top is the height above its text (its gap excluded from the
  // line it's measured from), so it sits lower the more text comes before it.
  const MarkdownView::Cache &entry = md.cache.at(key);
  int setup_line = -1, usage_line = -1;
  for (size_t l = 0; l < entry.lines.size(); l++) {
    if (entry.line_text[l] == "Setup") setup_line = (int)l;
    if (entry.line_text[l] == "Usage") usage_line = (int)l;
  }
  assert(setup_line > 0 && usage_line > setup_line);
  auto top_setup = md.HeadingTop(ui, key, "setup");
  auto top_usage = md.HeadingTop(ui, key, "usage");
  assert(top_setup && top_usage);
  assert(*top_setup == md.ContentHeight(ui, key, setup_line) + entry.lines[setup_line].gap_before);
  assert(*top_usage == md.ContentHeight(ui, key, usage_line) + entry.lines[usage_line].gap_before);
  assert(*top_setup > md.ContentHeight(ui, key, 1));
  assert(*top_usage > *top_setup);

  // No such heading, or a key never drawn.
  assert(!md.HeadingTop(ui, key, "missing"));
  assert(!md.HeadingTop(ui, 999, "setup"));
  ui.Free();
}
REGISTER_TEST(test_md_view_heading_top);

void test_md_view_content_size()
{
  TestApp t;
  RedactorWindow &w = t.Window();
  MarkdownView md;
  UiBuilder ui = _MdMeasureUi(w);

  // Never drawn: no size.
  assert(md.ContentHeight(ui, 1) == 0);

  // Fewer lines shown, less tall.
  _MdDraw(w, md, 1, "one\n\ntwo\n\nthree", 400);
  F32 one = md.ContentHeight(ui, 1, 1), all = md.ContentHeight(ui, 1);
  assert(one > 0 && all > one);
  assert(md.ContentHeight(ui, 1, 2) > one && md.ContentHeight(ui, 1, 2) < all);

  // A heading's larger font makes its line taller than the same text as a paragraph.
  _MdDraw(w, md, 2, "Big", 400);
  _MdDraw(w, md, 3, "# Big", 400);
  assert(md.ContentHeight(ui, 3) > md.ContentHeight(ui, 2));

  // A rule is a line of its own.
  _MdDraw(w, md, 4, "a\n\nb", 400);
  _MdDraw(w, md, 5, "a\n\n---\n\nb", 400);
  assert(md.ContentHeight(ui, 5) > md.ContentHeight(ui, 4));

  // The width of the widest line, or the width given when it's narrower.
  F32 short_w = md.ContentWidth(w, ui, 6, "hi", 300);
  assert(short_w > 0 && short_w < 300);
  // Wrapped to the width given, its widest line is at most that wide.
  const std::string long_text = "a much longer line of text that will not fit in this width at all";
  F32 natural = md.ContentWidth(w, ui, 7, long_text, 2000);
  F32 long_w = md.ContentWidth(w, ui, 7, long_text, 120);
  assert(natural > 120);
  assert(long_w > 0 && long_w <= 120);
  assert(long_w < natural);
  ui.Free();
}
REGISTER_TEST(test_md_view_content_size);

void test_md_view_measure_cache()
{
  TestApp t;
  RedactorWindow &w = t.Window();
  MarkdownView md;
  UiBuilder ui = _MdMeasureUi(w);

  // A repeated measure is a cache hit: the same width, no new entry.
  F32 first = md.Measure(ui, 1.0f, 0, "hello");
  size_t entries = md.measure_cache.size();
  assert(first > 0);
  assert(md.Measure(ui, 1.0f, 0, "hello") == first);
  assert(md.measure_cache.size() == entries);

  // Styles that don't change the font share an entry (a link's is drawn plain).
  assert(md.Measure(ui, 1.0f, MD_LINK, "hello") == first);
  assert(md.measure_cache.size() == entries);
  // A bold one is another font, so another entry.
  md.Measure(ui, 1.0f, MD_BOLD, "hello");
  assert(md.measure_cache.size() == entries + 1);

  // Element widths are cached apart from measured ones.
  F32 element = md.ElementWidth(ui, 0, "hello");
  assert(element > 0);
  assert(md.ElementWidth(ui, 0, "hello") == element);
  assert(md.measure_cache.size() == entries + 2);
  ui.Free();
}
REGISTER_TEST(test_md_view_measure_cache);

void test_md_view_layout_cache_follows_scale()
{
  TestApp t;
  RedactorWindow &w = t.Window();
  MarkdownView md;
  const F32 scale = w.scale;

  _MdDraw(w, md, 1, "one", 400);
  _MdDraw(w, md, 2, "two", 400);
  assert(md.cache.size() == 2);

  // Laying out again at the same scale keeps what was laid out.
  _MdDraw(w, md, 2, "two", 400);
  assert(md.cache.size() == 2);

  // A new UI scale starts every layout and measure again.
  w.scale = scale * 2;
  _MdDraw(w, md, 2, "two", 400);
  assert(md.cache.size() == 1);
  assert(md.measure_scale == w.scale);
  w.scale = scale;
}
REGISTER_TEST(test_md_view_layout_cache_follows_scale);

// What the window shows once its frame has run: the editor's file (lexically
// normal) and its cursor line, 0-based. A reused editor is focused by the next
// frame (is_focus_request), so a frame runs first, as in the app.
namespace {
std::string _MdLinkShown(TestApp &t)
{
  t.Frames(1);
  Editor *ed = t.ActiveEditor();
  return ed ? std::filesystem::path(ed->file_target.filename).lexically_normal().string() : "";
}
int _MdLinkLine(TestApp &t)
{
  return t.ActiveEditor()->cursor_a.line;
}
}

void test_md_view_open_link_files()
{
  TestApp t({{"src/main.cpp", "int a;\nint b;\nint c;\nint d;\nint e;\nint f;\nint g;\nint h;\n"},
             {"docs/guide.md", "# Intro\n\ntext\n\n## Setup\n\nmore\n"},
             {"docs/other.md", "# Notes\n\nlines\n"}});
  RedactorWindow &w = t.Window();
  const std::filesystem::path ws = t.workspace;
  const std::string main_cpp = (ws / "src/main.cpp").lexically_normal().string();
  const std::string guide = (ws / "docs/guide.md").lexically_normal().string();
  const std::vector<std::string> bases = {ws.string()};

  // An absolute path with :line opens that file at the line.
  MarkdownView::OpenLink(w, main_cpp + ":4", {});
  assert(_MdLinkShown(t) == main_cpp);
  assert(_MdLinkLine(t) == 3);

  // A relative path is under a base; :line:col takes the line, not the column.
  MarkdownView::OpenLink(w, "docs/guide.md:3:9", bases);
  assert(_MdLinkShown(t) == guide);
  assert(_MdLinkLine(t) == 2);

  // #L<line> is a line too, on a relative or an absolute path.
  MarkdownView::OpenLink(w, "src/main.cpp#L7", bases);
  assert(_MdLinkShown(t) == main_cpp);
  assert(_MdLinkLine(t) == 6);
  MarkdownView::OpenLink(w, "file://" + main_cpp + "#L2", {});
  assert(_MdLinkShown(t) == main_cpp);
  assert(_MdLinkLine(t) == 1);

  // Another #fragment (a heading) opens a file that isn't open yet at that heading (the top, here).
  MarkdownView::OpenLink(w, "docs/other.md#notes", bases);
  assert(_MdLinkShown(t) == (ws / "docs/other.md").lexically_normal().string());
  assert(_MdLinkLine(t) == 0);

  // A relative path is looked for under each base in turn.
  MarkdownView::OpenLink(w, "src/main.cpp:2", {(ws / "nowhere").string(), ws.string()});
  assert(_MdLinkShown(t) == main_cpp);
  assert(_MdLinkLine(t) == 1);

  // A successful open is a navigation step, so Back returns to where it was.
  const size_t back = w.nav_back_stack.size();
  MarkdownView::OpenLink(w, "docs/guide.md", bases);
  assert(w.nav_back_stack.size() == back + 1);
  assert(_MdLinkShown(t) == guide);
}
REGISTER_TEST(test_md_view_open_link_files);

void test_md_view_open_link_fragment_when_open()
{
  TestApp t({{"docs/guide.md", "# Intro\n\ntext\n\n## Setup\n\nmore\n"}});
  RedactorWindow &w = t.Window();
  const std::vector<std::string> bases = {t.workspace.string()};
  const std::string guide = (t.workspace / "docs/guide.md").lexically_normal().string();

  // Opened with no fragment, the editor is at the top.
  MarkdownView::OpenLink(w, "docs/guide.md", bases);
  assert(_MdLinkShown(t) == guide);
  assert(_MdLinkLine(t) == 0);

  // Already open: the fragment's heading is where the cursor goes.
  MarkdownView::OpenLink(w, "docs/guide.md#setup", bases);
  assert(_MdLinkShown(t) == guide);
  assert(_MdLinkLine(t) == 4);

  // A fragment naming no heading leaves the cursor where it was.
  MarkdownView::OpenLink(w, "docs/guide.md#nowhere", bases);
  assert(_MdLinkShown(t) == guide);
  assert(_MdLinkLine(t) == 4);
}
REGISTER_TEST(test_md_view_open_link_fragment_when_open);

void test_md_view_open_link_refuses_missing()
{
  TestApp t({{"src/main.cpp", "int a;\n"}, {"docs/guide.md", "text\n"}});
  RedactorWindow &w = t.Window();
  const std::filesystem::path ws = t.workspace;
  const std::vector<std::string> bases = {ws.string()};
  MarkdownView::OpenLink(w, "docs/guide.md", bases);
  const std::string shown = _MdLinkShown(t);
  const size_t back = w.nav_back_stack.size();

  // Each of these names nothing that's a file: the editor and the history stay put.
  auto stays = [&](const std::string &href, const std::vector<std::string> &b) {
    MarkdownView::OpenLink(w, href, b);
    assert(_MdLinkShown(t) == shown);
    assert(w.nav_back_stack.size() == back);
  };
  stays("src/missing.cpp:3", bases);     // no such file
  stays("src", bases);                   // a folder is not a file
  stays("src/main.cpp:abc", bases);      // a suffix that isn't a line
  stays("#L3", bases);                   // no path at all
  stays("", bases);
  stays("src/main.cpp", {});             // relative, with no base to look under
  stays((ws / "src/none.cpp").string(), {}); // absolute, missing
}
REGISTER_TEST(test_md_view_open_link_refuses_missing);



