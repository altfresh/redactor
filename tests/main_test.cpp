#include "test_common.hpp"
#include "test_runner.hpp"
#include "TextEngine/Buffer.hpp"
#include "Ext/HighlightScopes.hpp"
#include "Ext/Treesitter.hpp"
#include "TextEngine/TextEdit.hpp"
#include "cJSON.h"
#include <iostream>
#include <string>
#include <vector>
#include <chrono>
#include <algorithm>

static void RunBenchmarks(const std::string &json_output_path = "")
{
  cJSON *results = cJSON_CreateObject();

  std::cout << "\n==================================================\n";
  std::cout << "Running Redactor Performance Benchmarks\n";
  std::cout << "==================================================\n";

  // 1. Buffer Sequential Insertion Benchmark
  {
    Buffer buf;
    const int lines_to_insert = 10000;
    std::string line = "const char* message = \"Hello, high-performance Redactor editor!\";\n";
    size_t total_bytes = lines_to_insert * line.size();

    auto t0 = std::chrono::high_resolution_clock::now();
    for (int i = 0; i < lines_to_insert; i++) {
      buf.Insert(buf.GetEndCursor(), line);
    }
    auto t1 = std::chrono::high_resolution_clock::now();
    double sec = std::chrono::duration<double>(t1 - t0).count();
    double mb = (double)total_bytes / (1024.0 * 1024.0);
    double throughput = mb / sec;

    std::cout << "[ BENCH ] Buffer Insertion (10,000 lines): "
              << sec * 1000.0 << " ms (" << throughput << " MB/s)\n";

    cJSON *entry = cJSON_CreateObject();
    cJSON_AddNumberToObject(entry, "ms", sec * 1000.0);
    cJSON_AddNumberToObject(entry, "throughput_mb_s", throughput);
    cJSON_AddItemToObject(results, "buffer_insertion", entry);
  }

  // 2. TreeSitter Highlight Tokenization Benchmark
  {
    HighlightScopes hl;
    hl.Register("editor.scope.keyword", {0xFF0000FF});
    hl.Register("editor.scope.type", {0x00FF00FF});
    hl.Register("editor.scope.function", {0x0000FFFF});

    TreeSitter ts(TreeSitter::Language::CPP);
    Buffer buf;
    std::string cpp_code =
      "#include <vector>\n"
      "#include <string>\n"
      "struct Item { int id; std::string name; };\n"
      "void process(std::vector<Item> &items) {\n"
      "    for (auto &it : items) {\n"
      "        if (it.id > 0) it.name += \"_processed\";\n"
      "    }\n"
      "}\n";

    for (int i = 0; i < 500; i++) {
      buf.Insert(buf.GetEndCursor(), cpp_code);
    }

    auto t0 = std::chrono::high_resolution_clock::now();
    ts.Reparse(hl, buf);
    auto t1 = std::chrono::high_resolution_clock::now();
    double sec = std::chrono::duration<double>(t1 - t0).count();
    double lines_per_sec = (double)buf.lines.size() / sec;

    std::cout << "[ BENCH ] TreeSitter C++ Parse (" << buf.lines.size() << " lines): "
              << sec * 1000.0 << " ms (" << (long)lines_per_sec << " lines/sec)\n";

    cJSON *entry = cJSON_CreateObject();
    cJSON_AddNumberToObject(entry, "ms", sec * 1000.0);
    cJSON_AddNumberToObject(entry, "lines_per_sec", lines_per_sec);
    cJSON_AddItemToObject(results, "treesitter_cpp_parse", entry);

    // Typing into the middle of the same file: each keystroke is one Edit,
    // which re-parses incrementally and re-tokenizes.
    const int keystrokes = 200;
    BufferCurs at = {(int)buf.lines.size() / 2, 0};
    auto t2 = std::chrono::high_resolution_clock::now();
    for (int i = 0; i < keystrokes; i++) {
      BufferCurs end = buf.Insert(at, "x");
      ts.Edit(hl, buf, TextEdit{.kind = TextEdit::Kind::INSERT, .range = {at, end}, .value = "x"});
      at = end;
    }
    auto t3 = std::chrono::high_resolution_clock::now();
    double edit_ms = std::chrono::duration<double>(t3 - t2).count() * 1000.0 / keystrokes;

    std::cout << "[ BENCH ] TreeSitter C++ Edit (" << buf.lines.size() << " lines): "
              << edit_ms << " ms per keystroke\n";

    cJSON *edit_entry = cJSON_CreateObject();
    cJSON_AddNumberToObject(edit_entry, "ms_per_edit", edit_ms);
    cJSON_AddItemToObject(results, "treesitter_cpp_edit", edit_entry);
  }

  // 3. JSON Serialization Benchmark
  {
    const int ops = 50000;
    auto t0 = std::chrono::high_resolution_clock::now();
    for (int i = 0; i < ops; i++) {
      cJSON *root = cJSON_CreateObject();
      cJSON_AddNumberToObject(root, "seq", i);
      cJSON_AddStringToObject(root, "type", "request");
      cJSON_AddStringToObject(root, "command", "stackTrace");
      char *str = cJSON_PrintUnformatted(root);
      free(str);
      cJSON_Delete(root);
    }
    auto t1 = std::chrono::high_resolution_clock::now();
    double sec = std::chrono::duration<double>(t1 - t0).count();
    double ops_sec = (double)ops / sec;

    std::cout << "[ BENCH ] JSON-RPC Serialization (50,000 ops): "
              << sec * 1000.0 << " ms (" << (long)ops_sec << " ops/sec)\n";

    cJSON *entry = cJSON_CreateObject();
    cJSON_AddNumberToObject(entry, "ms", sec * 1000.0);
    cJSON_AddNumberToObject(entry, "ops_per_sec", ops_sec);
    cJSON_AddItemToObject(results, "json_serialization", entry);
  }
  std::cout << "==================================================\n";

  if (!json_output_path.empty()) {
    char *serialized = cJSON_Print(results);
    FILE *f = fopen(json_output_path.c_str(), "w");
    if (f) {
      fputs(serialized, f);
      fclose(f);
    }
    free(serialized);
  }
  cJSON_Delete(results);
}

int main(int argc, char **argv)
{
  std::string benchmark_output;
  bool run_benchmarks = false;
  for (int i = 1; i < argc; ++i) {
    std::string_view arg(argv[i]);
    if (arg == "--benchmark") {
      run_benchmarks = true;
    } else if (arg.rfind("--benchmark-output=", 0) == 0) {
      benchmark_output = arg.substr(19);
    }
  }
  if (run_benchmarks) {
    RunBenchmarks(benchmark_output);
    return 0;
  }
  return RunTests(argc, argv);
}
