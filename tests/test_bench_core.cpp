#include "benchmark_runner.hpp"
#include "TextEngine/Buffer.hpp"
#include "Ext/HighlightScopes.hpp"
#include "Ext/Treesitter.hpp"
#include "TextEngine/TextEdit.hpp"
#include "cJSON.h"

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
