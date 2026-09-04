#pragma once

#include <string>
#include <vector>
#include <unordered_map>
#include <cstdint>

struct TokenizedSequence {
  std::vector<int64_t> input_ids;
  std::vector<int64_t> attention_mask;
  std::vector<int64_t> token_type_ids;
};

class WordPieceTokenizer {
public:
  WordPieceTokenizer() = default;
  explicit WordPieceTokenizer(const std::string &vocab_path);

  bool LoadVocab(const std::string &vocab_path);
  bool IsLoaded() const { return !vocab.empty(); }
  size_t VocabSize() const { return vocab.size(); }

  std::vector<std::string> BasicTokenize(const std::string &text) const;
  std::vector<int64_t> WordPieceTokenize(const std::vector<std::string> &words) const;
  TokenizedSequence Encode(const std::string &text, size_t max_seq_len = 256) const;

  int64_t pad_token_id = 0;
  int64_t unk_token_id = 100;
  int64_t cls_token_id = 101;
  int64_t sep_token_id = 102;

private:
  std::unordered_map<std::string, int64_t> vocab;
  static bool IsPunctuation(char c);
};
