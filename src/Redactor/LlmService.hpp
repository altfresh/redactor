#pragma once

#include "Basics/Lifeline.hpp"
#include "Basics/MainInbox.hpp"
#include "Redactor/Config.hpp"
#include "Redactor/ContextRetriever.hpp"
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>

namespace ix { struct HttpRequestArgs; }

enum class LlmRequestKind {
  COMPLETION,
  INSTRUCTION_EDIT,
  EXPLAIN
};

struct LlmRequest {
  uint64_t id = 0;
  LlmRequestKind kind = LlmRequestKind::COMPLETION;
  std::string prefix = {};
  std::string suffix = {};
  std::string instruction = {};
  std::string filename = {};
  std::string language = {};
  std::string context_preamble = {};
  // Cancelled: not sent, or aborted mid-transfer, and nothing of it delivered.
  CancelToken cancel = {};
};

struct LlmResponse {
  uint64_t id = 0;
  LlmRequestKind kind = LlmRequestKind::COMPLETION;
  std::string completion = {};
  bool success = false;
  std::string error = {};
};

struct LlmChunk {
  uint64_t id = 0;
  std::string delta = {};
  bool is_done = false;
  bool success = true;
  std::string error = {};
};

// Where a request's answer goes: called on the main thread, from the
// MainInbox's Drain, while `owner` lives. Any number of on_chunk calls, then
// one on_response, the last thing delivered for the request (unless it is
// cancelled, or the owner is gone: then nothing more).
struct LlmReply {
  Lifeline::Watch owner = {}; // required: an empty one never hears back
  std::function<void(const LlmChunk &)> on_chunk = {};
  std::function<void(const LlmResponse &)> on_response = {};
};

// Talks to the model on a worker thread and hands each answer to the main
// thread through `inbox`, to the LlmReply its request was made with. Main
// thread only, but for the static helpers.
class LlmService {
public:
  LlmConfig config;
  ContextRetriever retriever;

  // `inbox` outlives this (the app's: RedactorApp::main_inbox; a test makes
  // its own and drains it).
  explicit LlmService(MainInbox &inbox);
  ~LlmService();
  LlmService(const LlmService &) = delete;
  LlmService &operator=(const LlmService &) = delete;

  void Init(const LlmConfig &cfg);
  // Aborts the request in flight (an HTTP transfer is cut off, not waited
  // out) and drops the waiting ones: none of them delivers anything, now or
  // later. Returns once the worker is gone.
  void Stop();

  // Async FIM inline completion request: returns its id, 0 if not sent (the
  // service is off; `reply` then hears nothing).
  uint64_t RequestCompletion(LlmReply reply, const std::string &prefix, const std::string &suffix,
                             const std::string &filename = "", const std::string &language = "");

  // Async instruction-based code edit request: returns its id, or 0.
  uint64_t RequestEdit(LlmReply reply, const std::string &instruction, const std::string &code_selection,
                       const std::string &filename = "", const std::string &language = "");

  // The request's reply hears nothing more; it's not sent if it's still
  // waiting, and cut off if it's in flight. No-op for 0 or one that's done.
  void Cancel(uint64_t id);

  // How many requests may still deliver something (for tests).
  size_t Outstanding() const { return this->routes.size(); }

  // Static prompt & serialization helpers (exposed for testing)
  static std::string FormatFimPrompt(const std::string &provider, const std::string &prefix,
                                     const std::string &suffix, const std::string &model);
  static std::string BuildRequestBody(const LlmConfig &cfg, const LlmRequest &req, bool stream = false);
  static std::string ParseCompletionResponse(const std::string &provider, const std::string &raw_json);
  static bool ParseStreamChunk(const std::string &provider, const std::string &raw_chunk,
                               std::string &out_delta, bool &out_done);

private:
  struct Route {
    LlmReply reply;
    CancelToken cancel; // the request's
  };

  MainInbox &inbox;
  uint64_t next_request_id = 1;
  std::atomic<bool> running{false};
  // Requests not yet answered, by id. Main thread only.
  std::unordered_map<uint64_t, Route> routes;

  std::mutex req_mutex;
  std::condition_variable req_cv;
  std::deque<LlmRequest> pending_requests;  // under req_mutex
  uint64_t in_flight_id = 0;                // under req_mutex
  ix::HttpRequestArgs *in_flight = nullptr; // under req_mutex: its transfer, while it runs

  std::thread worker_thread;
  void WorkerLoop();
  uint64_t Enqueue(LlmRequest req, LlmReply reply);
  // Worker thread: hands these to the main thread, dropped there if `req`
  // was cancelled by then.
  void PostChunk(const LlmRequest &req, LlmChunk chunk);
  void PostResponse(const LlmRequest &req, LlmResponse resp);
  // Main thread, from the inbox.
  void DeliverChunk(const LlmChunk &chunk);
  void DeliverResponse(const LlmResponse &resp);
};
