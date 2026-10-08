#include "DapService.hpp"
#include "Doctor/Doctor.hpp"
#include "Basics/FS.hpp"
#include <algorithm>
#include <filesystem>
#include <cstdlib>

// Returns the first candidate found on PATH, or the first candidate as a
// fallback (so the resulting spawn attempt still fails with a sensible
// "command not found" rather than silently picking nothing). Needed because
// distros ship lldb-dap under a version-suffixed name (e.g. lldb-dap-18)
// rather than the plain "lldb-dap" most other platforms provide.
static std::string FindExecutableOnPath(const std::vector<std::string> &candidates)
{
  const char *path_env = std::getenv("PATH");
  if (path_env) {
    std::string path_str = path_env;
    size_t pos = 0;
    while (pos <= path_str.size()) {
      size_t next = path_str.find(':', pos);
      if (next == std::string::npos) next = path_str.size();
      std::string dir = path_str.substr(pos, next - pos);
      pos = next + 1;

      for (const auto &name : candidates) {
        std::error_code ec;
        if (!dir.empty() && std::filesystem::exists(std::filesystem::path(dir) / name, ec)) {
          return name;
        }
      }
    }
  }
  return candidates.empty() ? "" : candidates.front();
}

DapService::DapService()
{
}

DapService::~DapService()
{
  StopDebugging();
}

void DapService::ToggleBreakpoint(const std::string &file, int line)
{
  auto &bps = breakpoints[file];
  auto it = std::find_if(bps.begin(), bps.end(), [line](const DapBreakpoint &b) {
    return b.line == line;
  });

  if (it != bps.end()) {
    bps.erase(it);
  } else {
    DapBreakpoint bp;
    bp.id = static_cast<int>(bps.size() + 1);
    bp.file = file;
    bp.line = line;
    bp.verified = true;
    bps.push_back(bp);
  }

  // If in an active session, sync breakpoints to adapter
  if (client && (state == DapSessionState::RUNNING || state == DapSessionState::PAUSED)) {
    client->SetBreakpoints(file, GetBreakpointLines(file));
  }
}

bool DapService::HasBreakpoint(const std::string &file, int line) const
{
  auto it = breakpoints.find(file);
  if (it == breakpoints.end()) return false;
  for (const auto &bp : it->second) {
    if (bp.line == line) return true;
  }
  return false;
}

std::vector<int> DapService::GetBreakpointLines(const std::string &file) const
{
  std::vector<int> lines;
  auto it = breakpoints.find(file);
  if (it != breakpoints.end()) {
    for (const auto &bp : it->second) {
      lines.push_back(bp.line);
    }
  }
  return lines;
}

void DapService::ClearBreakpoints(const std::string &file)
{
  breakpoints.erase(file);
  if (client && (state == DapSessionState::RUNNING || state == DapSessionState::PAUSED)) {
    client->SetBreakpoints(file, {});
  }
}

std::vector<std::string> DapService::DetectAdapter(const std::string &file_path)
{
  std::string ext = std::filesystem::path(file_path).extension().string();
  for (char &c : ext) c = std::tolower(c);

  if (ext == ".c" || ext == ".cpp" || ext == ".cc" || ext == ".cxx" || ext == ".rs") {
    return {FindExecutableOnPath({"lldb-dap", "lldb-dap-20", "lldb-dap-19", "lldb-dap-18", "lldb-dap-17", "lldb-dap-16", "lldb-dap-15", "lldb-vscode"})};
  } else if (ext == ".py" || ext == ".pyw") {
    return {"python3", "-m", "debugpy.adapter"};
  } else if (ext == ".js" || ext == ".ts" || ext == ".jsx" || ext == ".tsx") {
    return {"node", "--inspect"};
  } else if (ext == ".php") {
    return {"php-debug"};
  } else if (ext == ".go") {
    return {"dlv", "dap"};
  }

  return {FindExecutableOnPath({"lldb-dap", "lldb-dap-20", "lldb-dap-19", "lldb-dap-18", "lldb-dap-17", "lldb-dap-16", "lldb-dap-15", "lldb-vscode"})};
}

bool DapService::StartDebugging(const std::vector<std::string> &adapter_args, const std::string &program, const std::vector<std::string> &program_args, const std::string &cwd)
{
  StopDebugging();

  client = Box<DapClient>::Make(adapter_args);

  // Wire event handlers
  //
  // Per the DAP spec (and confirmed against a real debugpy adapter, which
  // rejects the requests otherwise: "setBreakpoints" -> "Server is not
  // available", "configurationDone" -> "only allowed during handling of a
  // launch or attach request"), `launch` must be sent right after
  // `initialize`, not after `configurationDone`. The adapter defers its
  // `launch` response until `configurationDone` arrives, so this handler
  // only needs to send breakpoints and configurationDone once `initialized`
  // fires; `Launch` itself is sent from StartDebugging below.
  client->on_initialized = [this]() {
    // Send all existing breakpoints
    for (const auto &[file, _] : breakpoints) {
      client->SetBreakpoints(file, GetBreakpointLines(file));
    }
    client->ConfigurationDone();
  };

  client->on_stopped = [this](const DapStoppedEvent &ev) {
    this->state = DapSessionState::PAUSED;
    this->stopped_reason = ev.reason;
    this->stopped_desc = ev.description;
    this->active_thread_id = ev.thread_id;

    // Fetch threads and stack trace
    client->RequestThreads();
    client->RequestStackTrace(ev.thread_id, 0, 20);
  };

  client->on_continued = [this]() {
    this->state = DapSessionState::RUNNING;
    this->stopped_file.clear();
    this->stopped_line = 0;
  };

  client->on_output = [this](const DapOutputEvent &ev) {
    console_output.push_back("[" + ev.category + "] " + ev.output);
    if (console_output.size() > 1000) {
      console_output.erase(console_output.begin(), console_output.begin() + 100);
    }
  };

  client->on_exited = [this](int exit_code) {
    console_output.push_back("[DAP] Process exited with code: " + std::to_string(exit_code));
    this->state = DapSessionState::STOPPED;
  };

  client->on_terminated = [this]() {
    console_output.push_back("[DAP] Debug session terminated.");
    this->state = DapSessionState::STOPPED;
  };

  client->on_threads_response = [this](const std::vector<DapThread> &t_list) {
    this->threads = t_list;
  };

  client->on_stack_trace_response = [this](const std::vector<DapStackFrame> &frames) {
    this->stack_frames = frames;
    if (!frames.empty()) {
      const auto &top = frames.front();
      this->active_frame_id = top.id;
      this->stopped_file = top.file;
      this->stopped_line = top.line;

      // Request scopes for the top frame
      client->RequestScopes(top.id);
    }
  };

  client->on_scopes_response = [this](const std::vector<DapScope> &s_list) {
    this->scopes = s_list;
    this->variables.clear();
    for (const auto &scope : s_list) {
      if (scope.variables_reference > 0) {
        client->RequestVariables(scope.variables_reference);
      }
    }
  };

  client->on_variables_response = [this](int /*ref*/, const std::vector<DapVariable> &v_list) {
    for (const auto &v : v_list) {
      variables.push_back(v);
    }
  };

  if (!client->Start()) {
    Doctor::LogError("DAP: Failed to launch adapter process");
    return false;
  }

  state = DapSessionState::INITIALIZING;
  client->Initialize("redactor");
  // Sent immediately, ahead of the 'initialized' event/configurationDone —
  // see the comment on on_initialized above for why.
  client->Launch(program, program_args, cwd);
  state = DapSessionState::RUNNING;
  return true;
}

bool DapService::StartDebuggingForFile(const std::string &file_path)
{
  auto adapter = DetectAdapter(file_path);

  std::string ext = std::filesystem::path(file_path).extension().string();
  for (char &c : ext) c = std::tolower(c);
  bool is_compiled = (ext == ".c" || ext == ".cpp" || ext == ".cc" || ext == ".cxx" || ext == ".rs");

  if (is_compiled) {
    // lldb-dap needs a path to an already-built executable — the open
    // source file itself isn't something it can run.
    if (cpp_debug_target.empty()) {
      Doctor::LogError("DAP: No debug target set. Enter the path to a compiled binary in the Debugger sidebar's Target field, then Start again.");
      return false;
    }
    std::string cwd = std::filesystem::path(cpp_debug_target).parent_path().string();
    return StartDebugging(adapter, cpp_debug_target, {}, cwd);
  }

  std::string cwd = std::filesystem::path(file_path).parent_path().string();
  return StartDebugging(adapter, file_path, {}, cwd);
}

void DapService::StopDebugging()
{
  if (client) {
    if (state == DapSessionState::RUNNING || state == DapSessionState::PAUSED) {
      client->Disconnect(true);
    }
    client->Stop();
    client = Box<DapClient>();
  }
  state = DapSessionState::IDLE;
  stopped_file.clear();
  stopped_line = 0;
  stack_frames.clear();
  variables.clear();
  threads.clear();
  scopes.clear();
}

void DapService::RestartDebugging()
{
  if (client) {
    client->Terminate();
  }
}

void DapService::Continue()
{
  if (client && state == DapSessionState::PAUSED) {
    client->Continue(active_thread_id);
    state = DapSessionState::RUNNING;
  }
}

void DapService::StepOver()
{
  if (client && state == DapSessionState::PAUSED) {
    client->Next(active_thread_id);
  }
}

void DapService::StepInto()
{
  if (client && state == DapSessionState::PAUSED) {
    client->StepIn(active_thread_id);
  }
}

void DapService::StepOut()
{
  if (client && state == DapSessionState::PAUSED) {
    client->StepOut(active_thread_id);
  }
}

void DapService::Pause()
{
  if (client && state == DapSessionState::RUNNING) {
    client->Pause(active_thread_id);
  }
}

void DapService::SelectStackFrame(int frame_id)
{
  active_frame_id = frame_id;
  for (const auto &f : stack_frames) {
    if (f.id == frame_id) {
      stopped_file = f.file;
      stopped_line = f.line;
      break;
    }
  }
  if (client) {
    client->RequestScopes(frame_id);
  }
}

void DapService::EvaluateExpression(const std::string &expr, std::function<void(const std::string &)> on_result)
{
  if (client && state == DapSessionState::PAUSED) {
    client->on_evaluate_response = on_result;
    client->Evaluate(expr, active_frame_id);
  }
}

void DapService::Update()
{
  if (client) {
    client->Update();
  }
}
