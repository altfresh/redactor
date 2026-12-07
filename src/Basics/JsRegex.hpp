#pragma once

#include "Basics/Box.hpp"
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// An ECMAScript regular expression run by the vendored QuickJS engine, for
// searching a whole text (a buffer joined with '\n'). Compared with
// std::regex it has JavaScript's syntax and semantics (lookbehind, named
// groups, \b, ^ and $ at every line's edge), works on UTF-8 text, doesn't
// recurse on long inputs, and gives up after a time budget instead of hanging
// on a pattern that backtracks without end.
//
// Offsets are bytes of the UTF-8 text given; invalid UTF-8 is searched as
// U+FFFD, one per bad byte. Not thread-safe; one engine runtime per object.
class JsRegex
{
public:
  JsRegex(std::string_view pattern, bool ignore_case, bool whole_word);
  ~JsRegex();
  JsRegex(const JsRegex &) = delete;
  JsRegex &operator=(const JsRegex &) = delete;

  // False when the pattern doesn't compile; Error() says why.
  bool Ok() const;
  const std::string &Error() const;
  // The last search ran out of time and found nothing.
  bool TimedOut() const;

  // Every match, left to right, as (byte offset, byte length). Empty ones (^,
  // $, \b, x*) are left out unless `keep_empty`; either way the search steps
  // past them, so it always ends.
  auto FindAll(std::string_view text, bool keep_empty = false) -> std::vector<std::pair<size_t, size_t>>;

  // What the match starting at byte `pos` of `text` is replaced with: the
  // replacement with $1..$99, $<name>, $&, $` and $' filled in, and $$ a $.
  auto Expand(std::string_view text, size_t pos, std::string_view replacement) -> std::string;

private:
  struct Impl;
  Box<Impl> impl_;
};
