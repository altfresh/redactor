// The debugger on a real window (test_app.hpp), against the offline fake
// adapter in fake_dap_adapter.py.
#include "test_app.hpp"

#include <cstdlib>

namespace {

namespace fs = std::filesystem;

// Starts a session on `program` with the fake adapter, the Debugger sidebar shown.
void _StartFakeDebugger(TestApp &t, const fs::path &program)
{
  if (std::system("python3 --version > /dev/null 2>&1") != 0) TestSkip("no python3 for the fake adapter");
  fs::path adapter = fs::path(__FILE__).parent_path() / "fake_dap_adapter.py";
  assert(t.Command("workbench.action.debug.openSidebar"));
  assert(t.app->dap.StartDebugging({"python3", "-I", adapter.string()}, program.string(), {}, program.parent_path().string()));
}

bool _PausedAt(TestApp &t, int line)
{
  DapService &dap = t.app->dap;
  bool ok = t.FramesUntil([&] {
    return dap.state == DapSessionState::PAUSED && !dap.stack_frames.empty() && dap.stack_frames[0].line == line;
  }, 3000);
  if (!ok) printf("state %d, frame line %d\n", (int)dap.state, dap.stack_frames.empty() ? -1 : dap.stack_frames[0].line);
  return ok;
}

} // namespace

void test_app_debugger_breakpoint_step_and_run()
{
  TestApp t({{"prog.fake", "one\ntwo\nthree\nfour\nfive\nsix\n"}}, "prog.fake");
  assert(t.FramesUntil([&] { return t.ActiveEditor() != nullptr; }));
  Editor *editor = t.ActiveEditor();
  fs::path program = t.workspace / "prog.fake";

  // A breakpoint on line 3 (the cursor's), with the command.
  editor->cursor_a = editor->cursor_b = {2, 0};
  assert(t.Command("workbench.action.debug.toggleBreakpoint"));
  assert(t.app->dap.HasBreakpoint(program.string(), 3));

  _StartFakeDebugger(t, program);
  assert(_PausedAt(t, 3));
  DapService &dap = t.app->dap;
  assert(dap.stack_frames.size() == 2 && dap.stack_frames[0].name == "main");
  assert(t.FramesUntil([&] { return !dap.variables.empty(); }, 3000));
  bool has_count = false;
  for (const DapVariable &v : dap.variables) has_count |= v.name == "count" && v.value == "30";
  assert(has_count);
  t.Frames(3);  // the sidebar: controls, stack, variables; the editor's current line

  assert(t.Command("workbench.action.debug.stepOver"));
  assert(_PausedAt(t, 4));
  assert(t.Command("workbench.action.debug.stepInto"));
  assert(_PausedAt(t, 5));
  assert(t.Command("workbench.action.debug.stepOut"));
  assert(_PausedAt(t, 6));
  dap.SelectStackFrame(2);
  t.Frames(3);

  std::string answer;
  dap.EvaluateExpression("count + 1", [&](const std::string &result) { answer = result; });
  assert(t.FramesUntil([&] { return !answer.empty(); }, 3000));
  assert(answer == "9");  // the fake adapter answers with the expression's length

  // Continue: the program prints and ends.
  assert(t.Command("workbench.action.debug.start"));
  assert(t.FramesUntil([&] {
    for (const std::string &line : dap.console_output) {
      if (line.find("program says hi") != std::string::npos) return true;
    }
    return false;
  }, 3000));
  assert(t.FramesUntil([&] { return dap.state != DapSessionState::PAUSED && dap.state != DapSessionState::RUNNING; }, 3000));
  t.Frames(3);
}
REGISTER_TEST(test_app_debugger_breakpoint_step_and_run);

// A request the adapter refuses is reported in the console, and an evaluate
// that is refused answers its caller with the message.
void test_app_debugger_failed_request_reported()
{
  TestApp t({{"prog.fake", "one\ntwo\nthree\n"}}, "prog.fake");
  assert(t.FramesUntil([&] { return t.ActiveEditor() != nullptr; }));
  fs::path program = t.workspace / "prog.fake";

  _StartFakeDebugger(t, program);
  assert(_PausedAt(t, 1));  // no breakpoint: the fake stops at the entry
  DapService &dap = t.app->dap;

  std::string answer;
  dap.EvaluateExpression("fail", [&](const std::string &result) { answer = result; });
  assert(t.FramesUntil([&] { return !answer.empty(); }, 3000));
  assert(answer == "error: cannot evaluate: no such thing");
  bool in_console = false;
  for (const std::string &line : dap.console_output) {
    in_console |= line == "[DAP] evaluate failed: cannot evaluate: no such thing";
  }
  assert(in_console);
  t.Frames(2);
}
REGISTER_TEST(test_app_debugger_failed_request_reported);

// Quitting the app ends the adapter, even after its program finished (no
// disconnect is sent then): its process is gone with the app, and its I/O
// thread and process are freed (LeakSanitizer) — they weren't when the
// session was stopped after SDL_Quit.
void test_app_debugger_adapter_ends_with_app()
{
#ifdef __linux__
  int before = TestChildren("python3");
  {
    TestApp t({{"prog.fake", "a\nb\n"}}, "prog.fake");
    assert(t.FramesUntil([&] { return t.ActiveEditor() != nullptr; }));
    _StartFakeDebugger(t, t.workspace / "prog.fake");
    assert(_PausedAt(t, 1));
    assert(TestChildren("python3") == before + 1);
    t.app->dap.Continue();  // runs to the end: the session stops, the adapter stays
    assert(t.FramesUntil([&] { return t.app->dap.state == DapSessionState::STOPPED; }, 3000));
  }
  assert(TestChildren("python3") == before);
#endif
}
REGISTER_TEST(test_app_debugger_adapter_ends_with_app);

// Pause and stop from the commands, and a toggled-off breakpoint is gone.
void test_app_debugger_pause_and_stop()
{
  TestApp t({{"prog.fake", "a\nb\nc\n"}}, "prog.fake");
  assert(t.FramesUntil([&] { return t.ActiveEditor() != nullptr; }));
  fs::path program = t.workspace / "prog.fake";
  Editor *editor = t.ActiveEditor();
  editor->cursor_a = editor->cursor_b = {1, 0};
  assert(t.Command("workbench.action.debug.toggleBreakpoint"));
  assert(t.Command("workbench.action.debug.toggleBreakpoint"));
  assert(!t.app->dap.HasBreakpoint(program.string(), 2));

  _StartFakeDebugger(t, program);
  assert(_PausedAt(t, 1));  // no breakpoint: stopped on entry
  assert(t.Command("workbench.action.debug.pause"));
  t.Frames(5);
  assert(t.Command("workbench.action.debug.stop"));
  assert(t.FramesUntil([&] { return t.app->dap.state != DapSessionState::PAUSED; }, 3000));
  assert(t.Frames(3) == SDL_APP_CONTINUE);
}
REGISTER_TEST(test_app_debugger_pause_and_stop);
