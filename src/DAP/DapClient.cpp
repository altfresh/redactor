#include "DapClient.hpp"
#include "Doctor/Doctor.hpp"
#include "Basics/ScratchArena.hpp"
#include "SDL3/SDL_iostream.h"
#include "SDL3/SDL_process.h"
#include "SDL3/SDL_thread.h"
#include "SDL3/SDL_timer.h"
#include <cstring>
#include <sstream>

static std::string DapFormatPayload(const std::string &json_str)
{
  std::string hdr = "Content-Length: " + std::to_string(json_str.size()) + "\r\n\r\n";
  return hdr + json_str;
}

struct DapIoContext {
  std::vector<std::string> args;
  std::atomic<bool> *is_alive;
  std::atomic<bool> *should_stop;
  MsgQue *msg_in;
  MsgQue *msg_out;
};

static auto DupString(ScratchArena &arena, std::string_view str) -> char *
{
  char *copy = (char*)arena.Alloc(str.size() + 1);
  if (copy) {
    memcpy(copy, str.data(), str.size());
    copy[str.size()] = '\0';
  }
  return copy;
}

static auto VectorToCStrParams(ScratchArena &arena, const std::vector<std::string> &vec) -> char**
{
  char **params = (char**)arena.Alloc(sizeof(char*) * (vec.size() + 1));
  for (size_t i = 0; i < vec.size(); i++) {
    params[i] = DupString(arena, vec[i]);
  }
  params[vec.size()] = nullptr;
  return params;
}

#ifndef __EMSCRIPTEN__
// Kills the process if it's still running and waits for it to exit (SDL_DestroyProcess
// doesn't), so it isn't left a zombie until we quit, then frees it.
static void DapEndProcess(SDL_Process *proc)
{
  SDL_KillProcess(proc, true);
  SDL_WaitProcess(proc, true, nullptr);
  SDL_DestroyProcess(proc);
}
#endif

static int SDLCALL DapIoThreadFunc(void *data)
{
  DapIoContext *ctx = (DapIoContext*)data;
  if (!ctx || ctx->args.empty()) {
    delete ctx;
    return -1;
  }

#ifdef __EMSCRIPTEN__
  ctx->is_alive->store(false);
  delete ctx;
  return 0;
#else
  ScratchArena arena(1 << 16);
  SDL_PropertiesID propid = SDL_CreateProperties();

  char **args = VectorToCStrParams(arena, ctx->args);
  SDL_SetPointerProperty(propid, SDL_PROP_PROCESS_CREATE_ARGS_POINTER, args);
  SDL_SetNumberProperty(propid, SDL_PROP_PROCESS_CREATE_STDOUT_NUMBER, SDL_PROCESS_STDIO_APP);
  SDL_SetNumberProperty(propid, SDL_PROP_PROCESS_CREATE_STDIN_NUMBER, SDL_PROCESS_STDIO_APP);

  SDL_Process *proc = SDL_CreateProcessWithProperties(propid);
  if (!proc) {
    Doctor::LogError("DAP: Failed to start debug adapter process: %s", ctx->args[0].c_str());
    ctx->is_alive->store(false);
    delete ctx;
    return -1;
  }

  SDL_IOStream *in_stream = SDL_GetProcessInput(proc);
  SDL_IOStream *out_stream = SDL_GetProcessOutput(proc);

  if (!in_stream || !out_stream) {
    DapEndProcess(proc);
    ctx->is_alive->store(false);
    Doctor::LogError("DAP: Failed to open process IO streams");
    delete ctx;
    return -1;
  }

  ctx->is_alive->store(true);
  Doctor::LogInfo("DAP: Debug adapter started: %s", ctx->args[0].c_str());

  std::string read_buffer;
  read_buffer.reserve(16384);

  while (!ctx->should_stop->load() && ctx->msg_in->IsAlive()) {
    // 1. Write outgoing messages to adapter process stdin
    MsgQue::Packet out_pkt;
    while (ctx->msg_in->Peek(out_pkt)) {
      if (!out_pkt.empty()) {
        size_t written = 0;
        while (written < out_pkt.size()) {
          size_t n = SDL_WriteIO(in_stream, out_pkt.data() + written, out_pkt.size() - written);
          if (n == 0 || SDL_GetIOStatus(in_stream) == SDL_IO_STATUS_ERROR) break;
          written += n;
        }
        SDL_FlushIO(in_stream);
      }
    }

    // 2. Read incoming data from adapter process stdout
    char buf[4096];
    while (true) {
      size_t n = SDL_ReadIO(out_stream, buf, sizeof(buf));
      if (n == 0) break;
      read_buffer.append(buf, n);
      if (n < sizeof(buf)) break;
    }

    // 3. Parse Content-Length framed packets
    while (true) {
      size_t header_pos = read_buffer.find("Content-Length: ");
      if (header_pos == std::string::npos) {
        if (read_buffer.size() > 65536) {
          read_buffer.clear();
        }
        break;
      }

      size_t header_end = read_buffer.find("\r\n\r\n", header_pos);
      if (header_end == std::string::npos) {
        break;
      }

      size_t len_start = header_pos + 16;
      size_t len_end = read_buffer.find("\r\n", len_start);
      if (len_end == std::string::npos || len_end > header_end) {
        read_buffer.erase(0, header_end + 4);
        continue;
      }

      std::string len_str = read_buffer.substr(len_start, len_end - len_start);
      size_t content_len = 0;
      try {
        content_len = std::stoull(len_str);
      } catch (...) {
        read_buffer.erase(0, header_end + 4);
        continue;
      }

      size_t body_start = header_end + 4;
      if (read_buffer.size() < body_start + content_len) {
        break;
      }

      std::string packet_json = read_buffer.substr(body_start, content_len);
      read_buffer.erase(0, body_start + content_len);

      MsgQue::PacketView in_pkt = { (U8*)packet_json.data(), packet_json.size() };
      ctx->msg_out->Send(in_pkt);
    }

    SDL_Delay(5);
  }

  DapEndProcess(proc);
  ctx->is_alive->store(false);
  delete ctx;
  return 0;
#endif
}

DapClient::DapClient(std::vector<std::string> args)
  : adapter_args(std::move(args))
{
}

DapClient::~DapClient()
{
  Stop();
  msg_in.Del();
  msg_out.Del();
}

bool DapClient::Start()
{
  if (is_alive.load() || adapter_args.empty()) {
    return false;
  }

  should_stop.store(false);
  auto *ctx = new DapIoContext{
    .args = adapter_args,
    .is_alive = &is_alive,
    .should_stop = &should_stop,
    .msg_in = &msg_in,
    .msg_out = &msg_out
  };

  io_thread = SDL_CreateThread(DapIoThreadFunc, "DapIoThread", ctx);
  if (!io_thread) {
    delete ctx;
    return false;
  }
  return true;
}

void DapClient::Stop()
{
  // Join the I/O thread whether or not the adapter ever started: until it
  // returns, it writes to is_alive and uses the queues (so they're deleted
  // only after this, in the destructor).
  if (!io_thread) return;
  should_stop.store(true);
  SDL_WaitThread(io_thread, nullptr);
  io_thread = nullptr;
}

void DapClient::SendRawJson(const std::string &json_str)
{
  std::string payload = DapFormatPayload(json_str);
  MsgQue::PacketView pkt = { (U8*)payload.data(), payload.size() };
  msg_in.Send(pkt);
}

int DapClient::SendRequest(const std::string &command, cJSON *arguments)
{
  int seq = seq_counter++;
  pending_requests[seq] = command;

  cJSON *root = cJSON_CreateObject();
  cJSON_AddNumberToObject(root, "seq", seq);
  cJSON_AddStringToObject(root, "type", "request");
  cJSON_AddStringToObject(root, "command", command.c_str());
  if (arguments) {
    cJSON_AddItemToObject(root, "arguments", arguments);
  }

  char *rendered = cJSON_PrintUnformatted(root);
  if (rendered) {
    SendRawJson(rendered);
    free(rendered);
  }
  cJSON_Delete(root);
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
  return SendRequest("variables", args);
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

void DapClient::Update()
{
  MsgQue::Packet pkt;
  while (msg_out.Peek(pkt)) {
    if (!pkt.empty()) {
      std::string raw_json((char*)pkt.data(), pkt.size());
      HandleIncomingMessage(raw_json);
    }
  }
}

void DapClient::HandleIncomingMessage(const std::string &raw_json)
{
  cJSON *root = cJSON_ParseWithLength(raw_json.data(), raw_json.size());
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

  cJSON_Delete(root);
}

void DapClient::HandleResponse(cJSON *root)
{
  cJSON *cmd_item = cJSON_GetObjectItem(root, "command");
  cJSON *success_item = cJSON_GetObjectItem(root, "success");
  bool success = success_item ? cJSON_IsTrue(success_item) : false;

  std::string command = cmd_item && cJSON_IsString(cmd_item) ? cmd_item->valuestring : "";
  cJSON *body = cJSON_GetObjectItem(root, "body");

  if (!success) {
    Doctor::LogWarning("DAP: Command %s failed", command.c_str());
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
      if (on_threads_response) on_threads_response(result);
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
      if (on_stack_trace_response) on_stack_trace_response(result);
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
      if (on_scopes_response) on_scopes_response(result);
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
      cJSON *req_seq_i = cJSON_GetObjectItem(root, "request_seq");
      int req_seq = req_seq_i ? req_seq_i->valueint : 0;
      if (on_variables_response) on_variables_response(req_seq, result);
    }
  } else if (command == "evaluate" && body) {
    cJSON *res_i = cJSON_GetObjectItem(body, "result");
    std::string res_str = res_i && res_i->valuestring ? res_i->valuestring : "";
    if (on_evaluate_response) on_evaluate_response(res_str);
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
