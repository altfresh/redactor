#pragma once

#include "Redactor/Config.hpp"
#include "Redactor/ContextRetriever.hpp"
#include <string>
#include <vector>
#include <memory>
#include <atomic>
#include <mutex>
#include <queue>
#include <thread>
#include <condition_variable>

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
};

struct LlmResponse {
  uint64_t id = 0;
  LlmRequestKind kind = LlmRequestKind::COMPLETION;
  std::string completion;
  bool success = false;
  std::string error;
};

struct LlmChunk {
  uint64_t id = 0;
  std::string delta = {};
  bool is_done = false;
  bool success = true;
  std::string error = {};
};

class LlmService {
public:
  LlmConfig config;
  ContextRetriever retriever;

  LlmService();
  ~LlmService();

  void Init(const LlmConfig &cfg);
  void Stop();

  // Async FIM inline completion request: returns unique request ID
  uint64_t RequestCompletion(const std::string &prefix, const std::string &suffix,
                             const std::string &filename = "", const std::string &language = "");

  // Async instruction-based code edit request: returns unique request ID
  uint64_t RequestEdit(const std::string &instruction, const std::string &code_selection,
                       const std::string &filename = "", const std::string &language = "");

  // Non-blocking poll for finished full responses
  bool PollResponse(LlmResponse &out_response);

  // Non-blocking poll for real-time streaming token chunks
  bool PollChunk(LlmChunk &out_chunk);

  // Static prompt & serialization helpers (exposed for testing)
  static std::string FormatFimPrompt(const std::string &provider, const std::string &prefix,
                                     const std::string &suffix, const std::string &model);
  static std::string BuildRequestBody(const LlmConfig &cfg, const LlmRequest &req, bool stream = false);
  static std::string ParseCompletionResponse(const std::string &provider, const std::string &raw_json);
  static bool ParseStreamChunk(const std::string &provider, const std::string &raw_chunk,
                               std::string &out_delta, bool &out_done);

private:
  std::atomic<uint64_t> next_request_id{1};
  std::atomic<bool> running{false};

  std::mutex req_mutex;
  std::condition_variable req_cv;
  std::queue<LlmRequest> pending_requests;

  std::mutex resp_mutex;
  std::queue<LlmResponse> completed_responses;
  std::queue<LlmChunk> completed_chunks;

  std::thread worker_thread;
  void WorkerLoop();
  void PushResponse(const LlmResponse &resp);
  void PushChunk(const LlmChunk &chunk);
};
