#include "DapClient.hpp"
#include "LSP/JsonWriter.hpp"
#include "Doctor/Doctor.hpp"
#include <cstring>
#include <sstream>

DapClient::DapClient(std::vector<std::string> args)
  : adapter_args(std::move(args))
{
}

DapClient::~DapClient()
{
  Stop();
}

bool DapClient::Start()
{
  if (rpc || adapter_args.empty()) {
    return false;
  }
  // Adapters frame messages like LSP servers (Content-Length), so JsonRpc runs
  // the process and its I/O thread; DAP's own message format is ours to build.
  rpc = Box<JsonRpc>::Make(adapter_args, JsonRpcFraming::CONTENT_LENGTH);
  return true;
}

void DapClient::Stop()
{
  rpc = Box<JsonRpc>();
}

bool DapClient::IsRunning() const
{
  return rpc && !rpc->HasExited();
}

void DapClient::SendRawJson(const std::string &json_str)
{
  if (rpc) rpc->SendRaw(json_str);
}

int DapClient::SendRequest(const std::string &command, cJSON *arguments)
{
  int seq = seq_counter++;

  JsonDocument doc(cJSON_CreateObject());
  cJSON *root = doc.root;
  cJSON_AddNumberToObject(root, "seq", seq);
  cJSON_AddStringToObject(root, "type", "request");
  cJSON_AddStringToObject(root, "command", command.c_str());
  if (arguments) {
    cJSON_AddItemToObject(root, "arguments", arguments);
  }

  if (auto json = JsonPrint(root)) {
    SendRawJson(*json);
  }
  return seq;
}

int DapClient::Initialize(const std::string &adapter_id)
{
  cJSON *args = cJSON_CreateObject();
  cJSON_AddStringToObject(args, "clientID", "redactor");
  cJSON_AddStringToObject(args, "clientName", "Redactor");
  cJSON_AddStringToObject(args, "adapterID", adapter_id.c_str());
  cJSON_AddBoolToObject(args, "linesStartAt1", true);
  cJSON_AddBoolToObject(args, "columnsStartAt1", true);
  cJSON_AddStringToObject(args, "pathFormat", "path");
  cJSON_AddBoolToObject(args, "supportsVariableType", true);
  cJSON_AddBoolToObject(args, "supportsVariablePaging", false);
  cJSON_AddBoolToObject(args, "supportsRunInTerminalRequest", false);
  return SendRequest("initialize", args);
}

int DapClient::Launch(const std::string &program, const std::vector<std::string> &args_list, const std::string &cwd, bool stop_on_entry)
{
  cJSON *args = cJSON_CreateObject();
  cJSON_AddStringToObject(args, "program", program.c_str());
  if (!cwd.empty()) {
    cJSON_AddStringToObject(args, "cwd", cwd.c_str());
  }
  cJSON_AddBoolToObject(args, "stopOnEntry", stop_on_entry);

  if (!args_list.empty()) {
    cJSON *c_args = cJSON_CreateArray();
    for (const auto &arg : args_list) {
      cJSON_AddItemToArray(c_args, cJSON_CreateString(arg.c_str()));
    }
    cJSON_AddItemToObject(args, "args", c_args);
  }
  return SendRequest("launch", args);
}

int DapClient::Attach(int port, const std::string &host)
{
  cJSON *args = cJSON_CreateObject();
  cJSON_AddNumberToObject(args, "port", port);
  cJSON_AddStringToObject(args, "hostName", host.c_str());
  return SendRequest("attach", args);
}

int DapClient::SetBreakpoints(const std::string &file, const std::vector<int> &lines)
{
  cJSON *args = cJSON_CreateObject();
  cJSON *src = cJSON_CreateObject();
  cJSON_AddStringToObject(src, "path", file.c_str());
  cJSON_AddItemToObject(args, "source", src);

  cJSON *bp_array = cJSON_CreateArray();
  for (int l : lines) {
    cJSON *bp = cJSON_CreateObject();
    cJSON_AddNumberToObject(bp, "line", l);
    cJSON_AddItemToArray(bp_array, bp);
  }
  cJSON_AddItemToObject(args, "breakpoints", bp_array);
  return SendRequest("setBreakpoints", args);
}

int DapClient::ConfigurationDone()
{
  return SendRequest("configurationDone");
}

int DapClient::Continue(int thread_id)
{
  cJSON *args = cJSON_CreateObject();
  cJSON_AddNumberToObject(args, "threadId", thread_id);
  return SendRequest("continue", args);
}

int DapClient::Next(int thread_id)
{
  cJSON *args = cJSON_CreateObject();
  cJSON_AddNumberToObject(args, "threadId", thread_id);
  return SendRequest("next", args);
}

int DapClient::StepIn(int thread_id)
{
  cJSON *args = cJSON_CreateObject();
  cJSON_AddNumberToObject(args, "threadId", thread_id);
  return SendRequest("stepIn", args);
}

int DapClient::StepOut(int thread_id)
{
  cJSON *args = cJSON_CreateObject();
  cJSON_AddNumberToObject(args, "threadId", thread_id);
  return SendRequest("stepOut", args);
}

int DapClient::Pause(int thread_id)
{
  cJSON *args = cJSON_CreateObject();
  cJSON_AddNumberToObject(args, "threadId", thread_id);
  return SendRequest("pause", args);
}

int DapClient::Disconnect(bool terminate_debuggee)
{
  cJSON *args = cJSON_CreateObject();
  cJSON_AddBoolToObject(args, "terminateDebuggee", terminate_debuggee);
  return SendRequest("disconnect", args);
}

int DapClient::Terminate()
{
  return SendRequest("terminate");
}

int DapClient::RequestThreads()
{
  return SendRequest("threads");
}

int DapClient::RequestStackTrace(int thread_id, int start_frame, int levels)
{
  cJSON *args = cJSON_CreateObject();
  cJSON_AddNumberToObject(args, "threadId", thread_id);
  cJSON_AddNumberToObject(args, "startFrame", start_frame);
  cJSON_AddNumberToObject(args, "levels", levels);
  return SendRequest("stackTrace", args);
}

int DapClient::RequestScopes(int frame_id)
{
  cJSON *args = cJSON_CreateObject();
  cJSON_AddNumberToObject(args, "frameId", frame_id);
  return SendRequest("scopes", args);
}

int DapClient::RequestVariables(int variables_reference)
{
  cJSON *args = cJSON_CreateObject();
  cJSON_AddNumberToObject(args, "variablesReference", variables_reference);
  int seq = SendRequest("variables", args);
  variables_refs_by_seq[seq] = variables_reference;
  return seq;
}

int DapClient::Evaluate(const std::string &expression, int frame_id)
{
  cJSON *args = cJSON_CreateObject();
  cJSON_AddStringToObject(args, "expression", expression.c_str());
  if (frame_id > 0) {
    cJSON_AddNumberToObject(args, "frameId", frame_id);
  }
  cJSON_AddStringToObject(args, "context", "repl");
  return SendRequest("evaluate", args);
}

bool DapClient::Update()
{
  bool did_work = false;
  std::string raw_json;
  while (rpc && rpc->RecvRaw(raw_json)) {
    if (!raw_json.empty()) {
      HandleIncomingMessage(raw_json);
      did_work = true;  // a DAP event/response can change the debugger UI
    }
  }
  return did_work;
}

void DapClient::HandleIncomingMessage(const std::string &raw_json)
{
  JsonDocument doc(cJSON_ParseWithLength(raw_json.data(), raw_json.size()));
  cJSON *root = doc.root;
  if (!root) return;

  cJSON *type_item = cJSON_GetObjectItem(root, "type");
  if (type_item && cJSON_IsString(type_item)) {
    std::string type = type_item->valuestring;
    if (type == "response") {
      HandleResponse(root);
    } else if (type == "event") {
      HandleEvent(root);
    }
  }
}

void DapClient::HandleResponse(cJSON *root)
{
  cJSON *cmd_item = cJSON_GetObjectItem(root, "command");
  cJSON *success_item = cJSON_GetObjectItem(root, "success");
  bool success = success_item ? cJSON_IsTrue(success_item) : false;

  std::string command = cmd_item && cJSON_IsString(cmd_item) ? cmd_item->valuestring : "";
  cJSON *body = cJSON_GetObjectItem(root, "body");

  cJSON *req_seq_item = cJSON_GetObjectItem(root, "request_seq");
  int req_seq = req_seq_item && cJSON_IsNumber(req_seq_item) ? req_seq_item->valueint : 0;
  auto var_ref = variables_refs_by_seq.find(req_seq);
  int variables_ref = 0;
  if (var_ref != variables_refs_by_seq.end()) {
    variables_ref = var_ref->second;
    variables_refs_by_seq.erase(var_ref);
  }

  if (!success) {
    // The adapter's text is in "message", or in body.error.format when it sends one.
    cJSON *message_item = cJSON_GetObjectItem(root, "message");
    cJSON *error_item = body ? cJSON_GetObjectItem(body, "error") : nullptr;
    cJSON *format_item = error_item ? cJSON_GetObjectItem(error_item, "format") : nullptr;
    std::string message = format_item && cJSON_IsString(format_item) ? format_item->valuestring
                        : message_item && cJSON_IsString(message_item) ? message_item->valuestring
                        : "failed";
    Doctor::LogWarning("DAP: Command %s failed: %s", command.c_str(), message.c_str());
    if (on_failed_response) on_failed_response(command, message);
    return;
  }

  if (command == "threads" && body) {
    cJSON *threads_arr = cJSON_GetObjectItem(body, "threads");
    if (threads_arr && cJSON_IsArray(threads_arr)) {
      std::vector<DapThread> result;
      int count = cJSON_GetArraySize(threads_arr);
      for (int i = 0; i < count; i++) {
        cJSON *t = cJSON_GetArrayItem(threads_arr, i);
        if (t) {
          cJSON *id_item = cJSON_GetObjectItem(t, "id");
          cJSON *name_item = cJSON_GetObjectItem(t, "name");
          DapThread dt;
          dt.id = id_item ? id_item->valueint : 0;
          dt.name = name_item && name_item->valuestring ? name_item->valuestring : "";
          result.push_back(dt);
        }
      }
      if (on_threads_response) on_threads_response(std::move(result));
    }
  } else if (command == "stackTrace" && body) {
    cJSON *frames_arr = cJSON_GetObjectItem(body, "stackFrames");
    if (frames_arr && cJSON_IsArray(frames_arr)) {
      std::vector<DapStackFrame> result;
      int count = cJSON_GetArraySize(frames_arr);
      for (int i = 0; i < count; i++) {
        cJSON *f = cJSON_GetArrayItem(frames_arr, i);
        if (f) {
          DapStackFrame dsf;
          cJSON *id_i = cJSON_GetObjectItem(f, "id");
          cJSON *name_i = cJSON_GetObjectItem(f, "name");
          cJSON *line_i = cJSON_GetObjectItem(f, "line");
          cJSON *col_i = cJSON_GetObjectItem(f, "column");
          cJSON *source_i = cJSON_GetObjectItem(f, "source");

          dsf.id = id_i ? id_i->valueint : 0;
          dsf.name = name_i && name_i->valuestring ? name_i->valuestring : "";
          dsf.line = line_i ? line_i->valueint : 0;
          dsf.column = col_i ? col_i->valueint : 0;
          if (source_i) {
            cJSON *path_i = cJSON_GetObjectItem(source_i, "path");
            if (path_i && path_i->valuestring) {
              dsf.file = path_i->valuestring;
            }
          }
          result.push_back(dsf);
        }
      }
      if (on_stack_trace_response) on_stack_trace_response(std::move(result));
    }
  } else if (command == "scopes" && body) {
    cJSON *scopes_arr = cJSON_GetObjectItem(body, "scopes");
    if (scopes_arr && cJSON_IsArray(scopes_arr)) {
      std::vector<DapScope> result;
      int count = cJSON_GetArraySize(scopes_arr);
      for (int i = 0; i < count; i++) {
        cJSON *s = cJSON_GetArrayItem(scopes_arr, i);
        if (s) {
          DapScope ds;
          cJSON *name_i = cJSON_GetObjectItem(s, "name");
          cJSON *var_ref_i = cJSON_GetObjectItem(s, "variablesReference");
          cJSON *exp_i = cJSON_GetObjectItem(s, "expensive");

          ds.name = name_i && name_i->valuestring ? name_i->valuestring : "";
          ds.variables_reference = var_ref_i ? var_ref_i->valueint : 0;
          ds.expensive = exp_i ? cJSON_IsTrue(exp_i) : false;
          result.push_back(ds);
        }
      }
      if (on_scopes_response) on_scopes_response(std::move(result));
    }
  } else if (command == "variables" && body) {
    cJSON *vars_arr = cJSON_GetObjectItem(body, "variables");
    if (vars_arr && cJSON_IsArray(vars_arr)) {
      std::vector<DapVariable> result;
      int count = cJSON_GetArraySize(vars_arr);
      for (int i = 0; i < count; i++) {
        cJSON *v = cJSON_GetArrayItem(vars_arr, i);
        if (v) {
          DapVariable dv;
          cJSON *name_i = cJSON_GetObjectItem(v, "name");
          cJSON *val_i = cJSON_GetObjectItem(v, "value");
          cJSON *type_i = cJSON_GetObjectItem(v, "type");
          cJSON *var_ref_i = cJSON_GetObjectItem(v, "variablesReference");

          dv.name = name_i && name_i->valuestring ? name_i->valuestring : "";
          dv.value = val_i && val_i->valuestring ? val_i->valuestring : "";
          dv.type = type_i && type_i->valuestring ? type_i->valuestring : "";
          dv.variables_reference = var_ref_i ? var_ref_i->valueint : 0;
          result.push_back(dv);
        }
      }
      if (on_variables_response) on_variables_response(variables_ref, std::move(result));
    }
  } else if (command == "evaluate" && body) {
    cJSON *res_i = cJSON_GetObjectItem(body, "result");
    std::string res_str = res_i && res_i->valuestring ? res_i->valuestring : "";
    if (on_evaluate_response) on_evaluate_response(std::move(res_str));
  }
}

void DapClient::HandleEvent(cJSON *root)
{
  cJSON *ev_item = cJSON_GetObjectItem(root, "event");
  if (!ev_item || !cJSON_IsString(ev_item)) return;

  std::string event = ev_item->valuestring;
  cJSON *body = cJSON_GetObjectItem(root, "body");

  if (event == "initialized") {
    if (on_initialized) on_initialized();
  } else if (event == "stopped" && body) {
    DapStoppedEvent stop_ev;
    cJSON *reason_i = cJSON_GetObjectItem(body, "reason");
    cJSON *desc_i = cJSON_GetObjectItem(body, "description");
    cJSON *tid_i = cJSON_GetObjectItem(body, "threadId");
    cJSON *all_i = cJSON_GetObjectItem(body, "allThreadsStopped");

    stop_ev.reason = reason_i && reason_i->valuestring ? reason_i->valuestring : "breakpoint";
    stop_ev.description = desc_i && desc_i->valuestring ? desc_i->valuestring : "";
    stop_ev.thread_id = tid_i ? tid_i->valueint : 0;
    stop_ev.all_threads_stopped = all_i ? cJSON_IsTrue(all_i) : true;

    if (on_stopped) on_stopped(stop_ev);
  } else if (event == "continued") {
    if (on_continued) on_continued();
  } else if (event == "output" && body) {
    DapOutputEvent out_ev;
    cJSON *cat_i = cJSON_GetObjectItem(body, "category");
    cJSON *out_i = cJSON_GetObjectItem(body, "output");
    out_ev.category = cat_i && cat_i->valuestring ? cat_i->valuestring : "console";
    out_ev.output = out_i && out_i->valuestring ? out_i->valuestring : "";
    if (on_output) on_output(out_ev);
  } else if (event == "exited" && body) {
    cJSON *code_i = cJSON_GetObjectItem(body, "exitCode");
    int code = code_i ? code_i->valueint : 0;
    if (on_exited) on_exited(code);
  } else if (event == "terminated") {
    if (on_terminated) on_terminated();
  }
}
