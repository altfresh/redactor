#include "test_common.hpp"
#include "test_runner.hpp"
#include "benchmark_runner.hpp"
#include <iostream>
#include <string>
#include <string_view>

int main(int argc, char **argv)
{
  BenchmarkOptions bench_opts;
  bool run_benchmarks = false;

  for (int i = 1; i < argc; ++i) {
    std::string_view arg(argv[i]);
    if (arg == "--benchmark") {
      run_benchmarks = true;
    } else if (arg.rfind("--benchmark=", 0) == 0) {
      run_benchmarks = true;
      bench_opts.filter = arg.substr(12);
    } else if (arg == "--benchmark-list") {
      run_benchmarks = true;
      bench_opts.list_only = true;
    } else if (arg.rfind("--benchmark-output=", 0) == 0) {
      bench_opts.json_output_path = arg.substr(19);
    } else if (arg.rfind("--benchmark-iterations=", 0) == 0) {
      bench_opts.override_iterations = std::stoi(std::string(arg.substr(23)));
    }
  }

  if (run_benchmarks) {
    return RunBenchmarks(bench_opts);
  }

  return RunTests(argc, argv);
}
