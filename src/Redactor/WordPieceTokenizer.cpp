#include "WordPieceTokenizer.hpp"
#include <fstream>
#include <cctype>
#include <algorithm>

WordPieceTokenizer::WordPieceTokenizer(const std::string &vocab_path) {
  LoadVocab(vocab_path);
}

bool WordPieceTokenizer::LoadVocab(const std::string &vocab_path) {
  vocab.clear();
  std::ifstream infile(vocab_path);
  if (!infile.is_open()) return false;

  std::string line;
  int64_t idx = 0;
  while (std::getline(infile, line)) {
    // Strip trailing \r if any
    while (!line.empty() && (line.back() == '\r' || line.back() == '\n')) {
      line.pop_back();
    }
    if (!line.empty()) {
      vocab[line] = idx;
      if (line == "[PAD]") pad_token_id = idx;
      else if (line == "[UNK]") unk_token_id = idx;
      else if (line == "[CLS]") cls_token_id = idx;
      else if (line == "[SEP]") sep_token_id = idx;
    }
    idx++;
  }
  return !vocab.empty();
}

bool WordPieceTokenizer::IsPunctuation(char c) {
  if ((c >= 33 && c <= 47) || (c >= 58 && c <= 64) ||
      (c >= 91 && c <= 96) || (c >= 123 && c <= 126)) {
    return true;
  }
  return false;
}

std::vector<std::string> WordPieceTokenizer::BasicTokenize(const std::string &text) const {
  std::vector<std::string> tokens;
  std::string cur;

  for (size_t i = 0; i < text.size(); i++) {
    char c = text[i];
    if (std::isspace((unsigned char)c)) {
      if (!cur.empty()) {
        tokens.push_back(std::move(cur));
        cur.clear();
      }
    } else if (IsPunctuation(c)) {
      if (!cur.empty()) {
        tokens.push_back(std::move(cur));
        cur.clear();
      }
      tokens.emplace_back(1, c);
    } else {
      cur += (char)std::tolower((unsigned char)c);
    }
  }

  if (!cur.empty()) {
    tokens.push_back(std::move(cur));
  }
  return tokens;
}

std::vector<int64_t> WordPieceTokenizer::WordPieceTokenize(const std::vector<std::string> &words) const {
  std::vector<int64_t> token_ids;

  for (const auto &word : words) {
    if (word.size() > 100) {
      token_ids.push_back(unk_token_id);
      continue;
    }

    size_t start = 0;
    bool is_bad = false;
    std::vector<int64_t> sub_tokens;

    while (start < word.size()) {
      size_t end = word.size();
      std::string cur_substr;
      bool found = false;

      while (start < end) {
        std::string substr = word.substr(start, end - start);
        if (start > 0) {
          substr = "##" + substr;
        }
        auto it = vocab.find(substr);
        if (it != vocab.end()) {
          cur_substr = substr;
          sub_tokens.push_back(it->second);
          found = true;
          break;
        }
        end--;
      }

      if (!found) {
        is_bad = true;
        break;
      }
      start = end;
    }

    if (is_bad) {
      token_ids.push_back(unk_token_id);
    } else {
      token_ids.insert(token_ids.end(), sub_tokens.begin(), sub_tokens.end());
    }
  }

  return token_ids;
}

TokenizedSequence WordPieceTokenizer::Encode(const std::string &text, size_t max_seq_len) const {
  TokenizedSequence seq;
  if (!IsLoaded() || max_seq_len < 3) return seq;

  auto words = BasicTokenize(text);
  auto inner_ids = WordPieceTokenize(words);

  // Reserve room for [CLS] and [SEP]
  size_t max_inner = max_seq_len - 2;
  if (inner_ids.size() > max_inner) {
    inner_ids.resize(max_inner);
  }

  seq.input_ids.reserve(inner_ids.size() + 2);
  seq.attention_mask.reserve(inner_ids.size() + 2);
  seq.token_type_ids.reserve(inner_ids.size() + 2);

  // [CLS]
  seq.input_ids.push_back(cls_token_id);
  seq.attention_mask.push_back(1);
  seq.token_type_ids.push_back(0);

  // Tokens
  for (int64_t id : inner_ids) {
    seq.input_ids.push_back(id);
    seq.attention_mask.push_back(1);
    seq.token_type_ids.push_back(0);
  }

  // [SEP]
  seq.input_ids.push_back(sep_token_id);
  seq.attention_mask.push_back(1);
  seq.token_type_ids.push_back(0);

  return seq;
}
