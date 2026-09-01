#include "LlmService.hpp"
#include "Doctor/Doctor.hpp"
#include "cJSON.h"

#include <algorithm>
#include <chrono>
#include <iostream>

#if !defined(REDACTOR_WEB)
#include <ixwebsocket/IXHttpClient.h>
#include <ixwebsocket/IXHttp.h>
#endif

LlmService::LlmService() = default;

LlmService::~LlmService() {
  Stop();
}

void LlmService::Init(const LlmConfig &cfg) {
  Stop();
  this->config = cfg;
  if (!config.enabled) return;

  running = true;
  worker_thread = std::thread(&LlmService::WorkerLoop, this);
  Doctor::LogInfo("LlmService: Initialized with provider=%s model=%s endpoint=%s",
                  config.provider.c_str(), config.model.c_str(), config.endpoint.c_str());
}

void LlmService::Stop() {
  bool was_running = running.exchange(false);
  if (was_running) {
    req_cv.notify_all();
    if (worker_thread.joinable()) {
      worker_thread.join();
    }
  }

  {
    std::lock_guard<std::mutex> lock1(req_mutex);
    std::queue<LlmRequest> empty_req;
    std::swap(pending_requests, empty_req);
  }
  {
    std::lock_guard<std::mutex> lock2(resp_mutex);
    std::queue<LlmResponse> empty_resp;
    std::swap(completed_responses, empty_resp);
  }
}

uint64_t LlmService::RequestCompletion(const std::string &prefix, const std::string &suffix,
                                       const std::string &filename, const std::string &language) {
  if (!running || !config.enabled) return 0;

  uint64_t req_id = next_request_id.fetch_add(1);

  LlmRequest req;
  req.id = req_id;
  req.prefix = prefix;
  req.suffix = suffix;
  req.filename = filename;
  req.language = language;

  {
    std::lock_guard<std::mutex> lock(req_mutex);
    // Keep at most 2 pending requests to prevent backlog
    while (pending_requests.size() >= 2) {
      pending_requests.pop();
    }
    pending_requests.push(std::move(req));
  }
  req_cv.notify_one();

  return req_id;
}

bool LlmService::PollResponse(LlmResponse &out_response) {
  std::lock_guard<std::mutex> lock(resp_mutex);
  if (completed_responses.empty()) return false;
  out_response = std::move(completed_responses.front());
  completed_responses.pop();
  return true;
}

void LlmService::PushResponse(const LlmResponse &resp) {
  std::lock_guard<std::mutex> lock(resp_mutex);
  completed_responses.push(resp);
}

std::string LlmService::FormatFimPrompt(const std::string &provider, const std::string &prefix,
                                        const std::string &suffix, const std::string &model) {
  std::string lower_model = model;
  for (auto &c : lower_model) c = std::tolower(c);

  if (provider == "ollama" || provider == "custom") {
    if (lower_model.find("qwen") != std::string::npos) {
      return "<|fim_prefix|>" + prefix + "<|fim_suffix|>" + suffix + "<|fim_middle|>";
    } else if (lower_model.find("deepseek") != std::string::npos) {
      return "<｜fim begin｜>" + prefix + "<｜fim hole｜>" + suffix + "<｜fim end｜>";
    } else if (lower_model.find("codestral") != std::string::npos || lower_model.find("mistral") != std::string::npos) {
      return "[PREFIX]" + prefix + "[SUFFIX]" + suffix + "[MIDDLE]";
    } else {
      return "<fim_prefix>" + prefix + "<fim_suffix>" + suffix + "<fim_middle>";
    }
  }

  return prefix;
}

std::string LlmService::BuildRequestBody(const LlmConfig &cfg, const std::string &prefix,
                                         const std::string &suffix, const std::string &) {
  cJSON *root = cJSON_CreateObject();
  cJSON_AddStringToObject(root, "model", cfg.model.c_str());

  if (cfg.provider == "ollama") {
    std::string prompt = FormatFimPrompt(cfg.provider, prefix, suffix, cfg.model);
    cJSON_AddStringToObject(root, "prompt", prompt.c_str());
    cJSON_AddBoolToObject(root, "stream", false);

    cJSON *options = cJSON_CreateObject();
    cJSON_AddNumberToObject(options, "num_predict", cfg.max_tokens);
    cJSON_AddNumberToObject(options, "temperature", cfg.temperature);
    cJSON_AddItemToObject(root, "options", options);
  } else {
    // OpenAI-compatible /v1/completions or FIM
    cJSON_AddStringToObject(root, "prompt", prefix.c_str());
    if (!suffix.empty()) {
      cJSON_AddStringToObject(root, "suffix", suffix.c_str());
    }
    cJSON_AddNumberToObject(root, "max_tokens", cfg.max_tokens);
    cJSON_AddNumberToObject(root, "temperature", cfg.temperature);
    cJSON_AddBoolToObject(root, "stream", false);
  }

  char *str = cJSON_PrintUnformatted(root);
  std::string result = str ? str : "{}";
  if (str) free(str);
  cJSON_Delete(root);
  return result;
}

std::string LlmService::ParseCompletionResponse(const std::string &provider, const std::string &raw_json) {
  cJSON *json = cJSON_Parse(raw_json.c_str());
  if (!json) return "";

  std::string result;

  if (provider == "ollama") {
    cJSON *resp_item = cJSON_GetObjectItem(json, "response");
    if (resp_item && cJSON_IsString(resp_item)) {
      result = resp_item->valuestring;
    }
  } else {
    cJSON *choices = cJSON_GetObjectItem(json, "choices");
    if (choices && cJSON_IsArray(choices) && cJSON_GetArraySize(choices) > 0) {
      cJSON *c0 = cJSON_GetArrayItem(choices, 0);
      cJSON *text_item = cJSON_GetObjectItem(c0, "text");
      if (text_item && cJSON_IsString(text_item)) {
        result = text_item->valuestring;
      } else {
        cJSON *msg_item = cJSON_GetObjectItem(c0, "message");
        if (msg_item) {
          cJSON *content = cJSON_GetObjectItem(msg_item, "content");
          if (content && cJSON_IsString(content)) {
            result = content->valuestring;
          }
        }
      }
    }
  }

  cJSON_Delete(json);
  return result;
}

void LlmService::WorkerLoop() {
  while (running) {
    LlmRequest req;
    {
      std::unique_lock<std::mutex> lock(req_mutex);
      req_cv.wait(lock, [this]() { return !running || !pending_requests.empty(); });
      if (!running) break;
      req = std::move(pending_requests.front());
      pending_requests.pop();
    }

    if (req.prefix.empty()) {
      LlmResponse res;
      res.id = req.id;
      res.success = false;
      res.error = "Empty prefix";
      PushResponse(res);
      continue;
    }

#if !defined(REDACTOR_WEB)
    try {
      ix::HttpClient httpClient;
      ix::HttpRequestArgsPtr args = httpClient.createRequest();
      args->extraHeaders["Content-Type"] = "application/json";
      if (!config.api_key.empty()) {
        args->extraHeaders["Authorization"] = "Bearer " + config.api_key;
      }
      args->connectTimeout = 3;
      args->transferTimeout = 6;

      std::string body = BuildRequestBody(config, req.prefix, req.suffix, req.filename);
      auto response = httpClient.post(config.endpoint, body, args);

      if (response && response->statusCode >= 200 && response->statusCode < 300) {
        std::string text = ParseCompletionResponse(config.provider, response->body);
        LlmResponse res;
        res.id = req.id;
        res.completion = text;
        res.success = !text.empty();
        PushResponse(res);
      } else {
        LlmResponse res;
        res.id = req.id;
        res.success = false;
        res.error = response ? response->errorMsg : "Request failed";
        PushResponse(res);
      }
    } catch (const std::exception &e) {
      LlmResponse res;
      res.id = req.id;
      res.success = false;
      res.error = e.what();
      PushResponse(res);
    }
#endif
  }
}
