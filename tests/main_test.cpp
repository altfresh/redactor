#include "test_common.hpp"
#include <iostream>
#include <string>
#include <vector>
#include <chrono>
#include <algorithm>

int main(int argc, char **argv)
{
  std::string filter = "";
  bool list_only = false;

  for (int i = 1; i < argc; ++i) {
    std::string_view arg(argv[i]);
    if (arg == "--help" || arg == "-h") {
      std::cout << "Redactor Unit Test Runner\n"
                << "Usage: " << argv[0] << " [options]\n\n"
                << "Options:\n"
                << "  --test=<filter>    Run tests matching substring\n"
                << "  --list             List all registered test cases\n"
                << "  --help, -h         Show this help message\n";
      return 0;
    } else if (arg == "--list") {
      list_only = true;
    } else if (arg.rfind("--test=", 0) == 0) {
      filter = arg.substr(7);
    } else if (!arg.empty() && arg[0] != '-') {
      filter = arg;
    }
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
