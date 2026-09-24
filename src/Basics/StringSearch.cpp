#include "StringSearch.hpp"
#include <cctype>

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
