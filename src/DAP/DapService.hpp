#pragma once

#include "DapClient.hpp"
#include "DapTypes.hpp"
#include "Basics/Box.hpp"
#include "Basics/RefCnt.hpp"
#include "Basics/Types.hpp"
#include <functional>
#include <string>
#include <unordered_map>
#include <vector>

struct RemoteClient;
struct DapRemoteMailbox;

// What a remote call's reply means once it's back on the main thread.
enum class DapRemoteOp { State, Action, Continue, Evaluate };

struct DapService {
  Box<DapClient> client;
  DapSessionState state = DapSessionState::IDLE;

  // Remote debugging client
  RemoteClient *remote_client = nullptr;
  std::string remote_session_id;

  void SetRemoteClient(RemoteClient *rc);

  // Remote calls don't wait for the network on the main thread: their
  // replies land here, from whichever thread settles them, and Update()
  // applies them. Shared with the callbacks, so a reply that comes after
  // this DapService is gone has somewhere harmless to go.
  RefCnt<DapRemoteMailbox> remote_mailbox;
  // Bumped whenever remote_session_id changes: replies from an older
  // session are dropped.
  UZ remote_generation = 0;
  // Bumped by each remote control call (continue, step, ...): a state poll
  // sent before it would show the state from before it, so it's dropped.
  UZ remote_actions = 0;
  // At most one dap.state poll out at a time (per session).
  bool remote_poll_in_flight = false;
  UZ remote_poll_generation = 0;
  UZ next_remote_token = 1;
  // EvaluateExpression callbacks waiting for a remote reply, by token. They
  // stay here, on the main thread, rather than in the network callback.
  std::unordered_map<UZ, std::function<void(const std::string &)>> remote_evaluations;

  // File -> Breakpoint line list
  std::unordered_map<std::string, std::vector<DapBreakpoint>> breakpoints;

  // Debug session data
  std::vector<DapThread> threads;
  std::vector<DapStackFrame> stack_frames;
  std::vector<DapScope> scopes;
  // Pre-order tree flattened for display: a variable's children follow it,
  // one level deeper (DapVariable::depth).
  std::vector<DapVariable> variables;
  std::vector<std::string> console_output;

  int active_thread_id = 0;
  int active_frame_id = 0;
  std::string stopped_file;
  int stopped_line = 0;
  std::string stopped_reason;
  std::string stopped_desc;

  // Path to a compiled executable to launch when debugging a compiled
  // language (C/C++/Rust via lldb-dap) — for these, the currently open
  // source file itself isn't something lldb-dap can execute.
  std::string cpp_debug_target;

  DapService();
  ~DapService();

  // Breakpoints
  void ToggleBreakpoint(const std::string &file, int line);
  bool HasBreakpoint(const std::string &file, int line) const;
  std::vector<int> GetBreakpointLines(const std::string &file) const;
  void ClearBreakpoints(const std::string &file);

  // Session lifecycle
  bool StartDebugging(const std::vector<std::string> &adapter_args, const std::string &program, const std::vector<std::string> &program_args = {}, const std::string &cwd = "");
  bool StartDebuggingForFile(const std::string &file_path);
  void StopDebugging();
  void RestartDebugging();

  // Stepping & Control
  void Continue();
  void StepOver();
  void StepInto();
  void StepOut();
  void Pause();

  // Inspection
  void SelectStackFrame(int frame_id);
  // Expands the variable at index (asks the adapter for its children) or
  // collapses it. Does nothing for a variable without children.
  void ToggleVariable(UZ index);
  // A variables reply for `ref`: a scope's variables go at the top level, a
  // variable's children right below it. Replies for something collapsed or
  // gone since the request are dropped.
  void ApplyVariables(int ref, std::vector<DapVariable> list);
  void EvaluateExpression(const std::string &expr, std::function<void(const std::string &)> on_result);

  // Frame update
  // Returns whether anything the debugger UI shows changed this tick (so
  // render-on-demand can repaint).
  bool Update();

  // Helper to detect adapter command line by file extension
  static std::vector<std::string> DetectAdapter(const std::string &file_path);

private:
  // Sends method for remote_session_id without waiting (params may be null;
  // sessionId is added). The reply goes to remote_mailbox.
  void SendRemote(DapRemoteOp op, const char *method, cJSON *params, UZ token = 0);
  void SendRemoteToggleBreakpoint(const std::string &file, int line);
  void SendRemoteControl(const char *method);
  // Applies the replies that came in since the last Update (main thread).
  bool DrainRemoteReplies();
  void ApplyRemoteState(cJSON *res);
};
