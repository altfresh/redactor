#include "benchmark_runner.hpp"
#include "cJSON.h"
#include <iostream>
#include <iomanip>
#include <sstream>
#include <ctime>

// --- BenchmarkState ---

BenchmarkState::BenchmarkState(int target_iterations)
  : target_iterations_(target_iterations > 0 ? target_iterations : 1)
{
  iteration_times_ms_.reserve(target_iterations_);
}

bool BenchmarkState::KeepRunning()
{
  TimePoint now = Clock::now();
  if (running_) {
    double elapsed_ms = std::chrono::duration<double, std::milli>(now - iter_start_).count() - paused_duration_ms_;
    if (elapsed_ms < 0.0) elapsed_ms = 0.0;
    iteration_times_ms_.push_back(elapsed_ms);
    paused_duration_ms_ = 0.0;
    current_iteration_++;
  } else {
    running_ = true;
    current_iteration_ = 0;
    iteration_times_ms_.clear();
  }

  if (current_iteration_ >= target_iterations_) {
    running_ = false;
    return false;
  }

  paused_ = false;
  iter_start_ = Clock::now();
  return true;
}

void BenchmarkState::PauseTiming()
{
  if (running_ && !paused_) {
    paused_ = true;
    pause_start_ = Clock::now();
  }
}

void BenchmarkState::ResumeTiming()
{
  if (running_ && paused_) {
    paused_ = false;
    paused_duration_ms_ += std::chrono::duration<double, std::milli>(Clock::now() - pause_start_).count();
  }
}

void BenchmarkState::StartTimer()
{
  iter_start_ = Clock::now();
  paused_duration_ms_ = 0.0;
  running_ = true;
  paused_ = false;
}

void BenchmarkState::StopTimer()
{
  if (running_) {
    TimePoint now = Clock::now();
    double elapsed_ms = std::chrono::duration<double, std::milli>(now - iter_start_).count() - paused_duration_ms_;
    if (elapsed_ms < 0.0) elapsed_ms = 0.0;
    iteration_times_ms_.push_back(elapsed_ms);
    running_ = false;
    current_iteration_++;
  }
}

void BenchmarkState::RecordIterationMs(double ms)
{
  if (ms < 0.0) ms = 0.0;
  iteration_times_ms_.push_back(ms);
  current_iteration_++;
}

void BenchmarkState::SetThroughput(double value, const std::string &unit)
{
  throughput_value_ = value;
  throughput_unit_ = unit;
}

void BenchmarkState::SetMetric(const std::string &key, double value)
{
  custom_metrics_[key] = value;
}

double BenchmarkState::TotalMs() const
{
  double total = 0.0;
  for (double t : iteration_times_ms_) total += t;
  return total;
}

double BenchmarkState::TotalSeconds() const
{
  return TotalMs() / 1000.0;
}

BenchmarkResult BenchmarkState::ComputeResult(const std::string &name) const
{
  BenchmarkResult res;
  res.name = name;
  res.iterations = (int)iteration_times_ms_.size();
  res.throughput_value = throughput_value_;
  res.throughput_unit = throughput_unit_;
  res.custom_metrics = custom_metrics_;

  if (iteration_times_ms_.empty()) return res;

  std::vector<double> sorted = iteration_times_ms_;
  std::sort(sorted.begin(), sorted.end());

  double sum = 0.0;
  for (double t : sorted) sum += t;
  res.total_ms = sum;
  res.mean_ms = sum / sorted.size();
  res.min_ms = sorted.front();
  res.max_ms = sorted.back();

  // Standard deviation
  double variance = 0.0;
  for (double t : sorted) {
    double diff = t - res.mean_ms;
    variance += diff * diff;
  }
  res.stddev_ms = std::sqrt(variance / sorted.size());

  // Percentiles (linear interpolation)
  auto get_percentile = [&](double pct) -> double {
    if (sorted.empty()) return 0.0;
    if (sorted.size() == 1) return sorted[0];
    double idx = pct * (sorted.size() - 1);
    size_t lower = (size_t)idx;
    size_t upper = lower + 1;
    if (upper >= sorted.size()) return sorted.back();
    double weight = idx - lower;
    return sorted[lower] * (1.0 - weight) + sorted[upper] * weight;
  };

  res.p50_ms = get_percentile(0.50);
  res.p90_ms = get_percentile(0.90);
  res.p95_ms = get_percentile(0.95);
  res.p99_ms = get_percentile(0.99);

  return res;
}

// --- BenchmarkRegistry ---

BenchmarkRegistry &BenchmarkRegistry::Instance()
{
  static BenchmarkRegistry instance;
  return instance;
}

void BenchmarkRegistry::Register(BenchmarkDefinition def)
{
  benchmarks_.push_back(std::move(def));
}

const BenchmarkDefinition *BenchmarkRegistry::Find(const std::string &name) const
{
  for (const auto &b : benchmarks_) {
    if (b.name == name) return &b;
  }
  return nullptr;
}

void BenchmarkRegistry::Clear()
{
  benchmarks_.clear();
}

BenchmarkRegistrar::BenchmarkRegistrar(const std::string &name,
                                     std::function<void(BenchmarkState&)> func,
                                     int default_iterations,
                                     int warmup_iterations)
{
  BenchmarkRegistry::Instance().Register({name, std::move(func), default_iterations, warmup_iterations});
}

// --- RunBenchmarks ---

static std::string FormatThroughput(double value, const std::string &unit)
{
  if (value <= 0.0 || unit.empty()) return "-";

  std::ostringstream ss;
  if (value >= 1000000.0) {
    ss << std::fixed << std::setprecision(2) << (value / 1000000.0) << "M " << unit;
  } else if (value >= 1000.0) {
    ss << std::fixed << std::setprecision(1) << (value / 1000.0) << "K " << unit;
  } else {
    ss << std::fixed << std::setprecision(2) << value << " " << unit;
  }
  return ss.str();
}

int RunBenchmarks(const BenchmarkOptions &options)
{
  const auto &all_benchmarks = BenchmarkRegistry::Instance().GetBenchmarks();

  if (options.list_only) {
    std::cout << "Available benchmarks (" << all_benchmarks.size() << " total):\n";
    for (const auto &b : all_benchmarks) {
      if (options.filter.empty() || b.name.find(options.filter) != std::string::npos) {
        std::cout << "  - " << b.name << "\n";
      }
    }
    return 0;
  }

  std::vector<const BenchmarkDefinition *> matching;
  for (const auto &b : all_benchmarks) {
    if (options.filter.empty() || b.name.find(options.filter) != std::string::npos) {
      matching.push_back(&b);
    }
  }

  if (matching.empty()) {
    std::cout << "No benchmarks matched filter: \"" << options.filter << "\"\n";
    return 0;
  }

  std::cout << "\n========================================================================================================================\n";
  std::cout << "                                               Redactor Benchmark Suite\n";
  std::cout << "========================================================================================================================\n";
  std::cout << std::left << std::setw(36) << " Benchmark Name"
            << " | " << std::right << std::setw(4) << "Iter"
            << " | " << std::setw(11) << "Mean (ms)"
            << " | " << std::setw(11) << "Min (ms)"
            << " | " << std::setw(11) << "Max (ms)"
            << " | " << std::setw(11) << "p95 (ms)"
            << " | " << std::left << std::setw(18) << "Throughput"
            << "\n";
  std::cout << "-------------------------------------+------+-------------+-------------+-------------+-------------+-------------------\n";

  std::vector<BenchmarkResult> results;
  results.reserve(matching.size());

  auto total_start = std::chrono::high_resolution_clock::now();

  for (const auto *def : matching) {
    int iters = options.override_iterations > 0 ? options.override_iterations : def->default_iterations;
    if (iters <= 0) iters = 1;

    // Warmup
    if (def->warmup_iterations > 0) {
      BenchmarkState warmup_state(def->warmup_iterations);
      def->func(warmup_state);
    }

    // Measured run
    BenchmarkState state(iters);
    def->func(state);
    BenchmarkResult res = state.ComputeResult(def->name);
    results.push_back(res);

    std::string tp_str = FormatThroughput(res.throughput_value, res.throughput_unit);

    std::cout << " " << std::left << std::setw(35) << res.name
              << " | " << std::right << std::setw(4) << res.iterations
              << " | " << std::setw(11) << std::fixed << std::setprecision(3) << res.mean_ms
              << " | " << std::setw(11) << std::fixed << std::setprecision(3) << res.min_ms
              << " | " << std::setw(11) << std::fixed << std::setprecision(3) << res.max_ms
              << " | " << std::setw(11) << std::fixed << std::setprecision(3) << res.p95_ms
              << " | " << std::left << std::setw(18) << tp_str
              << "\n";
    std::cout.flush();
  }

  auto total_end = std::chrono::high_resolution_clock::now();
  double total_time_sec = std::chrono::duration<double>(total_end - total_start).count();

  std::cout << "========================================================================================================================\n";
  std::cout << " Ran " << results.size() << " benchmarks in "
            << std::fixed << std::setprecision(2) << total_time_sec << " s\n\n";

  // JSON output export
  if (!options.json_output_path.empty()) {
    cJSON *root = cJSON_CreateObject();

    // System info
    cJSON *sys = cJSON_CreateObject();
    time_t now = time(nullptr);
    char date_buf[64];
    strftime(date_buf, sizeof(date_buf), "%Y-%m-%dT%H:%M:%SZ", gmtime(&now));
    cJSON_AddStringToObject(sys, "date", date_buf);
    cJSON_AddNumberToObject(sys, "benchmark_count", (int)results.size());
    cJSON_AddNumberToObject(sys, "total_time_seconds", total_time_sec);
    cJSON_AddItemToObject(root, "system", sys);

    // Benchmarks object
    cJSON *benches = cJSON_CreateObject();
    for (const auto &res : results) {
      cJSON *entry = cJSON_CreateObject();
      cJSON_AddNumberToObject(entry, "iterations", res.iterations);
      cJSON_AddNumberToObject(entry, "total_ms", res.total_ms);
      cJSON_AddNumberToObject(entry, "mean_ms", res.mean_ms);
      cJSON_AddNumberToObject(entry, "min_ms", res.min_ms);
      cJSON_AddNumberToObject(entry, "max_ms", res.max_ms);
      cJSON_AddNumberToObject(entry, "p50_ms", res.p50_ms);
      cJSON_AddNumberToObject(entry, "p90_ms", res.p90_ms);
      cJSON_AddNumberToObject(entry, "p95_ms", res.p95_ms);
      cJSON_AddNumberToObject(entry, "p99_ms", res.p99_ms);
      cJSON_AddNumberToObject(entry, "stddev_ms", res.stddev_ms);

      if (res.throughput_value > 0.0) {
        cJSON *tp = cJSON_CreateObject();
        cJSON_AddNumberToObject(tp, "value", res.throughput_value);
        cJSON_AddStringToObject(tp, "unit", res.throughput_unit.c_str());
        cJSON_AddItemToObject(entry, "throughput", tp);
      }

      if (!res.custom_metrics.empty()) {
        cJSON *metrics = cJSON_CreateObject();
        for (const auto &[k, v] : res.custom_metrics) {
          cJSON_AddNumberToObject(metrics, k.c_str(), v);
        }
        cJSON_AddItemToObject(entry, "custom_metrics", metrics);
      }

      cJSON_AddItemToObject(benches, res.name.c_str(), entry);
    }
    cJSON_AddItemToObject(root, "benchmarks", benches);

    char *json_str = cJSON_Print(root);
    FILE *f = fopen(options.json_output_path.c_str(), "w");
    if (f) {
      fputs(json_str, f);
      fclose(f);
      std::cout << "Benchmark results written to: " << options.json_output_path << "\n";
    } else {
      std::cerr << "Failed to write benchmark results to: " << options.json_output_path << "\n";
    }
    free(json_str);
    cJSON_Delete(root);
  }

  return 0;
}
