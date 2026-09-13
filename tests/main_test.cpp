#include "test_common.hpp"
#include "TextEngine/Buffer.hpp"
#include "Ext/HighlightScopes.hpp"
#include "Ext/Treesitter.hpp"
#include "cJSON.h"
#include <iostream>
#include <string>
#include <vector>
#include <chrono>
#include <algorithm>

#if defined(__has_feature)
#  if __has_feature(address_sanitizer)
#    define REDACTOR_HAS_ASAN 1
#  endif
#elif defined(__SANITIZE_ADDRESS__)
#  define REDACTOR_HAS_ASAN 1
#endif

#ifdef REDACTOR_HAS_ASAN
// The prebuilt onnxruntime shared library keeps a small amount of internal
// global state alive for the life of the process (observed: 64 bytes across
// 2 allocations from inside libonnxruntime.so.1 itself, unrelated to our
// Ort::Env lifetime, which is already RAII-managed in EmbeddingEngine). We
// don't control that binary's source, so suppress it rather than treat it
// as a real leak.
extern "C" const char *__lsan_default_suppressions()
{
  return "leak:libonnxruntime.so\n";
}
#endif

static void RunBenchmarks()
{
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
  }
  std::cout << "==================================================\n";
}

int main(int argc, char **argv)
{
  std::string filter = "";
  bool list_only = false;
  bool run_benchmarks = false;

  for (int i = 1; i < argc; ++i) {
    std::string_view arg(argv[i]);
    if (arg == "--help" || arg == "-h") {
      std::cout << "Redactor Unit Test Runner\n"
                << "Usage: " << argv[0] << " [options]\n\n"
                << "Options:\n"
                << "  --test=<filter>    Run tests matching substring\n"
                << "  --list             List all registered test cases\n"
                << "  --benchmark        Run performance microbenchmarks\n"
                << "  --help, -h         Show this help message\n";
      return 0;
    } else if (arg == "--list") {
      list_only = true;
    } else if (arg == "--benchmark") {
      run_benchmarks = true;
    } else if (arg.rfind("--test=", 0) == 0) {
      filter = arg.substr(7);
    } else if (!arg.empty() && arg[0] != '-') {
      filter = arg;
    }
  }

  if (run_benchmarks) {
    RunBenchmarks();
    return 0;
  }

  const auto &tests = TestRegistry::Instance().GetTests();

  if (list_only) {
    std::cout << "Registered tests (" << tests.size() << " total):\n";
    for (const auto &t : tests) {
      std::cout << "  - " << t.name << "\n";
    }
    return 0;
  }

  int passed = 0;
  int failed = 0;
  int skipped = 0;

  auto total_start = std::chrono::high_resolution_clock::now();

  std::cout << "==================================================\n";
  std::cout << "Running Redactor Unit Tests";
  if (!filter.empty()) {
    std::cout << " (filter: \"" << filter << "\")";
  }
  std::cout << "\n==================================================\n";

  for (const auto &test : tests) {
    if (!filter.empty() && test.name.find(filter) == std::string::npos) {
      skipped++;
      continue;
    }

    auto start = std::chrono::high_resolution_clock::now();
    try {
      test.func();
      auto end = std::chrono::high_resolution_clock::now();
      double ms = std::chrono::duration<double, std::milli>(end - start).count();
      std::cout << "[ PASS ] " << test.name << " (" << ms << " ms)\n";
      passed++;
    } catch (const std::exception &e) {
      auto end = std::chrono::high_resolution_clock::now();
      double ms = std::chrono::duration<double, std::milli>(end - start).count();
      std::cerr << "[ FAIL ] " << test.name << " (" << ms << " ms): " << e.what() << "\n";
      failed++;
    } catch (...) {
      auto end = std::chrono::high_resolution_clock::now();
      double ms = std::chrono::duration<double, std::milli>(end - start).count();
      std::cerr << "[ FAIL ] " << test.name << " (" << ms << " ms): Unknown exception thrown\n";
      failed++;
    }
  }

  auto total_end = std::chrono::high_resolution_clock::now();
  double total_ms = std::chrono::duration<double, std::milli>(total_end - total_start).count();

  std::cout << "==================================================\n";
  std::cout << "Test Summary: " << passed << " passed, " << failed << " failed, " << skipped << " skipped in " << total_ms << " ms\n";
  if (failed == 0) {
    std::cout << "ALL TESTS PASSED SUCCESSFULLY!\n";
    std::cout << "==================================================\n";
    return 0;
  } else {
    std::cerr << "TEST RUN FAILED!\n";
    std::cout << "==================================================\n";
    return 1;
  }
}
