#pragma once

#include "DapClient.hpp"
#include "DapTypes.hpp"
#include "Basics/Box.hpp"
#include <string>
#include <unordered_map>
#include <vector>

struct RemoteClient;

struct DapService {
  Box<DapClient> client;
  DapSessionState state = DapSessionState::IDLE;

  // Remote debugging client
  RemoteClient *remote_client = nullptr;
  std::string remote_session_id;

  void SetRemoteClient(RemoteClient *rc);

  // File -> Breakpoint line list
  std::unordered_map<std::string, std::vector<DapBreakpoint>> breakpoints;

  // Debug session data
  std::vector<DapThread> threads;
  std::vector<DapStackFrame> stack_frames;
  std::vector<DapScope> scopes;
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
  void EvaluateExpression(const std::string &expr, std::function<void(const std::string &)> on_result);

  // Frame update
  void Update();

  // Helper to detect adapter command line by file extension
  static std::vector<std::string> DetectAdapter(const std::string &file_path);
};
