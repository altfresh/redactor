// Printing (#468): File: Print renders the active editor's text into a
// self-contained HTML page (print colors, line numbers, a header with the
// file name, @media print CSS, a script calling window.print() on load),
// writes it to a temp file and opens it in the browser, whose print dialog
// does the printing. Export as HTML writes the same page to a chosen path.
//
// Contract for the implementation (what these tests assume; nothing exists yet):
//
//   src/Redactor/Print.hpp, src/Redactor/Print.cpp (added to the Redactor amalgam)
//   struct PrintOptions { bool line_numbers = true; bool selection_only = false; int tab_size = 4;
//                         bool render_markdown = true; bool auto_print = true; std::string title; };
//     title: empty means the editor's file name (basename), or "Untitled" for an unsaved new file.
//     auto_print: the <script> calling window.print() on load; with it off the page has no <script>.
//   auto RenderPrintHtml(Editor &editor, const PrintOptions &options) -> std::string
//     A whole document: <!doctype html>, <meta charset="utf-8">, <title>NAME</title>, a header
//     element holding NAME (both HTML-escaped), CSS with a monospace font-family, white-space:pre-wrap
//     plus overflow-wrap:anywhere (or word-break:break-all) on the code, and an @media print block.
//     The code is in exactly one <pre class="code">...</pre>: every printed buffer line, joined
//     with "\n" (no newline after the last), tabs expanded to the next multiple of tab_size
//     (columns counted in code points), & < > " escaped as &amp; &lt; &gt; &quot; (' may be &#39;),
//     UTF-8 kept as is (no numeric entities).
//     Line numbers: each printed line starts with <span class="ln">N</span>, N its 1-based buffer
//     line number; any padding or separator is inside that span; CSS gives .ln user-select:none.
//     Colors: each highlighted segment is <span style="color:#rrggbb">...</span> (lowercase hex),
//     using the built-in *light* palette's editor.scope.* colors (Config.cpp _LIGHT_PALETTE:
//     keyword #880088, string #008800, comment #777777) whatever the app's theme; segments in the
//     plain text color get no span, so a plain-text file has no color spans at all.
//     selection_only with a selection: only the selected text (from its start column to its end
//     column, whichever cursor is first), numbered from the selection's first line; with no
//     selection it prints everything.
//     Markdown (editor.is_markdown && render_markdown): the md4c-html rendering of the text inside
//     <div class="markdown">, no <pre class="code"> and no line numbers; otherwise the source.
//   auto PrintOptionsFor(RedactorWindow &window) -> PrintOptions
//     What the commands use: line_numbers = config.editor.line_numbers, tab_size =
//     config.editor.tab_size, selection_only = the active editor has a selection, auto_print = true.
//   RedactorApp::open_url : std::function<bool(const std::string &url)>
//     Opens a URL in the system's app; defaults to SDL_OpenURL. Tests replace it.
//   RedactorApp::pick_save_path : std::function<void(RedactorWindow &, std::string suggested_name,
//                                                    std::function<void(std::string path)> done)>
//     Asks where to save; defaults to SDL_ShowSaveFileDialog (done called on the main thread,
//     with "" when cancelled). Tests replace it with one that answers at once.
//   Command "workbench.action.print", title "Print...", category "File", default shortcut
//     "Ctrl+Alt+P" (Ctrl+P is Quick Open, and nothing else uses Ctrl+Alt+P): writes
//     RenderPrintHtml(editor, PrintOptionsFor(window)) to a new .html file under
//     std::filesystem::temp_directory_path() and calls app->open_url("file://" + that path) once.
//     It prints the buffer as it is, unsaved changes included.
//   Command "workbench.action.exportHtml", title "Export as HTML...", category "File", no default
//     shortcut: app->pick_save_path(window, "<file stem>.html", done); done(path) writes the same
//     page with auto_print = false to `path`, never calls open_url; done("") writes nothing.
//   Both commands: is_enabled false (and Execute returns false, doing nothing) when the window has
//     no editor, or its editor is a special tab (Home, Settings...) or an image.
//   File menu (BuildDefaultMenuBar): "Print..." -> workbench.action.print and
//     "Export as HTML..." -> workbench.action.exportHtml.
#include "test_app.hpp"
#include "Redactor/DropdownMenu.hpp"
#include "Redactor/Keymap.hpp"
#include "Redactor/Print.hpp"

#include <algorithm>
#include <cctype>
#include <cstring>

namespace {

Editor *_Open(TestApp &t)
{
  assert(t.FramesUntil([&] { return t.ActiveEditor() != nullptr && !t.ActiveEditor()->IsSpecialTab(); }));
  t.Frames(3);
  return t.ActiveEditor();
}

PrintOptions _Opts(bool line_numbers = false, int tab_size = 4)
{
  PrintOptions opts;
  opts.line_numbers = line_numbers;
  opts.tab_size = tab_size;
  opts.auto_print = false;
  return opts;
}

std::string _Unescape(std::string s)
{
  auto replace = [&](std::string_view from, std::string_view to) {
    for (size_t at = s.find(from); at != std::string::npos; at = s.find(from, at + to.size())) {
      s.replace(at, from.size(), to);
    }
  };
  replace("&lt;", "<");
  replace("&gt;", ">");
  replace("&quot;", "\"");
  replace("&#39;", "'");
  replace("&amp;", "&");  // last: "&amp;lt;" is "&lt;", not "<"
  return s;
}

constexpr const char *PRE = "<pre class=\"code\">";
constexpr const char *LN = "<span class=\"ln\">";

// The text the code block shows: its tags and line numbers taken out, the
// entities read back.
std::string _CodeText(const std::string &html)
{
  size_t open = html.find(PRE);
  assert(open != std::string::npos);
  assert(html.find(PRE, open + 1) == std::string::npos);
  size_t start = open + strlen(PRE);
  size_t end = html.find("</pre>", start);
  assert(end != std::string::npos);
  std::string body = html.substr(start, end - start), out;
  for (size_t i = 0; i < body.size();) {
    if (body.compare(i, strlen(LN), LN) == 0) {
      i = body.find("</span>", i) + strlen("</span>");
    } else if (body[i] == '<') {
      i = body.find('>', i) + 1;
    } else {
      out += body[i++];
    }
  }
  return _Unescape(out);
}

// The numbers of the line-number spans, in order.
std::vector<int> _LineNumbers(const std::string &html)
{
  std::vector<int> numbers;
  for (size_t at = html.find(LN); at != std::string::npos; at = html.find(LN, at + 1)) {
    size_t start = at + strlen(LN);
    std::string text = html.substr(start, html.find("</span>", start) - start);
    std::string digits;
    for (char c : text) if (std::isdigit((unsigned char)c)) digits += c;
    assert(!digits.empty());
    numbers.push_back(std::stoi(digits));
  }
  return numbers;
}

// The color of the innermost span around the first `needle` in the code
// block ("#rrggbb"), or "" if no colored span holds it.
std::string _ColorOf(const std::string &html, std::string_view needle)
{
  size_t start = html.find(PRE);
  size_t pos = html.find(needle, start);
  assert(start != std::string::npos && pos != std::string::npos);
  std::vector<std::string> open;
  for (size_t i = start; i < pos; i++) {
    if (html.compare(i, 5, "<span") == 0) {
      size_t end = html.find('>', i);
      open.push_back(html.substr(i, end - i + 1));
    } else if (html.compare(i, 7, "</span>") == 0) {
      if (!open.empty()) open.pop_back();
    }
  }
  for (auto it = open.rbegin(); it != open.rend(); ++it) {
    size_t c = it->find("color:#");
    if (c != std::string::npos) return it->substr(c + 6, 7);
  }
  return "";
}

// Lower case, without white space: for checking CSS however it's laid out.
std::string _Squash(const std::string &html)
{
  std::string out;
  for (char c : html) if (!std::isspace((unsigned char)c)) out += (char)std::tolower((unsigned char)c);
  return out;
}

size_t _Count(const std::string &text, std::string_view needle)
{
  size_t n = 0;
  for (size_t at = text.find(needle); at != std::string::npos; at = text.find(needle, at + 1)) n++;
  return n;
}

// The path a file:// URL names: percent-escapes read back, and on Windows
// file:///C:/... is C:/...
std::string _PathFromFileUrl(const std::string &url)
{
  assert(url.rfind("file://", 0) == 0);
  std::string path;
  for (size_t i = strlen("file://"); i < url.size(); i++) {
    if (url[i] == '%' && i + 2 < url.size()) {
      path += (char)std::stoi(url.substr(i + 1, 2), nullptr, 16);
      i += 2;
    } else {
      path += url[i];
    }
  }
  if (path.size() > 2 && path[0] == '/' && path[2] == ':') path.erase(0, 1);
  return path;
}

} // namespace

// Source text is text, never markup: a file holding HTML (or a "</pre>" and a
// script) prints as the characters it holds, and runs nothing. A plain-text
// file has no color spans: its one color is the page's own.
void test_print_html_escapes_markup()
{
  const std::string text = "if (a < b && c > \"d\") 'e'\n</pre><script>alert(1)</script>\n";
  TestApp t({{"a.txt", text}}, "a.txt");
  Editor *ed = _Open(t);

  std::string html = RenderPrintHtml(*ed, _Opts());
  assert(_CodeText(html) == text);
  assert(html.find("a < b") == std::string::npos);
  assert(html.find("a &lt; b &amp;&amp; c &gt; &quot;d&quot;") != std::string::npos);
  assert(html.find("<script") == std::string::npos);      // auto_print off: no script at all
  assert(html.find("style=\"color:") == std::string::npos);

  PrintOptions with_script = _Opts();
  with_script.auto_print = true;
  std::string printed = RenderPrintHtml(*ed, with_script);
  assert(_Count(printed, "<script") == 1);                  // the window.print() one, not the file's
  assert(printed.find("window.print()") != std::string::npos);
}
REGISTER_TEST(test_print_html_escapes_markup);

// Tabs become spaces to the next tab stop, as the editor draws them: paper
// has no tab stops, and the browser's default of 8 isn't the editor's.
void test_print_html_expands_tabs()
{
  TestApp t({{"a.txt", "\tx\na\tb\nabcd\tc\n"}}, "a.txt");
  Editor *ed = _Open(t);
  assert(_CodeText(RenderPrintHtml(*ed, _Opts(false, 4))) == "    x\na   b\nabcd    c\n");
  assert(_CodeText(RenderPrintHtml(*ed, _Opts(false, 2))) == "  x\na b\nabcd  c\n");
  assert(RenderPrintHtml(*ed, _Opts()).find('\t') == std::string::npos);
}
REGISTER_TEST(test_print_html_expands_tabs);

// Line numbers, when on, number every line including the last empty one,
// and sit outside the text (taking them out leaves the same text); off,
// there are none. An empty file is one empty line, numbered 1.
void test_print_html_line_numbers()
{
  TestApp t({{"a.txt", "one\ntwo\nthree\n"}, {"empty.txt", ""}}, "a.txt");
  Editor *ed = _Open(t);

  std::string on = RenderPrintHtml(*ed, _Opts(true));
  assert((_LineNumbers(on) == std::vector<int>{1, 2, 3, 4}));
  assert(_CodeText(on) == "one\ntwo\nthree\n");
  assert(_Squash(on).find("user-select:none") != std::string::npos);

  std::string off = RenderPrintHtml(*ed, _Opts(false));
  assert(off.find("class=\"ln\"") == std::string::npos);
  assert(_CodeText(off) == "one\ntwo\nthree\n");

  OpenFile(t.Window(), (t.workspace / "empty.txt").string());
  assert(t.FramesUntil([&] { return t.ActiveEditor() && t.ActiveEditor() != ed; }));
  std::string empty = RenderPrintHtml(*t.ActiveEditor(), _Opts(true));
  assert(_CodeText(empty).empty());
  assert((_LineNumbers(empty) == std::vector<int>{1}));
  assert(empty.find("</html>") != std::string::npos);
}
REGISTER_TEST(test_print_html_line_numbers);

// The syntax colors go on paper in the light palette, whatever the app's
// theme: the dark theme's pale yellows and pinks don't show on white.
void test_print_html_colors_cpp_with_print_theme()
{
  TestApp t({{"main.cpp", "int f() {\n  // note\n  return g(\"hi\");\n}\n"}}, "main.cpp");
  Editor *ed = _Open(t);
  assert(t.app->config.theme == "dark");
  Rgba plain = t.app->hl.GetOr(t.app->hl.Map("editor.text"), {0xEEEEEEFF}).color;
  assert(t.FramesUntil([&] {
    for (const TextLine &line : ed->GetHighlights())
      for (const TextSeg &seg : line.segments)
        if (seg.color != plain) return true;
    return false;
  }));

  std::string html = RenderPrintHtml(*ed, _Opts());
  assert(_ColorOf(html, "return") == "#880088");   // keyword
  assert(_ColorOf(html, "hi") == "#008800");       // string
  assert(_ColorOf(html, "note") == "#777777");     // comment
  std::string lower = _Squash(html);
  assert(lower.find("#ff77ff") == std::string::npos && lower.find("#ffff77") == std::string::npos);
  assert(_CodeText(html) == "int f() {\n  // note\n  return g(\"hi\");\n}\n");
}
REGISTER_TEST(test_print_html_colors_cpp_with_print_theme);

// With selection_only and a selection, only the selected text prints, from
// its first column to its last, numbered as in the file; which way it was
// dragged doesn't matter. With no selection, the whole file prints.
void test_print_html_selection_only()
{
  TestApp t({{"a.txt", "line one\nline two\nline three\n"}}, "a.txt");
  Editor *ed = _Open(t);
  PrintOptions opts = _Opts(true);
  opts.selection_only = true;

  ed->cursor_b = {1, 2};
  ed->cursor_a = {2, 3};
  std::string html = RenderPrintHtml(*ed, opts);
  assert(_CodeText(html) == "ne two\nlin");
  assert((_LineNumbers(html) == std::vector<int>{2, 3}));

  std::swap(ed->cursor_a, ed->cursor_b);
  assert(RenderPrintHtml(*ed, opts) == html);

  ed->cursor_b = ed->cursor_a;
  assert(_CodeText(RenderPrintHtml(*ed, opts)) == "line one\nline two\nline three\n");
}
REGISTER_TEST(test_print_html_selection_only);

// UTF-8 text prints as itself (the page declares UTF-8; no entities), and a
// tab after a multi-byte character still lands on the right column.
void test_print_html_keeps_utf8()
{
  const std::string text = "žluťoučký kůň 🐎\né\tx\n";
  TestApp t({{"u.txt", text}}, "u.txt");
  Editor *ed = _Open(t);
  std::string html = RenderPrintHtml(*ed, _Opts(false, 4));
  assert(html.find("žluťoučký kůň 🐎") != std::string::npos);
  assert(html.find("&#") == std::string::npos);
  assert(_Squash(html).find("<metacharset=\"utf-8\">") != std::string::npos);
  assert(_CodeText(html) == "žluťoučký kůň 🐎\né   x\n");
}
REGISTER_TEST(test_print_html_keeps_utf8);

// The page around the code: the file's name (escaped) as its title and in a
// header, a monospace font, print CSS, and long lines wrapped by the browser
// (pre-wrap, breaking anywhere) rather than cut off at the paper's edge or
// broken up in the text. A new unsaved file is "Untitled".
void test_print_html_document_shell()
{
  const std::string long_line(5000, 'a');
  TestApp t({{"a&b.txt", long_line + "\n"}}, "a&b.txt");
  Editor *ed = _Open(t);
  std::string html = RenderPrintHtml(*ed, _Opts());
  std::string css = _Squash(html);

  assert(css.rfind("<!doctypehtml>", 0) == 0);
  assert(html.find("<title>a&amp;b.txt</title>") != std::string::npos);
  assert(_Count(html, "a&amp;b.txt") >= 2);                // the title and the header
  assert(html.find("a&b.txt") == std::string::npos);
  assert(css.find("monospace") != std::string::npos);
  assert(css.find("@mediaprint") != std::string::npos);
  assert(css.find("white-space:pre-wrap") != std::string::npos);
  assert(css.find("overflow-wrap:anywhere") != std::string::npos || css.find("word-break:break-all") != std::string::npos);
  assert(_CodeText(html) == long_line + "\n");              // no breaks put into the text

  PrintOptions titled = _Opts();
  titled.title = "Custom <title>";
  assert(RenderPrintHtml(*ed, titled).find("<title>Custom &lt;title&gt;</title>") != std::string::npos);

  OpenEmptyFile(t.Window());
  assert(t.FramesUntil([&] { return t.ActiveEditor() && t.ActiveEditor() != ed; }));
  assert(RenderPrintHtml(*t.ActiveEditor(), _Opts()).find("<title>Untitled</title>") != std::string::npos);
}
REGISTER_TEST(test_print_html_document_shell);

// A Markdown file prints rendered (headings, emphasis), as the reader sees
// it, not as "# Title" source; asked not to render, it prints the source.
void test_print_markdown_rendered()
{
  const std::string text = "# Title\n\nSome *emph* and <b>&</b> text.\n\n```\ncode < here\n```\n";
  TestApp t({{"README.md", text}}, "README.md");
  Editor *ed = _Open(t);
  assert(ed->is_markdown);

  std::string html = RenderPrintHtml(*ed, _Opts(true));
  assert(html.find("<div class=\"markdown\">") != std::string::npos);
  assert(html.find("<h1>Title</h1>") != std::string::npos);
  assert(html.find("<em>emph</em>") != std::string::npos);
  assert(html.find("code &lt; here") != std::string::npos);
  assert(html.find("# Title") == std::string::npos);
  assert(html.find(PRE) == std::string::npos);
  assert(html.find("class=\"ln\"") == std::string::npos);

  PrintOptions source = _Opts();
  source.render_markdown = false;
  std::string raw = RenderPrintHtml(*ed, source);
  assert(_CodeText(raw) == text);
  assert(raw.find("<h1>") == std::string::npos);
}
REGISTER_TEST(test_print_markdown_rendered);

// The printed page is written somewhere else, so a Markdown image's relative
// path is made a file:// URL in the printed file's folder; web URLs, data:
// URLs and absolute paths stay as they are, and code isn't touched.
void test_print_markdown_images_resolved()
{
  const std::string text =
    "![arch](img/arch%20v2.png)\n\n"
    "![web](https://example.com/a.png)\n\n"
    "![data](data:image/png;base64,AAAA)\n\n"
    "![abs](/opt/pic.png)\n\n"
    "`<img src=\"x.png\">`\n";
  TestApp t({{"docs/README.md", text}}, "docs/README.md");
  Editor *ed = _Open(t);
  std::string html = RenderPrintHtml(*ed, _Opts());

  size_t at = html.find("<img src=\"file://");
  assert(at != std::string::npos);
  std::string url = html.substr(at + strlen("<img src=\""));
  url = url.substr(0, url.find('"'));
  assert(_PathFromFileUrl(url) == (t.workspace / "docs" / "img" / "arch v2.png").generic_string());

  assert(html.find("<img src=\"https://example.com/a.png\"") != std::string::npos);
  assert(html.find("<img src=\"data:image/png;base64,AAAA\"") != std::string::npos);
  assert(html.find("<img src=\"file:///opt/pic.png\"") != std::string::npos);
  assert(html.find("<code>&lt;img src=&quot;x.png&quot;&gt;</code>") != std::string::npos);
}
REGISTER_TEST(test_print_markdown_images_resolved);

// Fenced code in printed Markdown is colored like a printed code file (the
// light theme's keyword/string colors); an unknown or missing tag stays plain.
void test_print_markdown_code_highlighted()
{
  const std::string text = "# T\n\n```cpp\nint x = 1; // a < b\nreturn \"s\";\n```\n\n```nosuchlang\nreturn 1 < 2;\n```\n\n```\nreturn 3;\n```\n";
  TestApp t({{"README.md", text}}, "README.md");
  Editor *ed = _Open(t);
  std::string html = RenderPrintHtml(*ed, _Opts());

  size_t cpp = html.find("<pre><code class=\"language-cpp\">");
  size_t cpp_end = html.find("</code></pre>", cpp);
  assert(cpp != std::string::npos && cpp_end != std::string::npos);
  std::string block = html.substr(cpp, cpp_end - cpp);
  assert(block.find("<span style=\"color:#880088\">return</span>") != std::string::npos);  // keyword
  assert(block.find("color:#008800") != std::string::npos);                                 // string
  assert(block.find("a &lt; b") != std::string::npos);                                      // still escaped
  assert(block.find("&amp;lt;") == std::string::npos);

  assert(html.find("<pre><code class=\"language-nosuchlang\">return 1 &lt; 2;\n</code></pre>") != std::string::npos);
  assert(html.find("<pre><code>return 3;\n</code></pre>") != std::string::npos);
}
REGISTER_TEST(test_print_markdown_code_highlighted);

// The highlighter's runs are byte offsets: after non-ASCII text the colors stay on their tokens.
void test_print_markdown_code_highlighted_non_ascii()
{
  TestApp t({{"README.md", "```cpp\nint é = 1; return \"ok\";\n```\n"}}, "README.md");
  std::string html = RenderPrintHtml(*_Open(t), _Opts());
  assert(html.find("<span style=\"color:#880088\">return</span>") != std::string::npos);
  assert(html.find("<span style=\"color:#008800\">&quot;ok&quot;</span>") != std::string::npos);
}
REGISTER_TEST(test_print_markdown_code_highlighted_non_ascii);

// A code file with non-ASCII text prints its colors on their tokens.
void test_print_code_highlighted_non_ascii()
{
  TestApp t({{"main.cpp", "int \xC3\xA9 = 1; return \"ok\";\n"}}, "main.cpp");
  std::string html = RenderPrintHtml(*_Open(t), _Opts());
  assert(html.find("<span style=\"color:#880088\">return</span>") != std::string::npos);
  assert(html.find("<span style=\"color:#008800\">&quot;ok&quot;</span>") != std::string::npos);
}
REGISTER_TEST(test_print_code_highlighted_non_ascii);

// File: Print writes the page for the editor as it is (unsaved edits too) to
// a temp .html file and hands its file:// URL to the opener, once; the
// browser's print dialog does the rest. A selection prints alone.
void test_print_command_writes_and_opens()
{
  TestApp t({{"main.txt", "first\nsecond\n"}}, "main.txt");
  Editor *ed = _Open(t);
  std::vector<std::string> opened;
  t.app->open_url = [&](const std::string &url) { opened.push_back(url); return true; };

  assert(t.Command("workbench.action.print"));
  assert(opened.size() == 1);
  std::filesystem::path path = _PathFromFileUrl(opened[0]);
  assert(path.extension() == ".html" && std::filesystem::exists(path));
  std::filesystem::path tmp = std::filesystem::canonical(std::filesystem::temp_directory_path());
  assert(std::filesystem::canonical(path).string().rfind(tmp.string(), 0) == 0);
  std::string html = TestApp::ReadFile(path);
  assert(html == RenderPrintHtml(*ed, PrintOptionsFor(t.Window())));
  assert(html.find("window.print()") != std::string::npos);
  assert(_CodeText(html) == "first\nsecond\n");
  assert(t.app->config.editor.line_numbers && (_LineNumbers(html) == std::vector<int>{1, 2, 3}));

  // Unsaved edits print; the file on disk is left alone.
  ed->is_focused = true;
  ed->cursor_a = ed->cursor_b = {0, 0};
  t.Type("edited ");
  assert(t.Command("workbench.action.print"));
  assert(opened.size() == 2);
  assert(_CodeText(TestApp::ReadFile(_PathFromFileUrl(opened[1]))) == "edited first\nsecond\n");
  assert(TestApp::ReadFile(t.workspace / "main.txt") == "first\nsecond\n");

  // A selection: only it.
  ed->cursor_b = {1, 0};
  ed->cursor_a = {1, 6};
  assert(PrintOptionsFor(t.Window()).selection_only);
  assert(t.Command("workbench.action.print"));
  assert(opened.size() == 3);
  assert(_CodeText(TestApp::ReadFile(_PathFromFileUrl(opened[2]))) == "second");
}
REGISTER_TEST(test_print_command_writes_and_opens);

// With nothing to print (no file open, or a Settings tab in front) both
// commands are disabled: nothing is written and no browser opens.
void test_print_commands_disabled_without_editor()
{
  TestApp t;
  t.Frames(5);
  std::vector<std::string> opened;
  int picks = 0;
  t.app->open_url = [&](const std::string &url) { opened.push_back(url); return true; };
  t.app->pick_save_path = [&](RedactorWindow &, std::string, std::function<void(std::string)> done) {
    picks++;
    done("");
  };

  Editor *front = t.ActiveEditor();
  assert(!front || front->IsSpecialTab());
  CommandContext ctx(t.Window());
  for (const char *id : {"workbench.action.print", "workbench.action.exportHtml"}) {
    const Command *cmd = t.app->commands.Get(id);
    assert(cmd && cmd->is_enabled && !cmd->is_enabled(ctx));
    assert(!t.Command(id));
  }

  assert(t.Command("workbench.action.openSettings"));
  assert(t.FramesUntil([&] { return t.ActiveEditor() && t.ActiveEditor()->is_settings; }));
  assert(!t.Command("workbench.action.print"));
  assert(opened.empty() && picks == 0);
}
REGISTER_TEST(test_print_commands_disabled_without_editor);

// Export as HTML asks where (suggesting the file's name with .html), writes
// the same page there without the print-on-load script, and opens nothing;
// cancelled, it writes nothing.
void test_export_html_command()
{
  TestApp t({{"main.cpp", "int main() { return 0; }\n"}}, "main.cpp");
  Editor *ed = _Open(t);
  std::filesystem::path out = TestTempDir("export") / "out.html";
  std::string suggested, answer = out.string();
  std::vector<std::string> opened;
  t.app->open_url = [&](const std::string &url) { opened.push_back(url); return true; };
  t.app->pick_save_path = [&](RedactorWindow &, std::string name, std::function<void(std::string)> done) {
    suggested = name;
    done(answer);
  };

  assert(t.Command("workbench.action.exportHtml"));
  t.Frames(2);
  assert(suggested == "main.html");
  assert(std::filesystem::exists(out));
  std::string html = TestApp::ReadFile(out);
  PrintOptions expected = PrintOptionsFor(t.Window());
  expected.auto_print = false;
  assert(html == RenderPrintHtml(*ed, expected));
  assert(html.find("<script") == std::string::npos);
  assert(_CodeText(html) == "int main() { return 0; }\n");
  assert(opened.empty());

  std::filesystem::remove(out);
  answer = "";
  assert(t.Command("workbench.action.exportHtml"));
  t.Frames(2);
  assert(!std::filesystem::exists(out));
}
REGISTER_TEST(test_export_html_command);

// Print is Ctrl+Alt+P, a key nothing else has (Ctrl+P is Quick Open), and
// both commands are in the File menu.
void test_print_shortcut_and_menu()
{
  TestApp t({{"a.txt", "x\n"}}, "a.txt");
  _Open(t);
  Keymap &keys = t.Window().keymap;
  assert(keys.ShortcutText("workbench.action.print") == "Ctrl+Alt+P");
  assert(keys.ShortcutText("workbench.action.exportHtml").empty());
  KeySequence print_keys = *ParseKeySequence("Ctrl+Alt+P");
  int bound = 0;
  for (const Keymap::Binding &b : keys.bindings) if (b.keys == print_keys) bound++;
  assert(bound == 1);

  const Command *print = t.app->commands.Get("workbench.action.print");
  const Command *export_html = t.app->commands.Get("workbench.action.exportHtml");
  assert(print && print->category == "File" && print->title == "Print...");
  assert(export_html && export_html->category == "File" && export_html->title == "Export as HTML...");

  CommandContext ctx(t.Window());
  auto sections = BuildDefaultMenuBar(t.app->commands, keys, ctx, 1);
  assert(sections[0].title == "File");
  bool has_print = false, has_export = false;
  for (const DropdownItem &item : sections[0].items) {
    if (item.command_id == "workbench.action.print") has_print = item.enabled && item.shortcut == "Ctrl+Alt+P";
    if (item.command_id == "workbench.action.exportHtml") has_export = item.enabled;
  }
  assert(has_print && has_export);
}
REGISTER_TEST(test_print_shortcut_and_menu);
