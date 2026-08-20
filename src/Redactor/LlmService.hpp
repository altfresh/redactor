#pragma once

#include "Redactor/Config.hpp"
#include <string>
#include <vector>
#include <memory>
#include <atomic>
#include <mutex>
#include <queue>
#include <thread>
#include <condition_variable>

struct LlmRequest {
  uint64_t id = 0;
  std::string prefix;
  std::string suffix;
  std::string filename;
  std::string language;
};

struct LlmResponse {
  uint64_t id = 0;
  std::string completion;
  bool success = false;
  std::string error;
};

class LlmService {
public:
  LlmConfig config;

  LlmService();
  ~LlmService();

  void Init(const LlmConfig &cfg);
  void Stop();

  // Async request: returns unique request ID
  uint64_t RequestCompletion(const std::string &prefix, const std::string &suffix,
                             const std::string &filename = "", const std::string &language = "");
  
  // Non-blocking poll for finished responses on main UI thread
  bool PollResponse(LlmResponse &out_response);

  // Static prompt & serialization helpers (exposed for testing)
  static std::string FormatFimPrompt(const std::string &provider, const std::string &prefix,
                                     const std::string &suffix, const std::string &model);
  static std::string BuildRequestBody(const LlmConfig &cfg, const std::string &prefix,
                                      const std::string &suffix, const std::string &filename);
  static std::string ParseCompletionResponse(const std::string &provider, const std::string &raw_json);

private:
  std::atomic<uint64_t> next_request_id{1};
  std::atomic<bool> running{false};

  std::mutex req_mutex;
  std::condition_variable req_cv;
  std::queue<LlmRequest> pending_requests;

  std::mutex resp_mutex;
  std::queue<LlmResponse> completed_responses;

  std::thread worker_thread;
  void WorkerLoop();
  void PushResponse(const LlmResponse &resp);
};
