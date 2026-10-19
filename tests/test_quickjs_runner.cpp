#include "test_common.hpp"
#include "Ext/QuickJsRunner.hpp"
#include <cassert>

void test_quickjs_runs_scripts_and_calls_entries()
{
  QuickJsRunner runner;
  assert(runner.Init("quickjs-test"));
  assert(runner.LoadScript("main.js", R"(
    function greet(name) { greeting = "hello " + name; }
    function add(a, b) { sum = String(a + b); }
    counter = 40 + 2;
  )"));
  assert(runner.HasEntry("greet"));
  assert(!runner.HasEntry("missing"));
  assert(runner.GetGlobalString("counter") == "");

  assert(runner.CallEntryWithStrArgs("greet", {"world"}));
  assert(runner.GetGlobalString("greeting") == "hello world");
  assert(runner.CallEntry("add"));
  assert(runner.GetGlobalString("sum") == "NaN");
}

void test_quickjs_runs_promise_jobs_to_completion()
{
  QuickJsRunner runner;
  assert(runner.Init("quickjs-promises"));
  // Jobs queued by a load are drained before it returns.
  assert(runner.LoadScript("promise.js", R"(
    done = "no";
    Promise.resolve(5).then(v => { done = v === 5 ? "then" : "wrong"; });
  )"));
  assert(runner.GetGlobalString("done") == "then");

  // async/await: the continuation runs after the await, within the same call.
  assert(runner.LoadScript("async.js", R"(
    async function later() {
      await null;
      resumed = "yes";
    }
    resumed = "no";
    later();
  )"));
  assert(runner.GetGlobalString("resumed") == "yes");
}

void test_quickjs_reports_errors_and_stops_runaway_scripts()
{
  QuickJsRunner runner;
  assert(runner.Init("quickjs-errors"));

  assert(!runner.LoadScript("broken.js", "function broken( {"));
  assert(!runner.last_error.empty());

  assert(runner.LoadScript("ok.js", "function boom() { throw new Error('bad'); }"));
  assert(!runner.CallEntry("boom"));
  assert(runner.last_error.find("bad") != std::string::npos);
  assert(!runner.CallEntry("nope"));
  assert(!runner.last_error.empty());

  // A script that never returns is stopped by the time budget.
  QuickJsRunner slow;
  assert(slow.Init("quickjs-slow"));
  slow.max_script_ms = 50;
  assert(!slow.LoadScript("loop.js", "while (true) {}"));
  assert(!slow.last_error.empty());
}

void test_quickjs_has_no_host_io()
{
  // The engine's built-ins only: no files, no process, no timers.
  QuickJsRunner runner;
  assert(runner.Init("quickjs-sandbox"));
  assert(runner.LoadScript("probe.js", R"(
    probe = [typeof require, typeof process, typeof setTimeout, typeof std, typeof os].join(",");
  )"));
  assert(runner.GetGlobalString("probe") == "undefined,undefined,undefined,undefined,undefined");
}

REGISTER_TEST(test_quickjs_runs_scripts_and_calls_entries);
REGISTER_TEST(test_quickjs_runs_promise_jobs_to_completion);
REGISTER_TEST(test_quickjs_reports_errors_and_stops_runaway_scripts);
REGISTER_TEST(test_quickjs_has_no_host_io);
