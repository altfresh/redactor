#pragma once

#include <cctype>
#include <string>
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

// Drops leading and trailing whitespace (C locale isspace: space, \t, \n, \v,
// \f, \r). The result views into `text`.
inline auto TrimSpace(std::string_view text) -> std::string_view
{
  size_t start = 0;
  while (start < text.size() && std::isspace((unsigned char)text[start])) start++;
  size_t end = text.size();
  while (end > start && std::isspace((unsigned char)text[end - 1])) end--;
  return text.substr(start, end - start);
}

// Joins two path pieces with a single '/'. An empty `dir` gives `name` (not
// "/name"), and a `dir` that already ends in '/' gets no second one. Neither
// piece is otherwise touched: `name` may be absolute or empty ("dir/").
inline auto JoinPath(std::string_view dir, std::string_view name) -> std::string
{
  std::string out(dir);
  if (!out.empty() && out.back() != '/') out += '/';
  out += name;
  return out;
}
