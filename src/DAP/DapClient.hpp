#pragma once

#include "DapTypes.hpp"
#include "Basics/MsgQue.hpp"
#include "cJSON.h"
#include <atomic>
#include <functional>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

struct SDL_Thread;
struct SDL_Process;

struct DapClient {
  struct PendingRequest {
    int seq = 0;
    std::string command;
  };

  std::vector<std::string> adapter_args;
  std::atomic<bool> is_alive{false};
  std::atomic<bool> should_stop{false};

  MsgQue msg_in;   // UI -> Adapter process
  MsgQue msg_out;  // Adapter process -> UI
  SDL_Thread *io_thread = nullptr;

  int seq_counter = 1;
  std::unordered_map<int, std::string> pending_requests;

  // Callbacks for events
  std::function<void(const DapStoppedEvent &)> on_stopped;
  std::function<void(const DapOutputEvent &)> on_output;
  std::function<void()> on_initialized;
  std::function<void()> on_continued;
  std::function<void(int exit_code)> on_exited;
  std::function<void()> on_terminated;

  // Callbacks for response handling
  std::function<void(const std::vector<DapThread> &)> on_threads_response;
  std::function<void(const std::vector<DapStackFrame> &)> on_stack_trace_response;
  std::function<void(const std::vector<DapScope> &)> on_scopes_response;
  std::function<void(int variables_ref, const std::vector<DapVariable> &)> on_variables_response;
  std::function<void(const std::string &result)> on_evaluate_response;

  DapClient(std::vector<std::string> args = {});
  ~DapClient();

  bool Start();
  void Stop();

  // Low-level message sending
  void SendRawJson(const std::string &json_str);
  int SendRequest(const std::string &command, cJSON *arguments = nullptr);

  // DAP protocol commands
  int Initialize(const std::string &adapter_id = "redactor");
  int Launch(const std::string &program, const std::vector<std::string> &args = {}, const std::string &cwd = "", bool stop_on_entry = false);
  int Attach(int port = 5678, const std::string &host = "127.0.0.1");
  int SetBreakpoints(const std::string &file, const std::vector<int> &lines);
  int ConfigurationDone();
  int Continue(int thread_id = 0);
  int Next(int thread_id = 0);       // Step Over
  int StepIn(int thread_id = 0);     // Step Into
  int StepOut(int thread_id = 0);    // Step Out
  int Pause(int thread_id = 0);
  int Disconnect(bool terminate_debuggee = true);
  int Terminate();
  int RequestThreads();
  int RequestStackTrace(int thread_id, int start_frame = 0, int levels = 20);
  int RequestScopes(int frame_id);
  int RequestVariables(int variables_reference);
  int Evaluate(const std::string &expression, int frame_id = 0);

  // Poll incoming messages (called from main UI frame)
  void Update();

  // Message parsing helpers (public for testing)
  void HandleIncomingMessage(const std::string &raw_json);
  void HandleResponse(cJSON *root);
  void HandleEvent(cJSON *root);
};
