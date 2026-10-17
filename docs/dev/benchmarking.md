# Redactor Performance Benchmarking Guide

Redactor includes a standardized performance benchmarking infrastructure designed for measuring core editor throughput and evaluating host-guest boundary overhead when migrating native C++ features into extensions (Lua 5.4 / Umka VM).

---

## 1. Running Benchmarks

Benchmarks are built directly into the `unit_tests` executable and share the build environment.

### Command Line Options

```bash
# Run all registered benchmarks
./build/unit_tests --benchmark

# Run benchmarks matching a substring filter (e.g. only SQLite benchmarks)
./build/unit_tests --benchmark=Sqlite

# List all available benchmarks without executing them
./build/unit_tests --benchmark-list

# Export results to JSON (for CI tracking or regression comparison)
./build/unit_tests --benchmark --benchmark-output=benchmark_current.json

# Override the number of measured iterations per benchmark
./build/unit_tests --benchmark=Sqlite --benchmark-iterations=50
```

### Console Output Format

The benchmark runner executes warmup iterations to stabilize CPU caches and VM heaps, measures timing across iterations, and computes percentiles:

```text
========================================================================================================================
                                               Redactor Benchmark Suite
========================================================================================================================
 Benchmark Name                      | Iter |   Mean (ms) |    Min (ms) |    Max (ms) |    p95 (ms) | Throughput        
-------------------------------------+------+-------------+-------------+-------------+-------------+-------------------
 Buffer_Insertion_10k_Lines          |   10 |       1.270 |       1.075 |       1.813 |       1.691 | 495.61 MB/s       
 Treesitter_Cpp_Parse                |   10 |      44.330 |      43.825 |      45.927 |      45.437 | 90.3K lines/s     
 Ext_Boundary_Lua_Roundtrip          |   10 |       0.437 |       0.426 |       0.446 |       0.445 | 22.88M calls/s    
 Ext_Boundary_Umka_Roundtrip         |   10 |       1.182 |       0.615 |       1.410 |       1.405 | 8.46M calls/s     
 Sqlite_Query_1k_Native_Direct       |   15 |       0.086 |       0.085 |       0.091 |       0.088 | 11.64M rows/s     
 Sqlite_Query_1k_Lua_RawMatrix       |   15 |       0.261 |       0.196 |       0.337 |       0.327 | 3.83M rows/s      
 Sqlite_Query_1k_Lua_Objects         |   15 |       0.306 |       0.243 |       0.368 |       0.365 | 3.27M rows/s      
 Sqlite_Query_1k_Umka_Json           |   15 |       0.376 |       0.371 |       0.380 |       0.379 | 2.66M rows/s      
 TableView_Build_CSV_Native          |   15 |       0.114 |       0.113 |       0.118 |       0.118 | 8.79M rows/s      
 TableView_OpenTable_Lua             |   15 |       0.351 |       0.306 |       0.440 |       0.434 | 2.85M rows/s      
 TableView_OpenTable_Umka            |   15 |       0.661 |       0.590 |       0.996 |       0.971 | 1.51M rows/s      
========================================================================================================================
```

---

## 2. Authoring Benchmarks

Include `benchmark_runner.hpp` and use the `BENCHMARK` or `BENCHMARK_WITH_CONFIG` macro:

```cpp
#include "benchmark_runner.hpp"

// Define a benchmark with default 10 iterations and 2 warmup iterations
BENCHMARK(MyOperation)
{
  // Setup code outside of timing
  std::vector<int> data(10000, 42);

  while (state.KeepRunning()) {
    // Code executed once per measured iteration
    ProcessData(data);
  }

  // Optionally report throughput (ops/s, MB/s, rows/s)
  double total_sec = state.TotalSeconds();
  if (total_sec > 0.0) {
    state.SetThroughput((double)(data.size() * state.Iterations()) / total_sec, "items/s");
  }
}

// Custom iteration counts: 20 measured iterations, 3 warmup iterations
BENCHMARK_WITH_CONFIG(HeavyOperation, 20, 3)
{
  while (state.KeepRunning()) {
    // ...
  }
}
```

### Pausing & Resuming Timing

If expensive setup or reset logic must occur inside the iteration loop, use `state.PauseTiming()` and `state.ResumeTiming()`:

```cpp
BENCHMARK(IncrementalEdit)
{
  while (state.KeepRunning()) {
    state.PauseTiming();
    Buffer buf = ResetFreshBuffer();
    state.ResumeTiming();

    // Only this segment is measured:
    buf.Insert(buf.GetEndCursor(), "Hello world");
  }
}
```

---

## 3. Detecting Regressions in CI

Use the bundled `scripts/check_bench_regression.py` script to compare baseline and current benchmark JSON runs:

```bash
# Capture baseline on main
git checkout main
./build/unit_tests --benchmark --benchmark-output=baseline.json

# Capture current PR
git checkout feat-branch
./build/unit_tests --benchmark --benchmark-output=current.json

# Compare results (fails with exit code 1 if any benchmark regresses > 15%)
python3 scripts/check_bench_regression.py --baseline=baseline.json --current=current.json --threshold=15.0
```

### Evaluating Migration Overhead

When migrating native features into extensions, evaluate:
1. **Throughput delta**: Extension query throughput should stay within reasonable bounds of native SQLite throughput (typically $\ge 2.5\text{M rows/s}$).
2. **Frame budget**: Total execution time must not block the main event loop for $\ge 16.6\text{ ms}$.
3. **Memory churn**: Avoid excessive temporary table allocations in Lua / Umka.
