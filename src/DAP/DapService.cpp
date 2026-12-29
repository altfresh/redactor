#include "DapService.hpp"
#include "Doctor/Doctor.hpp"
#include "Basics/FS.hpp"
#include "Services/RemoteClient.hpp"
#include <algorithm>
#include <filesystem>
#include <cstdlib>
#include <mutex>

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

// A remote call's reply, tagged with what was current when it was sent.
struct DapRemoteReply
{
  DapRemoteOp op = DapRemoteOp::Action;
  std::string method;
  UZ generation = 0;
  UZ actions = 0;
  UZ token = 0;
  RefCnt<JsonDocument> doc; // empty when the call failed
};

// Filled from the network's threads, drained by Update on the main thread.
struct DapRemoteMailbox
{
  std::mutex mtx;
  std::vector<DapRemoteReply> replies;
};

static void LogRemoteFailure(const DapRemoteReply &reply)
{
  cJSON *error = (reply.doc && reply.doc->root) ? cJSON_GetObjectItem(reply.doc->root, "error") : nullptr;
  cJSON *message = error ? cJSON_GetObjectItem(error, "message") : nullptr;
  Doctor::LogError("DapService: remote %s failed: %s", reply.method.c_str(),
                   cJSON_IsString(message) ? message->valuestring : "no reply");
}

DapService::DapService()
{
  remote_mailbox = RefCnt<DapRemoteMailbox>::Make();
}

DapService::~DapService()
{
  StopDebugging();
}

void DapService::SetRemoteClient(RemoteClient *rc)
{
  this->remote_client = rc;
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

  if (remote_client && !remote_session_id.empty()) {
    SendRemoteToggleBreakpoint(file, line);
  } else if (client && (state == DapSessionState::RUNNING || state == DapSessionState::PAUSED)) {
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

  if (remote_client && remote_client->IsConnected()) {
    auto sid = remote_client->DapStart("", program, program_args, cwd, "");
    if (!sid) return false;
    remote_session_id = *sid;
    remote_generation++;
    state = DapSessionState::RUNNING;
    for (const auto &pair : breakpoints) {
      for (const auto &bp : pair.second) {
        SendRemoteToggleBreakpoint(bp.file, bp.line);
      }
    }
    return true;
  }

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

  client->on_threads_response = [this](std::vector<DapThread> t_list) {
    this->threads = std::move(t_list);
  };

  client->on_stack_trace_response = [this](std::vector<DapStackFrame> frames) {
    this->stack_frames = std::move(frames);
    if (!this->stack_frames.empty()) {
      const auto &top = this->stack_frames.front();
      this->active_frame_id = top.id;
      this->stopped_file = top.file;
      this->stopped_line = top.line;

      // Request scopes for the top frame
      client->RequestScopes(top.id);
    }
  };

  client->on_scopes_response = [this](std::vector<DapScope> s_list) {
    this->scopes = std::move(s_list);
    this->variables.clear();
    for (const auto &scope : this->scopes) {
      if (scope.variables_reference > 0) {
        client->RequestVariables(scope.variables_reference);
      }
    }
  };

  client->on_variables_response = [this](int ref, std::vector<DapVariable> v_list) {
    ApplyVariables(ref, std::move(v_list));
  };

  // A refused request shows in the debugger console. A refused evaluate also
  // answers the caller waiting on it, with the message in place of a value.
  client->on_failed_response = [this](const std::string &command, const std::string &message) {
    console_output.push_back("[DAP] " + command + " failed: " + message);
    if (command == "evaluate" && client->on_evaluate_response) {
      client->on_evaluate_response("error: " + message);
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
  if (remote_client && remote_client->IsConnected()) {
    auto sid = remote_client->DapStart(file_path, "", {}, "", cpp_debug_target);
    if (!sid) return false;
    remote_session_id = *sid;
    remote_generation++;
    state = DapSessionState::RUNNING;
    for (const auto &pair : breakpoints) {
      for (const auto &bp : pair.second) {
        SendRemoteToggleBreakpoint(bp.file, bp.line);
      }
    }
    return true;
  }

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
  if (remote_client && !remote_session_id.empty()) {
    SendRemote(DapRemoteOp::Action, "dap.stop", nullptr);
    remote_session_id.clear();
  }
  // Whatever is still coming back belongs to the session that just ended.
  remote_generation++;
  remote_evaluations.clear();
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
  if (remote_client && !remote_session_id.empty()) {
    // stop then start
    return;
  }
  if (client) {
    client->Terminate();
  }
}

void DapService::Continue()
{
  if (remote_client && !remote_session_id.empty()) {
    // RUNNING once the server says so (DrainRemoteReplies).
    remote_actions++;
    SendRemote(DapRemoteOp::Continue, "dap.continue", nullptr);
    return;
  }
  if (client && state == DapSessionState::PAUSED) {
    client->Continue(active_thread_id);
    state = DapSessionState::RUNNING;
  }
}

void DapService::StepOver()
{
  if (remote_client && !remote_session_id.empty()) {
    SendRemoteControl("dap.stepOver");
    return;
  }
  if (client && state == DapSessionState::PAUSED) {
    client->Next(active_thread_id);
  }
}

void DapService::StepInto()
{
  if (remote_client && !remote_session_id.empty()) {
    SendRemoteControl("dap.stepInto");
    return;
  }
  if (client && state == DapSessionState::PAUSED) {
    client->StepIn(active_thread_id);
  }
}

void DapService::StepOut()
{
  if (remote_client && !remote_session_id.empty()) {
    SendRemoteControl("dap.stepOut");
    return;
  }
  if (client && state == DapSessionState::PAUSED) {
    client->StepOut(active_thread_id);
  }
}

void DapService::Pause()
{
  if (remote_client && !remote_session_id.empty()) {
    SendRemoteControl("dap.pause");
    return;
  }
  if (client && state == DapSessionState::RUNNING) {
    client->Pause(active_thread_id);
  }
}

void DapService::ApplyVariables(int ref, std::vector<DapVariable> list)
{
  for (const DapScope &scope : scopes) {
    if (scope.variables_reference == ref) {
      variables.insert(variables.end(), std::make_move_iterator(list.begin()), std::make_move_iterator(list.end()));
      return;
    }
  }
  for (UZ i = 0; i < variables.size(); i++) {
    if (variables[i].variables_reference != ref || !variables[i].expanded) continue;
    for (DapVariable &v : list) v.depth = variables[i].depth + 1;
    variables.insert(variables.begin() + (std::ptrdiff_t)i + 1, std::make_move_iterator(list.begin()), std::make_move_iterator(list.end()));
    return;
  }
}

void DapService::ToggleVariable(UZ index)
{
  if (index >= variables.size() || variables[index].variables_reference <= 0) return;
  if (variables[index].expanded) {
    UZ end = index + 1;
    while (end < variables.size() && variables[end].depth > variables[index].depth) end++;
    variables.erase(variables.begin() + (std::ptrdiff_t)index + 1, variables.begin() + (std::ptrdiff_t)end);
    variables[index].expanded = false;
  } else {
    variables[index].expanded = true;
    if (client) client->RequestVariables(variables[index].variables_reference);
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
  if (remote_client && !remote_session_id.empty()) {
    UZ token = next_remote_token++;
    remote_evaluations[token] = std::move(on_result);
    cJSON *params = cJSON_CreateObject();
    cJSON_AddStringToObject(params, "expression", expr.c_str());
    SendRemote(DapRemoteOp::Evaluate, "dap.evaluate", params, token);
    return;
  }
  if (client && state == DapSessionState::PAUSED) {
    client->on_evaluate_response = std::move(on_result);
    client->Evaluate(expr, active_frame_id);
  }
}

void DapService::SendRemote(DapRemoteOp op, const char *method, cJSON *params, UZ token)
{
  if (!params) params = cJSON_CreateObject();
  cJSON_AddStringToObject(params, "sessionId", remote_session_id.c_str());
  DapRemoteReply pending;
  pending.op = op;
  pending.method = method;
  pending.generation = remote_generation;
  pending.actions = remote_actions;
  pending.token = token;
  // The callback runs on whichever thread settles the call, maybe after this
  // DapService is gone: it only touches the mailbox, which it keeps alive.
  RefCnt<DapRemoteMailbox> mailbox = remote_mailbox;
  remote_client->CallAsync(method, params, [mailbox, pending](RefCnt<JsonDocument> reply) mutable {
    pending.doc = std::move(reply);
    std::lock_guard<std::mutex> lock(mailbox->mtx);
    mailbox->replies.push_back(std::move(pending));
  });
}

void DapService::SendRemoteToggleBreakpoint(const std::string &file, int line)
{
  cJSON *params = cJSON_CreateObject();
  cJSON_AddStringToObject(params, "path", file.c_str());
  cJSON_AddNumberToObject(params, "line", line);
  SendRemote(DapRemoteOp::Action, "dap.toggleBreakpoint", params);
}

void DapService::SendRemoteControl(const char *method)
{
  remote_actions++;
  SendRemote(DapRemoteOp::Action, method, nullptr);
}

bool DapService::DrainRemoteReplies()
{
  std::vector<DapRemoteReply> replies;
  {
    std::lock_guard<std::mutex> lock(remote_mailbox->mtx);
    replies.swap(remote_mailbox->replies);
  }
  // Whether anything the debugger UI shows actually changed. The routine State
  // poll fires every tick, so we only count it when the stopped state moves —
  // otherwise render-on-demand could never idle during a remote session.
  bool did_work = false;
  for (auto &reply : replies) {
    // Read each time: a callback below may end the session.
    bool current = reply.generation == remote_generation;
    cJSON *result = (reply.doc && reply.doc->root) ? cJSON_GetObjectItem(reply.doc->root, "result") : nullptr;
    switch (reply.op) {
    case DapRemoteOp::State:
      if (reply.generation == remote_poll_generation) remote_poll_in_flight = false;
      // Not from an older session, nor sent before a step or continue (it
      // shows the state from before that).
      if (current && reply.actions == remote_actions && result) {
        DapSessionState prev_state = state;
        std::string prev_file = stopped_file;
        int prev_line = stopped_line, prev_frame = active_frame_id;
        ApplyRemoteState(result);
        if (state != prev_state || stopped_file != prev_file ||
            stopped_line != prev_line || active_frame_id != prev_frame) {
          did_work = true;
        }
      }
      break;
    case DapRemoteOp::Continue:
      if (!result) LogRemoteFailure(reply);
      else if (current) {
        state = DapSessionState::RUNNING;
        stopped_file.clear();
        stopped_line = 0;
        did_work = true;
      }
      break;
    case DapRemoteOp::Evaluate: {
      if (!result) LogRemoteFailure(reply);
      auto it = remote_evaluations.find(reply.token);
      if (it == remote_evaluations.end()) break; // the session ended meanwhile
      auto on_result = std::move(it->second);
      remote_evaluations.erase(it);
      cJSON *value = result ? cJSON_GetObjectItem(result, "result") : nullptr;
      if (current && on_result && cJSON_IsString(value)) { on_result(value->valuestring); did_work = true; }
      break;
    }
    case DapRemoteOp::Action:
      if (!result) LogRemoteFailure(reply);
      break;
    }
  }
  return did_work;
}

void DapService::ApplyRemoteState(cJSON *res)
{
  cJSON *st = cJSON_GetObjectItem(res, "state");
  if (st && st->valuestring) {
    std::string s = st->valuestring;
    if (s == "IDLE") state = DapSessionState::IDLE;
    else if (s == "INITIALIZING") state = DapSessionState::INITIALIZING;
    else if (s == "RUNNING") state = DapSessionState::RUNNING;
    else if (s == "PAUSED") state = DapSessionState::PAUSED;
    else if (s == "STOPPED") state = DapSessionState::STOPPED;
  }
  cJSON *sf = cJSON_GetObjectItem(res, "stoppedFile");
  if (sf && sf->valuestring) stopped_file = sf->valuestring;
  cJSON *sl = cJSON_GetObjectItem(res, "stoppedLine");
  if (sl) stopped_line = sl->valueint;
  cJSON *sr = cJSON_GetObjectItem(res, "stoppedReason");
  if (sr && sr->valuestring) stopped_reason = sr->valuestring;
  cJSON *sd = cJSON_GetObjectItem(res, "stoppedDesc");
  if (sd && sd->valuestring) stopped_desc = sd->valuestring;
  cJSON *at = cJSON_GetObjectItem(res, "activeThreadId");
  if (at) active_thread_id = at->valueint;
  cJSON *af = cJSON_GetObjectItem(res, "activeFrameId");
  if (af) active_frame_id = af->valueint;

  // Threads
  cJSON *th_arr = cJSON_GetObjectItem(res, "threads");
  if (th_arr && cJSON_IsArray(th_arr)) {
    threads.clear();
    for (cJSON *it = th_arr->child; it; it = it->next) {
      cJSON *id = cJSON_GetObjectItem(it, "id");
      cJSON *nm = cJSON_GetObjectItem(it, "name");
      if (id && nm && nm->valuestring) {
        threads.push_back(DapThread{.id = id->valueint, .name = nm->valuestring});
      }
    }
  }
  // Frames
  cJSON *fr_arr = cJSON_GetObjectItem(res, "stackFrames");
  if (fr_arr && cJSON_IsArray(fr_arr)) {
    stack_frames.clear();
    for (cJSON *it = fr_arr->child; it; it = it->next) {
      DapStackFrame f;
      cJSON *id = cJSON_GetObjectItem(it, "id");
      cJSON *nm = cJSON_GetObjectItem(it, "name");
      cJSON *fl = cJSON_GetObjectItem(it, "file");
      cJSON *ln = cJSON_GetObjectItem(it, "line");
      cJSON *col = cJSON_GetObjectItem(it, "column");
      if (id) f.id = id->valueint;
      if (nm && nm->valuestring) f.name = nm->valuestring;
      if (fl && fl->valuestring) f.file = fl->valuestring;
      if (ln) f.line = ln->valueint;
      if (col) f.column = col->valueint;
      stack_frames.push_back(std::move(f));
    }
  }
  // Scopes
  cJSON *sc_arr = cJSON_GetObjectItem(res, "scopes");
  if (sc_arr && cJSON_IsArray(sc_arr)) {
    scopes.clear();
    for (cJSON *it = sc_arr->child; it; it = it->next) {
      DapScope sc;
      cJSON *nm = cJSON_GetObjectItem(it, "name");
      cJSON *vr = cJSON_GetObjectItem(it, "variablesReference");
      cJSON *exp = cJSON_GetObjectItem(it, "expensive");
      if (nm && nm->valuestring) sc.name = nm->valuestring;
      if (vr) sc.variables_reference = vr->valueint;
      if (exp) sc.expensive = cJSON_IsTrue(exp);
      scopes.push_back(std::move(sc));
    }
  }
  // Variables
  cJSON *var_arr = cJSON_GetObjectItem(res, "variables");
  if (var_arr && cJSON_IsArray(var_arr)) {
    variables.clear();
    for (cJSON *it = var_arr->child; it; it = it->next) {
      DapVariable v;
      cJSON *nm = cJSON_GetObjectItem(it, "name");
      cJSON *val = cJSON_GetObjectItem(it, "value");
      cJSON *tp = cJSON_GetObjectItem(it, "type");
      cJSON *vr = cJSON_GetObjectItem(it, "variablesReference");
      if (nm && nm->valuestring) v.name = nm->valuestring;
      if (val && val->valuestring) v.value = val->valuestring;
      if (tp && tp->valuestring) v.type = tp->valuestring;
      if (vr) v.variables_reference = vr->valueint;
      variables.push_back(std::move(v));
    }
  }
  // Console output
  cJSON *out_arr = cJSON_GetObjectItem(res, "consoleOutput");
  if (out_arr && cJSON_IsArray(out_arr)) {
    console_output.clear();
    for (cJSON *it = out_arr->child; it; it = it->next) {
      if (it->valuestring) console_output.push_back(it->valuestring);
    }
  }
}

bool DapService::Update()
{
  bool did_work = DrainRemoteReplies();
  if (remote_client && !remote_session_id.empty()) {
    // Polled without waiting, one at a time: the answer shows up in a later
    // Update. Not while disconnected, where each try would only log a failure.
    bool waiting = remote_poll_in_flight && remote_poll_generation == remote_generation;
    if (!waiting && remote_client->IsConnected()) {
      remote_poll_in_flight = true;
      remote_poll_generation = remote_generation;
      SendRemote(DapRemoteOp::State, "dap.state", nullptr);
    }
    return did_work;
  }
  if (client) {
    if (client->Update()) did_work = true;
  }
  return did_work;
}
