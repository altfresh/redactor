#pragma once

#include "DapTypes.hpp"
#include "Basics/Box.hpp"
#include "Rpc/JsonRpc.hpp"
#include "cJSON.h"
#include <functional>
#include <string>
#include <unordered_map>
#include <vector>

struct DapClient {
  std::vector<std::string> adapter_args;
  Box<JsonRpc> rpc; // the adapter process and its I/O thread, from Start() to Stop()

  int seq_counter = 1;
  // Each variables request's seq -> the variablesReference it asked for, until
  // its response comes back (the response only echoes the seq).
  std::unordered_map<int, int> variables_refs_by_seq;

  // Callbacks for events
  std::function<void(const DapStoppedEvent &)> on_stopped;
  std::function<void(const DapOutputEvent &)> on_output;
  std::function<void()> on_initialized;
  std::function<void()> on_continued;
  std::function<void(int exit_code)> on_exited;
  std::function<void()> on_terminated;

  // Callbacks for response handling
  std::function<void(std::vector<DapThread>)> on_threads_response;
  std::function<void(std::vector<DapStackFrame>)> on_stack_trace_response;
  std::function<void(std::vector<DapScope>)> on_scopes_response;
  std::function<void(int variables_ref, std::vector<DapVariable>)> on_variables_response;
  std::function<void(std::string result)> on_evaluate_response;
  // A response with success=false: the command name and the adapter's message.
  std::function<void(const std::string &command, const std::string &message)> on_failed_response;

  DapClient(std::vector<std::string> args = {});
  ~DapClient();

  // Launches the adapter (asynchronously); false if started already or no command.
  bool Start();
  // Ends the session; the adapter is killed and reaped in the background.
  void Stop();
  // Started, and the adapter neither failed to launch nor exited.
  bool IsRunning() const;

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
  // Returns whether any message was processed (a change the UI should show).
  bool Update();

  // Message parsing helpers (public for testing)
  void HandleIncomingMessage(const std::string &raw_json);
  void HandleResponse(cJSON *root);
  void HandleEvent(cJSON *root);
};
