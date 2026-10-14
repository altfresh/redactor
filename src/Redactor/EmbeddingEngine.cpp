#include "EmbeddingEngine.hpp"
#include "Doctor/Doctor.hpp"
#include <cmath>
#include <cctype>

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

bool EmbeddingEngine::Init(const std::string &, const std::string &) {
  Doctor::LogInfo("EmbeddingEngine: Initialized hash-based embeddings (dim: 64)");
  return true;
}

std::vector<float> EmbeddingEngine::Compute(const std::string &text) const {
  return ComputeHashEmbedding(text, 64);
}

std::string EmbeddingEngine::GetBackendName() const {
  return "hash (fnv1a, 64d)";
}
