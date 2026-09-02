#include "test_common.hpp"
#include "Redactor/LlmService.hpp"
#include "cJSON.h"
#include <cassert>
#include <string>

void test_llm_service()
{
  // 1. Test FIM prompt formatting
  std::string prefix = "def add(a, b):\n";
  std::string suffix = "\n    return a + b";

  std::string qwen_prompt = LlmService::FormatFimPrompt("ollama", prefix, suffix, "qwen2.5-coder:1.5b");
  assert(qwen_prompt == "<|fim_prefix|>def add(a, b):\n<|fim_suffix|>\n    return a + b<|fim_middle|>");

  std::string ds_prompt = LlmService::FormatFimPrompt("ollama", prefix, suffix, "deepseek-coder:1.3b");
  assert(ds_prompt == "<｜fim begin｜>def add(a, b):\n<｜fim hole｜>\n    return a + b<｜fim end｜>");

  std::string codestral_prompt = LlmService::FormatFimPrompt("ollama", prefix, suffix, "codestral-latest");
  assert(codestral_prompt == "[PREFIX]def add(a, b):\n[SUFFIX]\n    return a + b[MIDDLE]");

  std::string generic_prompt = LlmService::FormatFimPrompt("ollama", prefix, suffix, "starcoder2:3b");
  assert(generic_prompt == "<fim_prefix>def add(a, b):\n<fim_suffix>\n    return a + b<fim_middle>");

  // 2. Test Request Body Building (Ollama)
  LlmConfig ollama_cfg;
  ollama_cfg.enabled = true;
  ollama_cfg.provider = "ollama";
  ollama_cfg.endpoint = "http://localhost:11434/api/generate";
  ollama_cfg.model = "qwen2.5-coder:1.5b";
  ollama_cfg.max_tokens = 64;
  ollama_cfg.temperature = 0.2f;

  std::string ollama_body = LlmService::BuildRequestBody(ollama_cfg, prefix, suffix, "test.py");
  cJSON *o_json = cJSON_Parse(ollama_body.c_str());
  assert(o_json != nullptr);
  assert(std::string(cJSON_GetObjectItem(o_json, "model")->valuestring) == "qwen2.5-coder:1.5b");
  assert(std::string(cJSON_GetObjectItem(o_json, "prompt")->valuestring) == qwen_prompt);
  assert(cJSON_GetObjectItem(o_json, "stream")->valueint == 0); // false
  cJSON *options = cJSON_GetObjectItem(o_json, "options");
  assert(options != nullptr);
  assert(cJSON_GetObjectItem(options, "num_predict")->valueint == 64);
  cJSON_Delete(o_json);

  // 3. Test Request Body Building (OpenAI)
  LlmConfig openai_cfg;
  openai_cfg.enabled = true;
  openai_cfg.provider = "openai";
  openai_cfg.endpoint = "https://api.openai.com/v1/completions";
  openai_cfg.model = "gpt-4o-mini";
  openai_cfg.max_tokens = 128;
  openai_cfg.temperature = 0.1f;

  std::string openai_body = LlmService::BuildRequestBody(openai_cfg, prefix, suffix, "test.py");
  cJSON *oa_json = cJSON_Parse(openai_body.c_str());
  assert(oa_json != nullptr);
  assert(std::string(cJSON_GetObjectItem(oa_json, "model")->valuestring) == "gpt-4o-mini");
  assert(std::string(cJSON_GetObjectItem(oa_json, "prompt")->valuestring) == prefix);
  assert(std::string(cJSON_GetObjectItem(oa_json, "suffix")->valuestring) == suffix);
  assert(cJSON_GetObjectItem(oa_json, "max_tokens")->valueint == 128);
  cJSON_Delete(oa_json);

  // 4. Test Response Parsing
  std::string raw_ollama_resp = "{\"model\":\"qwen2.5-coder\",\"response\":\"    return a + b\",\"done\":true}";
  std::string parsed_ollama = LlmService::ParseCompletionResponse("ollama", raw_ollama_resp);
  assert(parsed_ollama == "    return a + b");

  std::string raw_openai_resp = "{\"id\":\"cmpl-1\",\"choices\":[{\"text\":\"    return a + b\",\"index\":0}]}";
  std::string parsed_openai = LlmService::ParseCompletionResponse("openai", raw_openai_resp);
  assert(parsed_openai == "    return a + b");

  std::string raw_chat_resp = "{\"id\":\"chat-1\",\"choices\":[{\"message\":{\"role\":\"assistant\",\"content\":\"    return a + b\"}}]}";
  std::string parsed_chat = LlmService::ParseCompletionResponse("openai", raw_chat_resp);
  assert(parsed_chat == "    return a + b");

  // 5. Test LlmService Lifecycle & Queue
  LlmService service;
  assert(service.RequestCompletion("prefix", "suffix") == 0); // Not initialized/disabled

  service.Init(ollama_cfg);
  uint64_t id1 = service.RequestCompletion(prefix, suffix, "test.py");
  assert(id1 > 0);

  LlmResponse out_resp;
  // Polling without waiting should safely return false or any finished response
  (void)service.PollResponse(out_resp);

  service.Stop();
  assert(service.RequestCompletion(prefix, suffix) == 0);
}
REGISTER_TEST(test_llm_service);
