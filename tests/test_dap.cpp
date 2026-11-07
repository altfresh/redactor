#include "test_common.hpp"
#include "DAP/DapClient.hpp"
#include "DAP/DapService.hpp"
#include "DAP/DapTypes.hpp"
#include "SDL3/SDL_timer.h"
#include "Services/CommandRegistry.hpp"
#include "cJSON.h"
#include <cassert>
#include <string>
#include <vector>
#include <cstdlib>
#include <filesystem>
#include <fstream>

void test_dap_types_and_adapter_detection()
{
  // 1. Language adapter detection
  //
  // C++/Rust route to whichever lldb-family binary FindExecutableOnPath
  // actually finds on this machine (distros ship version-suffixed names
  // like lldb-dap-18, not the bare "lldb-dap" — see FindExecutableOnPath's
  // comment in DapService.cpp), so check the adapter family, not an exact
  // binary name.
  assert(DapService::DetectAdapter("main.cpp")[0].find("lldb") != std::string::npos);
  assert(DapService::DetectAdapter("src/lib.rs")[0].find("lldb") != std::string::npos);
  assert(DapService::DetectAdapter("script.py")[0] == "python3");
  assert(DapService::DetectAdapter("app.js")[0] == "node");
  assert(DapService::DetectAdapter("index.ts")[0] == "node");
  assert(DapService::DetectAdapter("server.php")[0] == "php-debug");
  assert(DapService::DetectAdapter("main.go")[0] == "dlv");

  // 2. Breakpoint state
  DapBreakpoint bp{
    .id = 1,
    .file = "main.cpp",
    .line = 42,
    .verified = true,
    .condition = "x > 10"
  };
  assert(bp.id == 1);
  assert(bp.file == "main.cpp");
  assert(bp.line == 42);
  assert(bp.verified);
  assert(bp.condition == "x > 10");
}
REGISTER_TEST(test_dap_types_and_adapter_detection);

void test_dap_breakpoint_management()
{
  DapService dap;
  assert(!dap.HasBreakpoint("main.cpp", 10));

  // Toggle on
  dap.ToggleBreakpoint("main.cpp", 10);
  assert(dap.HasBreakpoint("main.cpp", 10));
  assert(dap.GetBreakpointLines("main.cpp").size() == 1);
  assert(dap.GetBreakpointLines("main.cpp")[0] == 10);

  // Add another
  dap.ToggleBreakpoint("main.cpp", 25);
  assert(dap.HasBreakpoint("main.cpp", 25));
  assert(dap.GetBreakpointLines("main.cpp").size() == 2);

  // Toggle off line 10
  dap.ToggleBreakpoint("main.cpp", 10);
  assert(!dap.HasBreakpoint("main.cpp", 10));
  assert(dap.HasBreakpoint("main.cpp", 25));
  assert(dap.GetBreakpointLines("main.cpp").size() == 1);

  // Clear file breakpoints
  dap.ClearBreakpoints("main.cpp");
  assert(!dap.HasBreakpoint("main.cpp", 25));
  assert(dap.GetBreakpointLines("main.cpp").empty());
}
REGISTER_TEST(test_dap_breakpoint_management);

void test_dap_response_parsing()
{
  DapClient client;

  // 1. Test threads response parsing
  std::vector<DapThread> received_threads;
  client.on_threads_response = [&received_threads](const std::vector<DapThread> &t) {
    received_threads = t;
  };

  const char *threads_json =
    "{\"seq\":2,\"type\":\"response\",\"request_seq\":1,\"command\":\"threads\",\"success\":true,"
    "\"body\":{\"threads\":[{\"id\":1,\"name\":\"main\"},{\"id\":2,\"name\":\"worker\"}]}}";
  client.HandleIncomingMessage(threads_json);

  assert(received_threads.size() == 2);
  assert(received_threads[0].id == 1);
  assert(received_threads[0].name == "main");
  assert(received_threads[1].id == 2);
  assert(received_threads[1].name == "worker");

  // 2. Test stackTrace response parsing
  std::vector<DapStackFrame> received_frames;
  client.on_stack_trace_response = [&received_frames](const std::vector<DapStackFrame> &f) {
    received_frames = f;
  };

  const char *stack_json =
    "{\"seq\":3,\"type\":\"response\",\"request_seq\":2,\"command\":\"stackTrace\",\"success\":true,"
    "\"body\":{\"stackFrames\":[{\"id\":100,\"name\":\"foo()\",\"line\":15,\"column\":4,\"source\":{\"path\":\"/app/main.cpp\"}}]}}";
  client.HandleIncomingMessage(stack_json);

  assert(received_frames.size() == 1);
  assert(received_frames[0].id == 100);
  assert(received_frames[0].name == "foo()");
  assert(received_frames[0].line == 15);
  assert(received_frames[0].column == 4);
  assert(received_frames[0].file == "/app/main.cpp");

  // 3. Test scopes response parsing
  std::vector<DapScope> received_scopes;
  client.on_scopes_response = [&received_scopes](const std::vector<DapScope> &s) {
    received_scopes = s;
  };

  const char *scopes_json =
    "{\"seq\":4,\"type\":\"response\",\"request_seq\":3,\"command\":\"scopes\",\"success\":true,"
    "\"body\":{\"scopes\":[{\"name\":\"Locals\",\"variablesReference\":1001,\"expensive\":false}]}}";
  client.HandleIncomingMessage(scopes_json);

  assert(received_scopes.size() == 1);
  assert(received_scopes[0].name == "Locals");
  assert(received_scopes[0].variables_reference == 1001);
  assert(!received_scopes[0].expensive);

  // 4. Test variables response parsing
  std::vector<DapVariable> received_vars;
  client.on_variables_response = [&received_vars](int /*ref*/, const std::vector<DapVariable> &v) {
    received_vars = v;
  };

  const char *vars_json =
    "{\"seq\":5,\"type\":\"response\",\"request_seq\":4,\"command\":\"variables\",\"success\":true,"
    "\"body\":{\"variables\":[{\"name\":\"count\",\"value\":\"42\",\"type\":\"int\",\"variablesReference\":0}]}}";
  client.HandleIncomingMessage(vars_json);

  assert(received_vars.size() == 1);
  assert(received_vars[0].name == "count");
  assert(received_vars[0].value == "42");
  assert(received_vars[0].type == "int");

  // 5. Test evaluate response parsing
  std::string eval_result;
  client.on_evaluate_response = [&eval_result](const std::string &res) {
    eval_result = res;
  };

  const char *eval_json =
    "{\"seq\":6,\"type\":\"response\",\"request_seq\":5,\"command\":\"evaluate\",\"success\":true,"
    "\"body\":{\"result\":\"84\"}}";
  client.HandleIncomingMessage(eval_json);

  assert(eval_result == "84");
}
REGISTER_TEST(test_dap_response_parsing);

void test_dap_response_correlation_and_failure()
{
  DapClient client;

  // A variables response reports the variablesReference its request asked for.
  int asked_ref = -1;
  client.on_variables_response = [&asked_ref](int ref, const std::vector<DapVariable> &) {
    asked_ref = ref;
  };
  int seq = client.RequestVariables(1001);
  std::string vars_json =
    "{\"seq\":9,\"type\":\"response\",\"request_seq\":" + std::to_string(seq) + ",\"command\":\"variables\","
    "\"success\":true,\"body\":{\"variables\":[]}}";
  client.HandleIncomingMessage(vars_json);
  assert(asked_ref == 1001);

  // A refused request reaches on_failed_response with the adapter's message,
  // from body.error.format when there is one.
  std::string failed_command, failed_message;
  client.on_failed_response = [&](const std::string &command, const std::string &message) {
    failed_command = command;
    failed_message = message;
  };
  client.HandleIncomingMessage(
    "{\"seq\":10,\"type\":\"response\",\"request_seq\":3,\"command\":\"stackTrace\",\"success\":false,"
    "\"message\":\"notStopped\"}");
  assert(failed_command == "stackTrace");
  assert(failed_message == "notStopped");

  client.HandleIncomingMessage(
    "{\"seq\":11,\"type\":\"response\",\"request_seq\":4,\"command\":\"evaluate\",\"success\":false,"
    "\"message\":\"evaluate\",\"body\":{\"error\":{\"id\":1,\"format\":\"No such name: {x}\"}}}");
  assert(failed_command == "evaluate");
  assert(failed_message == "No such name: {x}");
}
REGISTER_TEST(test_dap_response_correlation_and_failure);

void test_dap_event_handling()
{
  DapClient client;

  // 1. Test stopped event
  DapStoppedEvent stopped;
  client.on_stopped = [&stopped](const DapStoppedEvent &ev) {
    stopped = ev;
  };

  const char *stopped_json =
    "{\"seq\":10,\"type\":\"event\",\"event\":\"stopped\",\"body\":{\"reason\":\"breakpoint\",\"threadId\":1,\"description\":\"Hit breakpoint 1\"}}";
  client.HandleIncomingMessage(stopped_json);

  assert(stopped.reason == "breakpoint");
  assert(stopped.thread_id == 1);
  assert(stopped.description == "Hit breakpoint 1");

  // 2. Test output event
  DapOutputEvent output;
  client.on_output = [&output](const DapOutputEvent &ev) {
    output = ev;
  };

  const char *out_json =
    "{\"seq\":11,\"type\":\"event\",\"event\":\"output\",\"body\":{\"category\":\"stdout\",\"output\":\"Hello, debug!\\n\"}}";
  client.HandleIncomingMessage(out_json);

  assert(output.category == "stdout");
  assert(output.output == "Hello, debug!\n");

  // 3. Test exited event
  int exit_code = -1;
  client.on_exited = [&exit_code](int code) {
    exit_code = code;
  };

  const char *exit_json =
    "{\"seq\":12,\"type\":\"event\",\"event\":\"exited\",\"body\":{\"exitCode\":0}}";
  client.HandleIncomingMessage(exit_json);

  assert(exit_code == 0);
}
REGISTER_TEST(test_dap_event_handling);

void test_dap_gutter_and_visual_integration()
{
  DapService dap;
  dap.ToggleBreakpoint("src/main.cpp", 45);
  dap.ToggleBreakpoint("src/main.cpp", 100);

  auto bp_lines = dap.GetBreakpointLines("src/main.cpp");
  assert(bp_lines.size() == 2);
  assert(bp_lines[0] == 45);
  assert(bp_lines[1] == 100);

  // Test stopped state mapping
  dap.state = DapSessionState::PAUSED;
  dap.stopped_file = "src/main.cpp";
  dap.stopped_line = 45;
  dap.stopped_reason = "breakpoint";

  assert(dap.state == DapSessionState::PAUSED);
  assert(dap.stopped_line == 45);
  assert(dap.stopped_file == "src/main.cpp");
}
REGISTER_TEST(test_dap_gutter_and_visual_integration);

void test_dap_nested_variables_show_under_their_parent()
{
  DapService dap;
  dap.scopes.push_back(DapScope{.name = "Locals", .variables_reference = 10});
  dap.ApplyVariables(10, {
    DapVariable{.name = "pt", .value = "{...}", .type = "Point", .variables_reference = 20},
    DapVariable{.name = "n", .value = "3", .type = "int"},
  });
  assert(dap.variables.size() == 2);

  // Expanding pt: its children come back for ref 20 and go right below it.
  dap.ToggleVariable(0);
  dap.ApplyVariables(20, {
    DapVariable{.name = "x", .value = "1", .type = "int"},
    DapVariable{.name = "inner", .value = "{...}", .type = "Inner", .variables_reference = 30},
  });
  assert(dap.variables.size() == 4);
  assert(dap.variables[0].name == "pt" && dap.variables[0].depth == 0);
  assert(dap.variables[1].name == "x" && dap.variables[1].depth == 1);
  assert(dap.variables[2].name == "inner" && dap.variables[2].depth == 1);
  assert(dap.variables[3].name == "n" && dap.variables[3].depth == 0);

  // A second level goes below inner, not at the end.
  dap.ToggleVariable(2);
  dap.ApplyVariables(30, {DapVariable{.name = "deep", .value = "7", .type = "int"}});
  assert(dap.variables.size() == 5);
  assert(dap.variables[3].name == "deep" && dap.variables[3].depth == 2);
  assert(dap.variables[4].name == "n");

  // Collapsing pt hides all its descendants.
  dap.ToggleVariable(0);
  assert(dap.variables.size() == 2);
  assert(!dap.variables[0].expanded && dap.variables[1].name == "n");

  // A reply for a variable collapsed in the meantime is dropped.
  dap.ApplyVariables(20, {DapVariable{.name = "late", .value = "0"}});
  assert(dap.variables.size() == 2);
}
REGISTER_TEST(test_dap_nested_variables_show_under_their_parent);

void test_dap_debug_console_and_hover_inspection()
{
  DapService dap;
  dap.state = DapSessionState::PAUSED;

  // 1. Variable inspection matching
  dap.variables.push_back(DapVariable{
    .name = "counter",
    .value = "1024",
    .type = "int",
    .variables_reference = 0
  });
  dap.variables.push_back(DapVariable{
    .name = "greeting",
    .value = "\"Hello World\"",
    .type = "std::string",
    .variables_reference = 0
  });

  // Verify variable lookup for hover tooltip
  auto FindVarHover = [&dap](const std::string &var_name) -> std::string {
    for (const auto &v : dap.variables) {
      if (v.name == var_name) {
        return "[Debug] " + v.name + (!v.type.empty() ? (": " + v.type) : "") + " = " + v.value;
      }
    }
    return "";
  };

  std::string hover_cnt = FindVarHover("counter");
  assert(hover_cnt == "[Debug] counter: int = 1024");

  std::string hover_greet = FindVarHover("greeting");
  assert(hover_greet == "[Debug] greeting: std::string = \"Hello World\"");

  std::string hover_miss = FindVarHover("unknown_var");
  assert(hover_miss.empty());

  // 2. Debug Console / REPL output streaming
  assert(dap.console_output.empty());
  dap.console_output.push_back("> counter + 1");
  dap.console_output.push_back("= 1025");
  dap.console_output.push_back("[stdout] Program running...");

  assert(dap.console_output.size() == 3);
  assert(dap.console_output[0] == "> counter + 1");
  assert(dap.console_output[1] == "= 1025");
  assert(dap.console_output[2] == "[stdout] Program running...");

  // Clear console
  dap.console_output.clear();
  assert(dap.console_output.empty());
}
REGISTER_TEST(test_dap_debug_console_and_hover_inspection);



// An adapter that can't be launched shows as not running, Stop() ends the session
// either way, and the client can be started again after it.
void test_dap_client_adapter_that_never_starts()
{
  DapClient client({"/nonexistent/redactor-test-debug-adapter"});
  assert(client.Start());
  assert(!client.Start());  // already started
  for (int i = 0; i < 200 && client.IsRunning(); i++) SDL_Delay(10);
  assert(!client.IsRunning());
  client.Stop();
  assert(!client.rpc && !client.IsRunning());
  assert(client.Start());
}  // the destructor stops it
REGISTER_TEST(test_dap_client_adapter_that_never_starts);

// DAP messages go through JsonRpc's Content-Length framing both ways: `cat` echoes
// the framed event back, and Update() hands it to the event handler.
void test_dap_client_talks_through_json_rpc()
{
  DapClient client({"cat"});
  std::string output;
  client.on_output = [&output](const DapOutputEvent &event) { output += event.output; };
  assert(client.Start());
  client.SendRawJson(R"({"seq":1,"type":"event","event":"output","body":{"category":"console","output":"hello"}})");
  for (int i = 0; i < 200 && output.empty(); i++) {
    client.Update();
    SDL_Delay(10);
  }
  assert(output == "hello");
  assert(client.IsRunning());
}
REGISTER_TEST(test_dap_client_talks_through_json_rpc);

// Stopping the debug adapter kills it and waits for it to exit (in the background),
// so it doesn't linger as a zombie.
void test_dap_client_reaps_adapter_process()
{
#ifdef __linux__
  int before = TestZombieChildren("sleep");
  DapClient client({"sleep", "30"});
  assert(client.Start());
  SDL_Delay(50);
  assert(client.IsRunning());
  RefCnt<JsonRpcShared> kept = client.rpc->shared;
  client.Stop();
  for (int i = 0; i < 500 && kept.cb->count.load() > 1; i++) SDL_Delay(10);
  assert(kept.cb->count.load() == 1);  // the I/O thread is done with it
  assert(TestZombieChildren("sleep") == before);
#endif
}
REGISTER_TEST(test_dap_client_reaps_adapter_process);

// A real session against GDB's built-in DAP server (gdb -i dap, GDB 14+): launch a
// program with a breakpoint, stop on it, continue, and see the program exit.
void test_dap_session_with_gdb()
{
  if (std::system("gdb -i dap --version > /dev/null 2>&1") != 0 ||
      std::system("cc --version > /dev/null 2>&1") != 0) {
    TestSkip("gdb with DAP or a C compiler not installed");
  }
  namespace fs = std::filesystem;
  fs::path dir = fs::temp_directory_path() / "redactor dap gdb";
  fs::remove_all(dir);
  fs::create_directories(dir);
  fs::path source = dir / "main.c";
  std::ofstream(source) << "int main(void) {\n  int x = 1;\n  x += 2;\n  return x - 3;\n}\n";
  fs::path program = dir / "main";
  std::string compile = "cc -g -O0 -o '" + program.string() + "' '" + source.string() + "'";
  assert(std::system(compile.c_str()) == 0);

  DapService dap;
  dap.ToggleBreakpoint(source.string(), 3);
  assert(dap.StartDebugging({"gdb", "-i", "dap"}, program.string(), {}, dir.string()));
  auto pump = [&dap](auto done) {
    for (int i = 0; i < 1000 && !done(); i++) {
      dap.Update();
      SDL_Delay(10);
    }
    return done();
  };
  // The location comes with the stack trace, which is requested after the stop.
  assert(pump([&] { return dap.state == DapSessionState::PAUSED && dap.stopped_line != 0; }));
  assert(dap.stopped_reason == "breakpoint");
  assert(dap.stopped_line == 3);
  assert(fs::path(dap.stopped_file).filename() == "main.c");

  dap.Continue();
  assert(pump([&] { return dap.state != DapSessionState::PAUSED && dap.state != DapSessionState::RUNNING; }));
  dap.StopDebugging();
  fs::remove_all(dir);
}
REGISTER_TEST(test_dap_session_with_gdb);
