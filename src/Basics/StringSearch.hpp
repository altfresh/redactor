#pragma once

#include "JsRegex.hpp"
#include "Basics/Box.hpp"
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// Every non-overlapping occurrence of `query` in `text`, left to right, as
// (byte_offset, length) pairs. Case-insensitive comparison is ASCII-only
// (std::tolower), matching the rest of the search UI. Returns an empty
// vector for an empty query rather than looping forever on it.
auto FindAllMatches(std::string_view text, std::string_view query, bool case_sensitive) -> std::vector<std::pair<size_t, size_t>>;

// True when the characters of `needle` appear in `text` in order, not
// necessarily adjacent ("fsw" matches "file_switcher"). An empty needle
// matches everything. `needle` must already be lowercase: only `text` is
// case-folded (ASCII), so the caller lowercases the query once.
auto FuzzyMatch(std::string_view needle, std::string_view text) -> bool;

struct SearchOptions
{
  bool match_case = false;
  bool whole_word = false;  // a match counts only between non-word characters
  bool regex = false;       // `query` is an ECMAScript regular expression
};

// A query compiled once, for matching a text (a line, or a whole buffer joined
// with '\n': then a regex match may run over line breaks, ^ and $ match at
// every line's edge, and `.` stops at the end of a line). Matches don't overlap and are
// never empty unless FindAll is asked to keep a regex's empty ones; offsets are bytes. A regular expression is
// ECMAScript's, run by JsRegex: one that doesn't compile makes Ok() false,
// Error() say why, and FindAll() match nothing; one that backtracks past its
// time budget does the same with TimedOut() true. Case-insensitive plain
// search is ASCII-only, as FindAllMatches's is.
class SearchMatcher
{
public:
  SearchMatcher(std::string_view query, const SearchOptions &options);

  bool Ok() const { return error_.empty(); }
  const std::string &Error() const { return error_; }
  bool TimedOut() const { return (regex_ && regex_->TimedOut()) || (folding_ && folding_->TimedOut()); }

  // `keep_empty`: also the zero-width matches of a regex (^, $, \b), as
  // (offset, 0); only the find bar wants them.
  auto FindAll(std::string_view text, bool keep_empty = false) const -> std::vector<std::pair<size_t, size_t>>;

  // What replaces the match that starts at byte `pos` of `text`. A regex
  // replacement may use $1..$99, $<name>, $&, $` , $' and $$; a plain one is
  // literal.
  auto Expand(std::string_view text, size_t pos, std::string_view replacement) const -> std::string;

private:
  std::string query_;
  SearchOptions options_;
  std::string error_;
  Box<JsRegex> regex_;
  // A plain query ignoring case with letters past ASCII: found through the
  // regex engine (the query escaped), whose case folding knows them.
  Box<JsRegex> folding_;
};

// Indices of `paths` matching `query`, best first, at most `limit`: the file
// name starts with it, then the file name contains it, then the path does,
// then its characters appear in order anywhere in the path ("agvw" for
// "AgentView.cpp"). Shorter paths first within a rank. ASCII case-insensitive.
auto RankPaths(const std::vector<std::string_view> &paths, std::string_view query, size_t limit) -> std::vector<size_t>;
