#include "LlmService.hpp"
#include "LSP/JsonWriter.hpp"
#include "Doctor/Doctor.hpp"
#include "Basics/Threads.hpp"
#include "cJSON.h"

#include <algorithm>
#include <chrono>
#include <iostream>
#include <sstream>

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

#ifdef REDACTOR_NO_THREADS
  Doctor::LogWarning("LlmService: not available in this build (it needs a worker thread)");
  return;
#endif

  running = true;
  worker_thread = std::thread(&LlmService::WorkerLoop, this);
  Doctor::LogInfo("LlmService: Initialized with provider=%s model=%s endpoint=%s",
                  config.provider.c_str(), config.model.c_str(), config.endpoint.c_str());
}

void LlmService::Stop() {
  bool was_running = false;
  {
    std::lock_guard<std::mutex> lock(req_mutex);
    was_running = running.exchange(false);
    std::queue<LlmRequest> empty_req;
    std::swap(pending_requests, empty_req);
  }
  if (was_running) {
    req_cv.notify_all();
    if (worker_thread.joinable()) {
      worker_thread.join();
    }
  }

  {
    std::lock_guard<std::mutex> lock2(resp_mutex);
    std::queue<LlmResponse> empty_resp;
    std::swap(completed_responses, empty_resp);
    std::queue<LlmChunk> empty_chunks;
    std::swap(completed_chunks, empty_chunks);
  }

  retriever.CloseFts();
}

uint64_t LlmService::RequestCompletion(const std::string &prefix, const std::string &suffix,
                                       const std::string &filename, const std::string &language) {
  if (!running || !config.enabled) return 0;

  uint64_t req_id = next_request_id.fetch_add(1);

  LlmRequest req;
  req.id = req_id;
  req.kind = LlmRequestKind::COMPLETION;
  req.prefix = prefix;
  req.suffix = suffix;
  req.filename = filename;
  req.language = language;

  // Retrieve project context using BM25
  std::string query = prefix.size() > 200 ? prefix.substr(prefix.size() - 200) : prefix;
  req.context_preamble = retriever.FormatContextPrompt(query, 2);

  {
    std::lock_guard<std::mutex> lock(req_mutex);
    while (pending_requests.size() >= 3) {
      pending_requests.pop();
    }
    pending_requests.push(std::move(req));
  }
  req_cv.notify_one();

  return req_id;
}

uint64_t LlmService::RequestEdit(const std::string &instruction, const std::string &code_selection,
                                 const std::string &filename, const std::string &language) {
  if (!running || !config.enabled) return 0;

  uint64_t req_id = next_request_id.fetch_add(1);

  LlmRequest req;
  req.id = req_id;
  req.kind = LlmRequestKind::INSTRUCTION_EDIT;
  req.instruction = instruction;
  req.prefix = code_selection;
  req.filename = filename;
  req.language = language;

  // Retrieve related project context for instruction
  req.context_preamble = retriever.FormatContextPrompt(instruction + " " + code_selection, 2);

  {
    std::lock_guard<std::mutex> lock(req_mutex);
    while (pending_requests.size() >= 3) {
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

bool LlmService::PollChunk(LlmChunk &out_chunk) {
  std::lock_guard<std::mutex> lock(resp_mutex);
  if (completed_chunks.empty()) return false;
  out_chunk = std::move(completed_chunks.front());
  completed_chunks.pop();
  return true;
}

void LlmService::PushResponse(const LlmResponse &resp) {
  std::lock_guard<std::mutex> lock(resp_mutex);
  completed_responses.push(resp);
}

void LlmService::PushChunk(const LlmChunk &chunk) {
  std::lock_guard<std::mutex> lock(resp_mutex);
  completed_chunks.push(chunk);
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
    } else if (lower_model.find("llama") != std::string::npos) {
      return "<PRE> " + prefix + " <SUF>" + suffix + " <MID>";
    } else {
      return "<fim_prefix>" + prefix + "<fim_suffix>" + suffix + "<fim_middle>";
    }
  }

  return prefix;
}

std::string LlmService::BuildRequestBody(const LlmConfig &cfg, const LlmRequest &req, bool stream) {
  JsonDocument root(cJSON_CreateObject());
  cJSON_AddStringToObject(root.root, "model", cfg.model.c_str());

  if (req.kind == LlmRequestKind::INSTRUCTION_EDIT) {
    std::string system_prompt =
      "You are an expert code editor. Follow the user's instructions to refactor, edit, or generate code. "
      "Output ONLY the modified replacement code without markdown code blocks, backticks, or explanations.";

    if (!req.context_preamble.empty()) {
      system_prompt += "\n\n" + req.context_preamble;
    }

    std::string user_prompt =
      "Instruction: " + req.instruction + "\n";
    if (!req.filename.empty()) {
      user_prompt += "File: " + req.filename + "\n";
    }
    user_prompt += "\nCode:\n" + req.prefix;

    if (cfg.provider == "ollama") {
      cJSON_AddStringToObject(root.root, "prompt", (system_prompt + "\n\n" + user_prompt).c_str());
      cJSON_AddBoolToObject(root.root, "stream", stream);

      cJSON *options = cJSON_CreateObject();
      cJSON_AddNumberToObject(options, "num_predict", cfg.max_tokens > 128 ? cfg.max_tokens : 512);
      cJSON_AddNumberToObject(options, "temperature", cfg.temperature);
      cJSON_AddItemToObject(root.root, "options", options);
    } else {
      // OpenAI / Chat completions format
      cJSON *messages = cJSON_CreateArray();

      cJSON *msg_sys = cJSON_CreateObject();
      cJSON_AddStringToObject(msg_sys, "role", "system");
      cJSON_AddStringToObject(msg_sys, "content", system_prompt.c_str());
      cJSON_AddItemToArray(messages, msg_sys);

      cJSON *msg_user = cJSON_CreateObject();
      cJSON_AddStringToObject(msg_user, "role", "user");
      cJSON_AddStringToObject(msg_user, "content", user_prompt.c_str());
      cJSON_AddItemToArray(messages, msg_user);

      cJSON_AddItemToObject(root.root, "messages", messages);
      cJSON_AddNumberToObject(root.root, "max_tokens", cfg.max_tokens > 128 ? cfg.max_tokens : 512);
      cJSON_AddNumberToObject(root.root, "temperature", cfg.temperature);
      cJSON_AddBoolToObject(root.root, "stream", stream);
    }
  } else {
    // FIM Inline Completion
    std::string prefix_with_ctx = req.context_preamble.empty() ? req.prefix : req.context_preamble + "\n" + req.prefix;

    if (cfg.provider == "ollama") {
      std::string prompt = FormatFimPrompt(cfg.provider, prefix_with_ctx, req.suffix, cfg.model);
      cJSON_AddStringToObject(root.root, "prompt", prompt.c_str());
      cJSON_AddBoolToObject(root.root, "stream", stream);

      cJSON *options = cJSON_CreateObject();
      cJSON_AddNumberToObject(options, "num_predict", cfg.max_tokens);
      cJSON_AddNumberToObject(options, "temperature", cfg.temperature);
      cJSON_AddItemToObject(root.root, "options", options);
    } else {
      // OpenAI-compatible completions
      cJSON_AddStringToObject(root.root, "prompt", prefix_with_ctx.c_str());
      if (!req.suffix.empty()) {
        cJSON_AddStringToObject(root.root, "suffix", req.suffix.c_str());
      }
      cJSON_AddNumberToObject(root.root, "max_tokens", cfg.max_tokens);
      cJSON_AddNumberToObject(root.root, "temperature", cfg.temperature);
      cJSON_AddBoolToObject(root.root, "stream", stream);
    }
  }

  std::string result = JsonPrint(root.root).value_or("{}");
  return result;
}

static std::string StripCodeFences(std::string text)
{
  if (text.rfind("```", 0) == 0) {
    size_t first_nl = text.find('\n');
    if (first_nl != std::string::npos) {
      text.erase(0, first_nl + 1);
    }
    size_t last_fence = text.rfind("```");
    if (last_fence != std::string::npos) {
      text.erase(last_fence);
    }
  }
  return text;
}

std::string LlmService::ParseCompletionResponse(const std::string &provider, const std::string &raw_json) {
  JsonDocument json(cJSON_Parse(raw_json.c_str()));
  if (!json.root) return "";

  std::string result;

  if (provider == "ollama") {
    cJSON *resp_item = cJSON_GetObjectItem(json.root, "response");
    if (resp_item && cJSON_IsString(resp_item)) {
      result = resp_item->valuestring;
    } else {
      cJSON *msg_item = cJSON_GetObjectItem(json.root, "message");
      if (msg_item) {
        cJSON *content = cJSON_GetObjectItem(msg_item, "content");
        if (content && cJSON_IsString(content)) {
          result = content->valuestring;
        }
      }
    }
  } else if (provider == "anthropic") {
    cJSON *content_arr = cJSON_GetObjectItem(json.root, "content");
    if (content_arr && cJSON_IsArray(content_arr) && cJSON_GetArraySize(content_arr) > 0) {
      cJSON *b0 = cJSON_GetArrayItem(content_arr, 0);
      cJSON *t_item = cJSON_GetObjectItem(b0, "text");
      if (t_item && cJSON_IsString(t_item)) {
        result = t_item->valuestring;
      }
    }
  } else {
    // OpenAI / Generic choices
    cJSON *choices = cJSON_GetObjectItem(json.root, "choices");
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

  return StripCodeFences(result);
}

bool LlmService::ParseStreamChunk(const std::string &provider, const std::string &raw_chunk,
                                  std::string &out_delta, bool &out_done)
{
  out_delta.clear();
  out_done = false;

  std::string trimmed = raw_chunk;
  if (trimmed.rfind("data: ", 0) == 0) {
    trimmed = trimmed.substr(6);
  }
  if (trimmed == "[DONE]" || trimmed.find("[DONE]") != std::string::npos) {
    out_done = true;
    return true;
  }

  JsonDocument json(cJSON_Parse(trimmed.c_str()));
  if (!json.root) return false;

  if (provider == "ollama") {
    cJSON *done_item = cJSON_GetObjectItem(json.root, "done");
    if (done_item && cJSON_IsBool(done_item)) {
      out_done = cJSON_IsTrue(done_item);
    }
    cJSON *resp_item = cJSON_GetObjectItem(json.root, "response");
    if (resp_item && cJSON_IsString(resp_item)) {
      out_delta = resp_item->valuestring;
    }
  } else if (provider == "anthropic") {
    cJSON *type_item = cJSON_GetObjectItem(json.root, "type");
    if (type_item && cJSON_IsString(type_item)) {
      std::string t = type_item->valuestring;
      if (t == "message_stop") out_done = true;
      if (t == "content_block_delta") {
        cJSON *delta = cJSON_GetObjectItem(json.root, "delta");
        if (delta) {
          cJSON *text_item = cJSON_GetObjectItem(delta, "text");
          if (text_item && cJSON_IsString(text_item)) {
            out_delta = text_item->valuestring;
          }
        }
      }
    }
  } else {
    // OpenAI SSE format
    cJSON *choices = cJSON_GetObjectItem(json.root, "choices");
    if (choices && cJSON_IsArray(choices) && cJSON_GetArraySize(choices) > 0) {
      cJSON *c0 = cJSON_GetArrayItem(choices, 0);
      cJSON *delta = cJSON_GetObjectItem(c0, "delta");
      if (delta) {
        cJSON *content = cJSON_GetObjectItem(delta, "content");
        if (content && cJSON_IsString(content)) {
          out_delta = content->valuestring;
        }
      }
      cJSON *finish = cJSON_GetObjectItem(c0, "finish_reason");
      if (finish && cJSON_IsString(finish) && finish->valuestring != nullptr) {
        out_done = true;
      }
    }
  }

  return !out_delta.empty() || out_done;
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

    if (req.prefix.empty() && req.instruction.empty()) {
      LlmResponse res;
      res.id = req.id;
      res.kind = req.kind;
      res.success = false;
      res.error = "Empty prompt";
      PushResponse(res);
      continue;
    }

#if !defined(REDACTOR_WEB)
    try {
      ix::HttpClient httpClient;
      ix::HttpRequestArgsPtr args = httpClient.createRequest();
      args->extraHeaders["Content-Type"] = "application/json";
      if (!config.api_key.empty()) {
        if (config.provider == "anthropic") {
          args->extraHeaders["x-api-key"] = config.api_key;
          args->extraHeaders["anthropic-version"] = "2023-06-01";
        } else {
          args->extraHeaders["Authorization"] = "Bearer " + config.api_key;
        }
      }
      args->connectTimeout = 4;
      args->transferTimeout = 15;

      std::string body = BuildRequestBody(config, req, false);
      auto response = httpClient.post(config.endpoint, body, args);

      if (response && response->statusCode >= 200 && response->statusCode < 300) {
        std::string text = ParseCompletionResponse(config.provider, response->body);

        // Stream parsed completion out in tokens / words for progressive rendering
        std::istringstream word_stream(text);
        std::string token;
        while (word_stream >> token) {
          PushChunk({.id = req.id, .delta = token + " ", .is_done = false, .success = true});
        }
        PushChunk({.id = req.id, .delta = "", .is_done = true, .success = true});

        LlmResponse res;
        res.id = req.id;
        res.kind = req.kind;
        res.completion = text;
        res.success = !text.empty();
        PushResponse(res);
      } else {
        std::string err = response ? response->errorMsg : "Request failed";
        PushChunk({.id = req.id, .is_done = true, .success = false, .error = err});
        LlmResponse res;
        res.id = req.id;
        res.kind = req.kind;
        res.success = false;
        res.error = err;
        PushResponse(res);
      }
    } catch (const std::exception &e) {
      PushChunk({.id = req.id, .is_done = true, .success = false, .error = e.what()});
      LlmResponse res;
      res.id = req.id;
      res.kind = req.kind;
      res.success = false;
      res.error = e.what();
      PushResponse(res);
    }
#endif
  }
}
