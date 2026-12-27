#pragma once

#include <optional>
#include <string_view>

// The value of one parameter in a URL's query: QueryParam("/?a=1&token=x",
// "token") is "x". The name must match a whole parameter name, so
// "?notatoken=x" or a path containing "token=" doesn't count. The query is
// what follows the first '?', up to any '#'. Values are returned as written
// (no %-decoding); callers comparing secrets keep them to characters a query
// carries unescaped. nullopt when the parameter is absent or appears more
// than once: two different values would leave it unclear which one counts.
inline auto QueryParam(std::string_view uri, std::string_view name) -> std::optional<std::string_view>
{
  std::string_view::size_type q = uri.find('?');
  if (q == std::string_view::npos) return std::nullopt;
  std::string_view query = uri.substr(q + 1);
  query = query.substr(0, query.find('#'));

  std::optional<std::string_view> found;
  while (true) {
    std::string_view::size_type amp = query.find('&');
    std::string_view pair = query.substr(0, amp);
    std::string_view::size_type eq = pair.find('=');
    std::string_view key = pair.substr(0, eq);
    if (key == name) {
      if (found) return std::nullopt;
      found = eq == std::string_view::npos ? std::string_view() : pair.substr(eq + 1);
    }
    if (amp == std::string_view::npos) break;
    query = query.substr(amp + 1);
  }
  return found;
}
