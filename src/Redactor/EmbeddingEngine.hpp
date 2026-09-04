#pragma once

#include <string>
#include <vector>
#include <memory>
#include <mutex>
#include "WordPieceTokenizer.hpp"

#if defined(REDACTOR_HAS_ONNX)
#include <onnxruntime_cxx_api.h>
#endif

class EmbeddingEngine {
public:
  EmbeddingEngine();
  ~EmbeddingEngine();

  bool Init(const std::string &model_path = "", const std::string &vocab_path = "");
  std::vector<float> Compute(const std::string &text) const;

  bool IsMlActive() const { return ml_active; }
  size_t GetDimension() const { return ml_active ? 384 : 64; }
  std::string GetBackendName() const;

  // Static fallback embedding (FNV-1a hash projection)
  static std::vector<float> ComputeHashEmbedding(const std::string &text, size_t dim = 64);

private:
  mutable std::mutex mtx;
  bool ml_active = false;
  WordPieceTokenizer tokenizer;

#if defined(REDACTOR_HAS_ONNX)
  std::unique_ptr<Ort::Env> env;
  std::unique_ptr<Ort::Session> session;
  std::unique_ptr<Ort::MemoryInfo> mem_info;
#endif
};
