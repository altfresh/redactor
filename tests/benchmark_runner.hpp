#pragma once

#include <string>
#include <vector>
#include <functional>
#include <map>
#include <chrono>
#include <algorithm>
#include <cmath>
#include <cstdint>

struct BenchmarkResult {
  std::string name;
  int iterations = 0;
  double total_ms = 0.0;
  double mean_ms = 0.0;
  double min_ms = 0.0;
  double max_ms = 0.0;
  double p50_ms = 0.0;
  double p90_ms = 0.0;
  double p95_ms = 0.0;
  double p99_ms = 0.0;
  double stddev_ms = 0.0;
  double throughput_value = 0.0;
  std::string throughput_unit;
  std::map<std::string, double> custom_metrics;
};

class BenchmarkState {
public:
  using Clock = std::chrono::high_resolution_clock;
  using TimePoint = Clock::time_point;

  explicit BenchmarkState(int target_iterations = 10);

  // Iteration loop control: returns true while target iterations not reached.
  // Measures the duration between KeepRunning() invocations.
  bool KeepRunning();

  // Pauses timing for setup/teardown steps within an iteration
  void PauseTiming();
  void ResumeTiming();

  // Manual timer controls for custom loops
  void StartTimer();
  void StopTimer();

  // Record an explicit iteration time in milliseconds
  void RecordIterationMs(double ms);

  // Metrics
  void SetThroughput(double value, const std::string &unit);
  void SetMetric(const std::string &key, double value);

  int TargetIterations() const { return target_iterations_; }
  int Iterations() const { return current_iteration_; }
  const std::vector<double> &IterationTimesMs() const { return iteration_times_ms_; }

  double TotalMs() const;
  double TotalSeconds() const;

  BenchmarkResult ComputeResult(const std::string &name) const;

private:
  int target_iterations_ = 10;
  int current_iteration_ = 0;
  bool running_ = false;
  bool paused_ = false;

  TimePoint iter_start_;
  TimePoint pause_start_;
  double paused_duration_ms_ = 0.0;

  std::vector<double> iteration_times_ms_;
  double throughput_value_ = 0.0;
  std::string throughput_unit_;
  std::map<std::string, double> custom_metrics_;
};

struct BenchmarkDefinition {
  std::string name;
  std::function<void(BenchmarkState&)> func;
  int default_iterations = 10;
  int warmup_iterations = 2;
};

class BenchmarkRegistry {
public:
  static BenchmarkRegistry &Instance();

  void Register(BenchmarkDefinition def);
  const std::vector<BenchmarkDefinition> &GetBenchmarks() const { return benchmarks_; }

  const BenchmarkDefinition *Find(const std::string &name) const;
  void Clear();

private:
  std::vector<BenchmarkDefinition> benchmarks_;
};

struct BenchmarkRegistrar {
  BenchmarkRegistrar(const std::string &name,
                     std::function<void(BenchmarkState&)> func,
                     int default_iterations = 10,
                     int warmup_iterations = 2);
};

#define BENCHMARK(name) \
  static void _bench_func_##name(BenchmarkState &state); \
  static BenchmarkRegistrar _bench_reg_##name(#name, _bench_func_##name); \
  static void _bench_func_##name(BenchmarkState &state)

#define BENCHMARK_WITH_CONFIG(name, iters, warmup) \
  static void _bench_func_##name(BenchmarkState &state); \
  static BenchmarkRegistrar _bench_reg_##name(#name, _bench_func_##name, iters, warmup); \
  static void _bench_func_##name(BenchmarkState &state)

struct BenchmarkOptions {
  std::string filter;
  std::string json_output_path;
  int override_iterations = 0;
  bool list_only = false;
  bool verbose = false;
};

// Runs all registered benchmarks matching options.filter.
// Returns 0 on success.
int RunBenchmarks(const BenchmarkOptions &options);
