#include "benchmark_runner.hpp"
#include "TextEngine/Buffer.hpp"
#include "Ext/HighlightScopes.hpp"
#include "Ext/Treesitter.hpp"
#include "TextEngine/TextEdit.hpp"
#include "cJSON.h"
#include "UI/Builder.hpp"
#include "UI/Layout.hpp"
#include "UI/Markdown.hpp"
#include "Gfx/ResourcePack.hpp"
#include "Gfx/Graphics.hpp"
#include "Terminal/TerminalUI.hpp"
#include <SDL3_ttf/SDL_ttf.h>
#include <cassert>

// 1. Buffer Sequential Insertion Benchmark
BENCHMARK(Buffer_Insertion_10k_Lines)
{
  const int lines_to_insert = 10000;
  std::string line = "const char* message = \"Hello, high-performance Redactor editor!\";\n";
  size_t total_bytes = lines_to_insert * line.size();

  while (state.KeepRunning()) {
    Buffer buf;
    for (int i = 0; i < lines_to_insert; i++) {
      buf.Insert(buf.GetEndCursor(), line);
    }
  }

  double total_sec = state.TotalSeconds();
  if (total_sec > 0.0) {
    double mb = (double)(total_bytes * state.Iterations()) / (1024.0 * 1024.0);
    state.SetThroughput(mb / total_sec, "MB/s");
  }
}

// 2. TreeSitter Highlight Tokenization Benchmark
BENCHMARK(Treesitter_Cpp_Parse)
{
  HighlightScopes hl;
  hl.Register("editor.scope.keyword", {0xFF0000FF});
  hl.Register("editor.scope.type", {0x00FF00FF});
  hl.Register("editor.scope.function", {0x0000FFFF});

  std::string cpp_code =
    "#include <vector>\n"
    "#include <string>\n"
    "struct Item { int id; std::string name; };\n"
    "void process(std::vector<Item> &items) {\n"
    "    for (auto &it : items) {\n"
    "        if (it.id > 0) it.name += \"_processed\";\n"
    "    }\n"
    "}\n";

  Buffer buf;
  for (int i = 0; i < 500; i++) {
    buf.Insert(buf.GetEndCursor(), cpp_code);
  }

  while (state.KeepRunning()) {
    TreeSitter ts(TreeSitter::Language::CPP);
    ts.Reparse(hl, buf);
  }

  double total_sec = state.TotalSeconds();
  if (total_sec > 0.0) {
    double total_lines = (double)buf.lines.size() * state.Iterations();
    state.SetThroughput(total_lines / total_sec, "lines/s");
  }
}

// 3. TreeSitter Incremental Keystroke Edit Benchmark
BENCHMARK_WITH_CONFIG(Treesitter_Cpp_Edit, 15, 2)
{
  HighlightScopes hl;
  hl.Register("editor.scope.keyword", {0xFF0000FF});
  hl.Register("editor.scope.type", {0x00FF00FF});
  hl.Register("editor.scope.function", {0x0000FFFF});

  std::string cpp_code =
    "#include <vector>\n"
    "#include <string>\n"
    "struct Item { int id; std::string name; };\n"
    "void process(std::vector<Item> &items) {\n"
    "    for (auto &it : items) {\n"
    "        if (it.id > 0) it.name += \"_processed\";\n"
    "    }\n"
    "}\n";

  const int keystrokes = 100;

  while (state.KeepRunning()) {
    state.PauseTiming();
    Buffer buf;
    for (int i = 0; i < 500; i++) {
      buf.Insert(buf.GetEndCursor(), cpp_code);
    }
    TreeSitter ts(TreeSitter::Language::CPP);
    ts.Reparse(hl, buf);
    BufferCurs at = {(int)buf.lines.size() / 2, 0};
    state.ResumeTiming();

    for (int i = 0; i < keystrokes; i++) {
      BufferCurs end = buf.Insert(at, "x");
      ts.Edit(hl, buf, TextEdit{.kind = TextEdit::Kind::INSERT, .range = {at, end}, .value = "x"});
      at = end;
    }
  }

  double total_sec = state.TotalSeconds();
  if (total_sec > 0.0) {
    state.SetThroughput((double)(keystrokes * state.Iterations()) / total_sec, "edits/s");
  }
}

// 4. JSON-RPC Serialization Benchmark
BENCHMARK_WITH_CONFIG(JsonRpc_Serialization_50k, 5, 1)
{
  const int ops = 50000;
  while (state.KeepRunning()) {
    for (int i = 0; i < ops; i++) {
      cJSON *root = cJSON_CreateObject();
      cJSON_AddNumberToObject(root, "seq", i);
      cJSON_AddStringToObject(root, "type", "request");
      cJSON_AddStringToObject(root, "command", "stackTrace");
      char *str = cJSON_PrintUnformatted(root);
      free(str);
      cJSON_Delete(root);
    }
  }

  double total_sec = state.TotalSeconds();
  if (total_sec > 0.0) {
    state.SetThroughput((double)(ops * state.Iterations()) / total_sec, "ops/s");
  }
}

// 5. Markdown Document Benchmarks: a long document parsed and laid out, as the
// markdown preview does each frame.

// Sections of a heading, a paragraph, a list, a code block and a table, until
// the document has `lines` lines.
static std::string MakeMarkdownBenchDoc(int lines)
{
  std::string doc;
  int count = 0;
  for (int section = 1; count < lines; section++) {
    std::string n = std::to_string(section);
    doc += "## Section " + n + "\n\n"
           "A paragraph with **bold**, *italic*, `code` and a [link](https://example.com/" + n + ") "
           "that wraps over a few words so the layout has to break it into several rows at this width.\n\n"
           "- item one with `src/main.cpp:" + n + "`\n"
           "- item two with ~~struck~~ text\n"
           "  - nested item\n\n"
           "```cpp\nint value" + n + " = " + n + ";\nreturn value" + n + ";\n```\n\n"
           "| name | count |\n|---|---|\n| row " + n + " | " + n + " |\n\n";
    count += 22;
  }
  return doc;
}

// Parse and lay out (no UI frame, fixed-width measure): the cost of a document
// on its own.
static void BenchMarkdownParseLayout(BenchmarkState &state, int lines)
{
  std::string source = MakeMarkdownBenchDoc(lines);
  auto measure = [](U8 /*style*/, std::string_view text) -> F32 { return (F32)text.size() * 8; };
  MdLineHeights heights;
  size_t total = 0;
  while (state.KeepRunning()) {
    MdDoc doc = MdParse(source);
    std::vector<MdLine> laid = MdLayoutDoc(doc, 600, measure);
    MdStack stack = MdStackLines(laid, heights);
    total += laid.size() + (size_t)stack.total;
  }
  if (total == 0) state.SetMetric("empty", 1);
  double total_sec = state.TotalSeconds();
  if (total_sec > 0.0) {
    state.SetThroughput((double)(lines * state.Iterations()) / total_sec, "lines/s");
  }
}

// A UI frame that shows the document in a column, laid out with the real fonts.
// Each iteration is one frame with an unchanged source.
static void BenchMarkdownFrame(BenchmarkState &state, int lines)
{
  assert(TTF_Init());
  ResLoader loader = ResLoader::Create();
  for (const char *id : {"font.ui", "font.ui.bold", "font.ui.italic", "font.ui.code",
                         "font.ui.h1", "font.ui.h2", "font.ui.h3"}) {
    loader.AddFont(id, "assets/uifont.ttf", 20);
  }
  loader.Load(nullptr);
  ResourcePack &res = loader.pack;

  std::string source = MakeMarkdownBenchDoc(lines);
  FocusManager focus = FocusManager::Create();
  size_t total = 0;
  while (state.KeepRunning()) {
    UiBuilder ui = UiBuilder::BeginRoot(&focus, &res, 800.0f, 600.0f);
    ui.BeginColumn();
    ui.SetDims(ui.DimProp(1), ui.DimProp(1));
    ui.Markdown(source, 0xDDDDDDFF);
    ui.End();
    ui.End();
    UiBuilderResult built = ui.Leak();
    LayoutResult layout;
    Layout(&built, &focus, 1.0f, &layout);
    total += layout.md_lines.size();
  }
  if (total == 0) state.SetMetric("empty", 1);
  double total_sec = state.TotalSeconds();
  if (total_sec > 0.0) {
    state.SetThroughput((double)(lines * state.Iterations()) / total_sec, "lines/s");
  }
}

BENCHMARK_WITH_CONFIG(Markdown_Parse_Layout_5k_Lines, 20, 2)
{
  BenchMarkdownParseLayout(state, 5000);
}

BENCHMARK_WITH_CONFIG(Markdown_Parse_Layout_20k_Lines, 5, 1)
{
  BenchMarkdownParseLayout(state, 20000);
}

BENCHMARK_WITH_CONFIG(Markdown_Frame_5k_Lines, 20, 2)
{
  BenchMarkdownFrame(state, 5000);
}

BENCHMARK_WITH_CONFIG(Markdown_Frame_20k_Lines, 5, 1)
{
  BenchMarkdownFrame(state, 20000);
}

// One frame of a full terminal (200x60 of coloured compiler-like output):
// TerminalUI::Draw building its draw commands, before the renderer.
static void BenchTerminalDraw(BenchmarkState &state, const char *search_query, int lines = 80)
{
  assert(TTF_Init());
  ResLoader loader = ResLoader::Create();
  loader.AddFont("font.code", "assets/d2coding.ttf", 20);
  loader.Load(nullptr);
  ResourcePack &res = loader.pack;

  TerminalUI term(nullptr, "bench", TermColorscheme{}, 200, 60);
  term.SetViewport({0, 0, 2000, 1400}, res);
  std::string out;
  for (int i = 0; i < lines; i++) {
    out += "\x1b[1;31merror\x1b[0m: src/Terminal/VtWindow.cpp:" + std::to_string(i) +
           ": \x1b[32mexpected\x1b[0m ';' after \x1b[38;5;208mexpression\x1b[0m, see https://example.com/e" +
           std::to_string(i) + " for more \x1b[7mdetails\x1b[0m\r\n";
  }
  term.m_vt.Write({(U8 *)out.data(), out.size()});
  if (search_query) {
    term.search_open = true;
    term.search_query = search_query;
    term.UpdateSearchMatches();
  }

  size_t commands = 0;
  while (state.KeepRunning()) {
    GfxBuffer buf;
    GfxBuilder gfx = GfxBuilder::Begin(&buf);
    term.Draw(res, gfx);
    commands += buf.commands.size();
  }
  state.SetMetric("commands_per_frame", (double)commands / std::max(1, state.Iterations()));
}

BENCHMARK_WITH_CONFIG(Terminal_Draw_200x60, 50, 5)
{
  BenchTerminalDraw(state, nullptr);
}

BENCHMARK_WITH_CONFIG(Terminal_Draw_200x60_Search, 50, 5)
{
  BenchTerminalDraw(state, "expected");
}

// A search for a common letter: thousands of matches on screen.
BENCHMARK_WITH_CONFIG(Terminal_Draw_200x60_Search_Many, 20, 2)
{
  BenchTerminalDraw(state, "e");
}

// The same with 3000 lines of scrollback to search through.
BENCHMARK_WITH_CONFIG(Terminal_Draw_200x60_Search_Many_Scrollback, 10, 1)
{
  BenchTerminalDraw(state, "e", 3000);
}
