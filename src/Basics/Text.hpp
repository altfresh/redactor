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

// The lines of `text` without their '\n', leaving out empty ones. A '\r'
// stays on its line.
inline auto NonEmptyLines(std::string_view text) -> std::vector<std::string_view>
{
  std::vector<std::string_view> lines;
  size_t start = 0;
  while (start < text.size()) {
    size_t end = text.find('\n', start);
    std::string_view line = (end == std::string_view::npos) ? text.substr(start) : text.substr(start, end - start);
    start = (end == std::string_view::npos) ? text.size() : end + 1;
    if (!line.empty()) lines.push_back(line);
  }
  return lines;
}

// Splits a line at each '\t'. A trailing tab adds no empty last column, and
// "" gives no columns: "a\t\tb" is "a", "", "b" but "a\t" is just "a".
inline auto SplitTabs(std::string_view line) -> std::vector<std::string_view>
{
  std::vector<std::string_view> cols;
  size_t col_start = 0;
  while (col_start < line.size()) {
    size_t col_end = line.find('\t', col_start);
    if (col_end == std::string_view::npos) {
      cols.push_back(line.substr(col_start));
      break;
    }
    cols.push_back(line.substr(col_start, col_end - col_start));
    col_start = col_end + 1;
  }
  return cols;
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
