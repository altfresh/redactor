#pragma once

#include <string>
#include <vector>

class EmbeddingEngine {
public:
  EmbeddingEngine();
  ~EmbeddingEngine();

  bool Init(const std::string &model_path = "", const std::string &vocab_path = "");
  std::vector<float> Compute(const std::string &text) const;

  bool IsMlActive() const { return false; }
  size_t GetDimension() const { return 64; }
  std::string GetBackendName() const;

  // Hash-based embedding projection (FNV-1a)
  static std::vector<float> ComputeHashEmbedding(const std::string &text, size_t dim = 64);
};
