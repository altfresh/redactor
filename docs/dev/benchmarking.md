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
 Buffer_Insertion_10k_Lines          |   10 |       1.109 |       1.087 |       1.148 |       1.140 | 567.36 MB/s
 Treesitter_Cpp_Parse                |   10 |      42.971 |      41.825 |      45.998 |      45.078 | 93.1K lines/s
 Treesitter_Cpp_Edit                 |   15 |      78.718 |      75.481 |      85.434 |      84.468 | 1.3K edits/s
 JsonRpc_Serialization_50k           |    5 |      10.575 |      10.521 |      10.631 |      10.624 | 4.73M ops/s
 Markdown_Parse_Layout_5k_Lines      |   20 |       1.203 |       1.146 |       1.960 |       1.231 | 4.16M lines/s
 Markdown_Parse_Layout_20k_Lines     |    5 |       4.578 |       4.535 |       4.705 |       4.675 | 4.37M lines/s
 Markdown_Frame_5k_Lines             |   20 |       0.178 |       0.172 |       0.195 |       0.185 | 28.15M lines/s
 Markdown_Frame_20k_Lines            |    5 |       0.718 |       0.699 |       0.753 |       0.747 | 27.86M lines/s
 Ext_Boundary_Lua_Roundtrip          |   10 |       0.440 |       0.435 |       0.450 |       0.448 | 22.70M calls/s
 Ext_Boundary_Umka_Roundtrip         |   10 |       1.259 |       0.619 |       1.446 |       1.440 | 7.94M calls/s
 Sqlite_Query_1k_Native_Direct       |   15 |       0.088 |       0.086 |       0.094 |       0.092 | 11.35M rows/s
 Sqlite_Query_1k_Lua_RawMatrix       |   15 |       0.266 |       0.207 |       0.328 |       0.319 | 3.75M rows/s
 Sqlite_Query_1k_Lua_Objects         |   15 |       0.310 |       0.242 |       0.364 |       0.348 | 3.23M rows/s
 Sqlite_Query_1k_Umka_Json           |   15 |       0.370 |       0.359 |       0.415 |       0.388 | 2.70M rows/s
 Sqlite_Query_1k_Umka_Csv            |   15 |       0.428 |       0.421 |       0.443 |       0.440 | 2.33M rows/s
 TableView_Build_CSV_Native          |   15 |       0.113 |       0.110 |       0.142 |       0.123 | 8.83M rows/s
 TableView_OpenTable_Lua             |   15 |       0.319 |       0.285 |       0.396 |       0.376 | 3.14M rows/s
 TableView_OpenTable_Umka            |   15 |       0.613 |       0.569 |       1.023 |       0.729 | 1.63M rows/s
 Sqlite_Schema_Introspect_Native     |   15 |       0.023 |       0.022 |       0.027 |       0.025 | 887.1K tables/s
 Sqlite_Schema_Introspect_Lua        |   15 |       0.062 |       0.051 |       0.075 |       0.075 | 324.2K tables/s
 Sqlite_Schema_Introspect_Umka       |   15 |       0.058 |       0.056 |       0.067 |       0.064 | 347.1K tables/s
 Conflict_Detect_20k_Lines           |   10 |       0.085 |       0.084 |       0.090 |       0.088 | 235.02M lines/s
 Editor_Newline_Top_20k_With_Conflicts |   10 |      30.904 |      30.063 |      32.668 |      32.106 | 3.2K edits/s
 Editor_Newline_Top_20k_No_Conflicts |   10 |      18.956 |      18.800 |      19.183 |      19.158 | 5.3K edits/s
 Editor_Type_Char_20k                |   10 |      30.188 |      29.535 |      30.965 |      30.809 | 6.6K edits/s
 Review_Diff_5k_Lines                |   10 |       0.417 |       0.407 |       0.437 |       0.433 | 11.99M lines/s
========================================================================================================================
```

### What the benchmarks cover

| Group | Benchmarks | Measures |
|---|---|---|
| Buffer and editor | `Buffer_Insertion_*`, `Editor_Newline_Top_20k_*`, `Editor_Type_Char_20k` | Text insertion, and what a newline or a keystroke costs in a 20k-line file |
| Conflicts and review | `Conflict_Detect_20k_Lines`, `Review_Diff_5k_Lines` | The merge-marker scan and the line diff behind a review |
| Syntax | `Treesitter_Cpp_*` | Full parse and incremental edit |
| Protocol and Markdown | `JsonRpc_*`, `Markdown_*` | JSON-RPC serialization, Markdown parse, layout and frame |
| Extensions | `Ext_Boundary_*`, `Sqlite_*`, `TableView_*` | Host-guest call overhead and the data paths built on it |

The two `Editor_Newline_Top_20k_*` benchmarks differ only in whether the file
holds merge conflicts. Every newline above a conflict makes the editor
re-detect them (#440), so the gap between the two is that rescan's cost per
keystroke (about 0.1 ms in a 20k-line file with 200 conflicts).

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

## 3. Detecting Regressions

`scripts/check_bench_regression.py` compares two builds' benchmark JSON. Each
side takes one or more runs; with several, each benchmark's best value is
compared, which steadies the numbers more than a single run.

```bash
# Capture baseline on main
git checkout main
./build/unit_tests --benchmark --benchmark-output=baseline.json

# Capture current PR
git checkout feat-branch
./build/unit_tests --benchmark --benchmark-output=current.json

# Compare results (fails with exit code 1 if any benchmark regresses > 15%)
python3 scripts/check_bench_regression.py --baseline baseline.json --current current.json --threshold=15.0

# Several runs per side, best of each compared; also write a Markdown table
python3 scripts/check_bench_regression.py --baseline base-*.json --current head-*.json --markdown report.md
```

Two back-to-back runs of the same build differ by up to about 10% on the
noisiest benchmarks (the Umka boundary ones) and by under 3% on the editor
ones, so the default 15% threshold holds on one machine. Compare only runs from
the same machine and build type: Debug and ASan timings are not comparable to a
release build's.

### In CI

`.github/workflows/benchmarks.yml` builds the base (`main`, or the pull
request's base) and the head in RelWithDebInfo without sanitizers, runs them
alternately three times each on the same runner, and compares the best of each
side by `min_ms`, each benchmark's fastest iteration. Other load on the machine
only adds time, so the minimum holds up best: comparing two runs of one binary
on a heavily loaded machine, `mean_ms` flagged 4 of 29 benchmarks as 25%+
regressions and `min_ms` flagged 1. No baseline is stored: absolute times differ between runners, so the base
is rebuilt and rerun every time. The report goes to the run's summary page and
the JSON is uploaded as the `benchmark-results` artifact.

Shared runners are noisier than a quiet machine, so the threshold starts at
25%, and the check is advisory: a regression shows in the report but does not
fail the run. Like the other workflows it is manual-only for now (#149):

```bash
gh workflow run benchmarks.yml --ref my-branch                      # against main
gh workflow run benchmarks.yml --ref my-branch -f base=<commit> -f threshold=15
```

The unit-test workflow still runs every benchmark once in its Debug+ASan
build, only to catch crashes and leaks in benchmark code.

### Evaluating Migration Overhead

When migrating native features into extensions, evaluate:
1. **Throughput delta**: Extension query throughput should stay within reasonable bounds of native SQLite throughput (typically $\ge 2.5\text\{M rows/s\}$).
2. **Frame budget**: Total execution time must not block the main event loop for $\ge 16.6\text\{ ms\}$.
3. **Memory churn**: Avoid excessive temporary table allocations in Lua / Umka.
