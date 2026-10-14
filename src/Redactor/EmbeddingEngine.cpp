#include "EmbeddingEngine.hpp"
#include "Doctor/Doctor.hpp"
#include "Basics/Paths.hpp"
#include <cmath>
#include <filesystem>
#include <iostream>
#include <array>

static uint64_t Fnv1aHash(const std::string &s, uint64_t seed = 14695981039346656037ULL) {
  uint64_t h = seed;
  for (unsigned char c : s) {
    h ^= c;
    h *= 1099511628211ULL;
  }
  return h;
}

std::vector<float> EmbeddingEngine::ComputeHashEmbedding(const std::string &text, size_t dim) {
  if (dim == 0) return {};
  std::vector<float> vec(dim, 0.0f);
  if (text.empty()) return vec;

  // Simple tokenization
  std::vector<std::string> tokens;
  std::string cur;
  for (char c : text) {
    if (std::isalnum((unsigned char)c) || c == '_') {
      cur += (char)std::tolower((unsigned char)c);
    } else {
      if (!cur.empty()) {
        tokens.push_back(std::move(cur));
        cur.clear();
      }
    }
  }
  if (!cur.empty()) tokens.push_back(std::move(cur));
  if (tokens.empty()) return vec;

  for (const auto &token : tokens) {
    uint64_t h = Fnv1aHash(token);
    size_t idx = h % dim;
    float sign = (h & 0x8000000000000000ULL) ? 1.0f : -1.0f;
    vec[idx] += sign * 1.5f;

    if (token.size() >= 3) {
      for (size_t n = 3; n <= 4 && n <= token.size(); n++) {
        for (size_t i = 0; i + n <= token.size(); i++) {
          std::string sub = token.substr(i, n);
          uint64_t sub_h = Fnv1aHash(sub, 0xCBF29CE484222325ULL);
          size_t sub_idx = sub_h % dim;
          float sub_sign = (sub_h & 0x8000000000000000ULL) ? 1.0f : -1.0f;
          vec[sub_idx] += sub_sign * 0.5f;
        }
      }
    }
  }

  // L2 unit normalization
  double sum_sq = 0.0;
  for (float v : vec) sum_sq += v * v;
  float norm = (float)std::sqrt(sum_sq);
  if (norm > 1e-6f) {
    for (float &v : vec) v /= norm;
  }
  return vec;
}

EmbeddingEngine::EmbeddingEngine() = default;

EmbeddingEngine::~EmbeddingEngine() = default;

bool EmbeddingEngine::Init(const std::string &model_path, const std::string &vocab_path) {
  std::lock_guard<std::mutex> lock(mtx);
  ml_active = false;

#if defined(REDACTOR_HAS_ONNX)
  std::string resolved_model = model_path;
  std::string resolved_vocab = vocab_path;

  // Auto-discover model if path not specified or nonexistent
  if (resolved_model.empty() || !std::filesystem::exists(resolved_model)) {
    std::vector<std::string> model_candidates = {
      "models/all-MiniLM-L6-v2/model_quantized.onnx",
      "models/all-MiniLM-L6-v2/model.onnx",
      "models/model_quantized.onnx",
      "../models/all-MiniLM-L6-v2/model_quantized.onnx"
    };
    for (const auto &cand : model_candidates) {
      std::string path = Paths::Resource(cand);
      if (std::filesystem::exists(path)) {
        resolved_model = path;
        break;
      }
    }
  }

  // Auto-discover vocab if path not specified or nonexistent
  if (resolved_vocab.empty() || !std::filesystem::exists(resolved_vocab)) {
    std::vector<std::string> vocab_candidates = {
      "models/all-MiniLM-L6-v2/vocab.txt",
      "models/vocab.txt",
      "../models/all-MiniLM-L6-v2/vocab.txt"
    };
    for (const auto &cand : vocab_candidates) {
      std::string path = Paths::Resource(cand);
      if (std::filesystem::exists(path)) {
        resolved_vocab = path;
        break;
      }
    }
  }

  if (resolved_model.empty() || !std::filesystem::exists(resolved_model) ||
      resolved_vocab.empty() || !std::filesystem::exists(resolved_vocab)) {
    Doctor::LogInfo("EmbeddingEngine: ML model not found (searched models/all-MiniLM-L6-v2/). Using hash-based embeddings.");
    return false;
  }

  if (!tokenizer.LoadVocab(resolved_vocab)) {
    Doctor::LogWarning("EmbeddingEngine: Failed to load tokenizer vocab from %s", resolved_vocab.c_str());
    return false;
  }

  try {
    env = Box<Ort::Env>::Make(ORT_LOGGING_LEVEL_WARNING, "RedactorEmbedding");
    Ort::SessionOptions session_options;
    session_options.SetIntraOpNumThreads(2);
    session_options.SetGraphOptimizationLevel(GraphOptimizationLevel::ORT_ENABLE_ALL);

#ifdef _WIN32
    std::wstring wmodel = std::filesystem::path(resolved_model).wstring();
    session = Box<Ort::Session>::Make(*env, wmodel.c_str(), session_options);
#else
    session = Box<Ort::Session>::Make(*env, resolved_model.c_str(), session_options);
#endif
    mem_info = Box<Ort::MemoryInfo>::Make(Ort::MemoryInfo::CreateCpu(OrtArenaAllocator, OrtMemTypeDefault));

    ml_active = true;
    Doctor::LogInfo("EmbeddingEngine: Initialized ONNX model from %s (vocab: %zu tokens, dim: 384)",
                    resolved_model.c_str(), tokenizer.VocabSize());
    return true;
  } catch (const std::exception &e) {
    Doctor::LogError("EmbeddingEngine: Exception initializing ONNX runtime: %s", e.what());
    ml_active = false;
    return false;
  }
#else
  Doctor::LogInfo("EmbeddingEngine: ONNX runtime not compiled in. Using hash-based embeddings.");
  return false;
#endif
}

std::vector<float> EmbeddingEngine::Compute(const std::string &text) const {
  if (!ml_active) {
    return ComputeHashEmbedding(text, 64);
  }

#if defined(REDACTOR_HAS_ONNX)
  std::lock_guard<std::mutex> lock(mtx);
  if (!session || !mem_info) {
    return ComputeHashEmbedding(text, 64);
  }

  TokenizedSequence seq = tokenizer.Encode(text, 256);
  if (seq.input_ids.empty()) {
    return std::vector<float>(384, 0.0f);
  }

  size_t seq_len = seq.input_ids.size();
  std::array<int64_t, 2> shape = {1, (int64_t)seq_len};

  Ort::Value input_ids_tensor = Ort::Value::CreateTensor<int64_t>(
      *mem_info, seq.input_ids.data(), seq.input_ids.size(), shape.data(), shape.size());
  Ort::Value attention_mask_tensor = Ort::Value::CreateTensor<int64_t>(
      *mem_info, seq.attention_mask.data(), seq.attention_mask.size(), shape.data(), shape.size());
  Ort::Value token_type_ids_tensor = Ort::Value::CreateTensor<int64_t>(
      *mem_info, seq.token_type_ids.data(), seq.token_type_ids.size(), shape.data(), shape.size());

  const char* input_names[] = {"input_ids", "attention_mask", "token_type_ids"};
  Ort::Value input_tensors[] = {
      std::move(input_ids_tensor),
      std::move(attention_mask_tensor),
      std::move(token_type_ids_tensor)
  };
  const char* output_names[] = {"last_hidden_state"};

  try {
    auto output_tensors = session->Run(
        Ort::RunOptions{nullptr},
        input_names, input_tensors, 3,
        output_names, 1);

    if (output_tensors.empty() || !output_tensors[0].IsTensor()) {
      return ComputeHashEmbedding(text, 64);
    }

    float* output_data = output_tensors[0].GetTensorMutableData<float>();
    const size_t hidden_dim = 384;
    std::vector<float> pooled(hidden_dim, 0.0f);
    float mask_sum = 0.0f;

    for (size_t s = 0; s < seq_len; s++) {
      if (seq.attention_mask[s] == 1) {
        mask_sum += 1.0f;
        for (size_t h = 0; h < hidden_dim; h++) {
          pooled[h] += output_data[s * hidden_dim + h];
        }
      }
    }

    if (mask_sum > 0.0f) {
      for (size_t h = 0; h < hidden_dim; h++) {
        pooled[h] /= mask_sum;
      }
    }

    // L2 normalization
    double sum_sq = 0.0;
    for (float v : pooled) sum_sq += v * v;
    float norm = (float)std::sqrt(sum_sq);
    if (norm > 1e-6f) {
      for (float &v : pooled) v /= norm;
    }

    return pooled;
  } catch (const std::exception &e) {
    Doctor::LogWarning("EmbeddingEngine: Inference exception: %s. Falling back to hash.", e.what());
    return ComputeHashEmbedding(text, 64);
  }
#else
  return ComputeHashEmbedding(text, 64);
#endif
}

std::string EmbeddingEngine::GetBackendName() const {
  if (ml_active) {
    return "ONNX (all-MiniLM-L6-v2, 384d)";
  }
  return "Hash-based (64d fallback)";
}
