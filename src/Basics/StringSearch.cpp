#include "StringSearch.hpp"
#include <algorithm>
#include <cctype>
#include <cstring>
#include <string>

auto FuzzyMatch(std::string_view needle, std::string_view text) -> bool
{
  if (needle.empty()) return true;
  size_t i = 0;
  for (char c : text) {
    if ((char)std::tolower((unsigned char)c) == needle[i]) {
      i++;
      if (i == needle.size()) return true;
    }
  }
  return false;
}

auto FindAllMatches(std::string_view text, std::string_view query, bool case_sensitive) -> std::vector<std::pair<size_t, size_t>>
{
  std::vector<std::pair<size_t, size_t>> matches;
  if (query.empty()) return matches;

  size_t pos = 0;
  if (case_sensitive) {
    while ((pos = text.find(query, pos)) != std::string_view::npos) {
      matches.push_back({pos, query.size()});
      pos += query.size();
    }
    return matches;
  }

  // Case-insensitive: scan byte by byte rather than reuse std::string_view's
  // find, since there's no case-insensitive overload. `pos` is both the scan
  // cursor and, on a match, gets advanced past the whole match — advancing
  // by only 1 on a non-match keeps this from re-testing the same start
  // position twice, and crucially guarantees `pos` strictly increases every
  // iteration either way, so the loop always terminates.
  while (pos + query.size() <= text.size()) {
    bool match = true;
    for (size_t j = 0; j < query.size(); j++) {
      if (std::tolower((unsigned char)text[pos + j]) != std::tolower((unsigned char)query[j])) {
        match = false;
        break;
      }
    }
    if (match) {
      matches.push_back({pos, query.size()});
      pos += query.size();
    } else {
      pos++;
    }
  }
  return matches;
}

static bool _SsIsWordChar(char c)
{
  return std::isalnum((unsigned char)c) || c == '_';
}

SearchMatcher::SearchMatcher(std::string_view query, const SearchOptions &options)
  : query_(query), options_(options)
{
  if (query.empty()) return;
  if (!options.regex) {
    bool ascii = std::all_of(query.begin(), query.end(), [](char c) { return (unsigned char)c < 0x80; });
    if (options.match_case || ascii) return;
    std::string escaped;
    for (char c : query) {
      if (c && std::strchr("\\^$.|?*+()[]{}/", c)) escaped += '\\';
      escaped += c;
    }
    folding_ = Box<JsRegex>::Make(escaped, true, options.whole_word);
    if (!folding_->Ok()) folding_ = {};  // no engine (a build without QuickJS): ASCII folding only
    return;
  }
  regex_ = Box<JsRegex>::Make(query, !options.match_case, options.whole_word);
  if (!regex_->Ok()) error_ = regex_->Error();
}

auto SearchMatcher::FindAll(std::string_view text, bool keep_empty) const -> std::vector<std::pair<size_t, size_t>>
{
  std::vector<std::pair<size_t, size_t>> matches;
  if (query_.empty() || !Ok()) return matches;
  if (regex_) return regex_->FindAll(text, keep_empty);
  if (folding_) return folding_->FindAll(text);

  for (auto [pos, len] : FindAllMatches(text, query_, options_.match_case)) {
    if (options_.whole_word) {
      bool before = pos > 0 && _SsIsWordChar(text[pos - 1]);
      bool after = pos + len < text.size() && _SsIsWordChar(text[pos + len]);
      if (before || after) continue;
    }
    matches.push_back({pos, len});
  }
  return matches;
}

auto SearchMatcher::Expand(std::string_view text, size_t pos, std::string_view replacement) const -> std::string
{
  if (!regex_) return std::string(replacement);
  return regex_->Expand(text, pos, replacement);
}

auto RankPaths(const std::vector<std::string_view> &paths, std::string_view query, size_t limit) -> std::vector<size_t>
{
  auto lower = [](std::string_view text) {
    std::string out(text);
    for (char &c : out) c = (char)std::tolower((unsigned char)c);
    return out;
  };
  std::string q = lower(query);
  std::vector<std::pair<int, size_t>> ranked; // (rank, index)
  for (size_t i = 0; i < paths.size(); i++) {
    std::string path = lower(paths[i]);
    size_t slash = path.find_last_of("/\\");
    std::string_view name = slash == std::string::npos ? std::string_view(path) : std::string_view(path).substr(slash + 1);
    int rank = -1;
    if (name.rfind(q, 0) == 0) {
      rank = 0;
    } else if (name.find(q) != std::string_view::npos) {
      rank = 1;
    } else if (path.find(q) != std::string::npos) {
      rank = 2;
    } else {
      size_t at = 0;
      for (char c : path) {
        if (at < q.size() && c == q[at]) at++;
      }
      if (at == q.size()) rank = 3;
    }
    if (rank >= 0) ranked.push_back({rank, i});
  }
  std::stable_sort(ranked.begin(), ranked.end(), [&](const auto &a, const auto &b) {
    if (a.first != b.first) return a.first < b.first;
    return paths[a.second].size() < paths[b.second].size();
  });
  std::vector<size_t> out;
  for (size_t i = 0; i < ranked.size() && out.size() < limit; i++) out.push_back(ranked[i].second);
  return out;
}
