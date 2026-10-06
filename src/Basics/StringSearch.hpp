#pragma once

#include <string_view>
#include <utility>
#include <vector>

// Every non-overlapping occurrence of `query` in `text`, left to right, as
// (byte_offset, length) pairs. Case-insensitive comparison is ASCII-only
// (std::tolower), matching the rest of the search UI. Returns an empty
// vector for an empty query rather than looping forever on it.
auto FindAllMatches(std::string_view text, std::string_view query, bool case_sensitive) -> std::vector<std::pair<size_t, size_t>>;

// Indices of `paths` matching `query`, best first, at most `limit`: the file
// name starts with it, then the file name contains it, then the path does,
// then its characters appear in order anywhere in the path ("agvw" for
// "AgentView.cpp"). Shorter paths first within a rank. ASCII case-insensitive.
auto RankPaths(const std::vector<std::string_view> &paths, std::string_view query, size_t limit) -> std::vector<size_t>;
