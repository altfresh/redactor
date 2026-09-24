#pragma once

#include <string_view>
#include <utility>
#include <vector>

// Every non-overlapping occurrence of `query` in `text`, left to right, as
// (byte_offset, length) pairs. Case-insensitive comparison is ASCII-only
// (std::tolower), matching the rest of the search UI. Returns an empty
// vector for an empty query rather than looping forever on it.
auto FindAllMatches(std::string_view text, std::string_view query, bool case_sensitive) -> std::vector<std::pair<size_t, size_t>>;
