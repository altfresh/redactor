#pragma once

#include <cctype>
#include <string_view>
#include <vector>

// Splits text into lines that each keep their '\n'; only the last one may lack
// it. "" gives no lines, and "a\n\n" gives "a\n" and "\n".
inline auto SplitLinesKeepEol(std::string_view text) -> std::vector<std::string_view>
{
  std::vector<std::string_view> lines;
  size_t pos = 0;
  while (pos < text.size()) {
    size_t nl = text.find('\n', pos);
    size_t end = (nl == std::string_view::npos) ? text.size() : nl + 1;
    lines.push_back(text.substr(pos, end - pos));
    pos = end;
  }
  return lines;
}
