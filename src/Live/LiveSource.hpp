#pragma once

#include "Basics/Types.hpp"

#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

// Cuts a C++ file into the declarations at its namespace scope, without parsing
// it, and says what differs between two versions of it. It only has to be right
// about what it calls a plain function whose body changed: anything it isn't sure
// of is OTHER, and a change there takes a build.

enum class ChunkKind : U8
{
  FUNCTION,  // a function definition that every other function only sees the signature of
  DIRECTIVE, // a preprocessor line
  SCOPE,     // the start or end of a namespace or extern "C" block
  OTHER,
};

struct SourceChunk
{
  ChunkKind kind = ChunkKind::OTHER;
  UZ begin = 0; // offsets in the text
  UZ end = 0;
  UZ body = 0;            // where a FUNCTION's body begins, or its initializers do
  int scope_depth = 0;    // namespaces open around it
  U64 head_hash = 0;      // the tokens before a FUNCTION's body
  U64 hash = 0;           // all its tokens (not comments or whitespace)
  std::string name;       // a FUNCTION's name as written ("Foo::Bar")
  UZ line = 0;            // where it begins, from 1
  int conditional_depth = 0; // how many #ifs it is in
  bool is_macro = false;       // a FUNCTION whose head is only `TEST(A, b)`: `name` is the macro's
  // For an OTHER that is `auto Name(args) {`, whose type is what its body returns: `Name`. The body begins at `body`.
  std::string deduced;
  bool has_directives = false; // #define and the like in a FUNCTION: what comes after it can change with it
};

struct SourceMap
{
  std::vector<SourceChunk> chunks;
  // Where the leading #includes end: what's before it can stay parsed while
  // the rest is edited. At the start of a line.
  UZ preamble_end = 0;
  bool may_open_scopes = false; // a macro on a line of its own may be `namespace x {`
  bool balanced = true; // false: braces don't match, so the chunks can't be trusted
};

SourceMap MapSource(std::string_view text);

struct SourceChange
{
  // Chunks of the new version that are functions with a new body, or new functions.
  std::vector<UZ> functions;
  std::vector<UZ> added;     // which of those are new
  std::vector<std::pair<UZ, UZ>> before; // for the others: chunk of the old version, chunk of the new one
  std::vector<std::pair<UZ, UZ>> moved;  // the same for chunks that say what they said, on other lines
  // Why it can't be only those; empty if it is.
  std::string other;
  bool Nothing() const { return functions.empty() && moved.empty() && other.empty(); }
};

SourceChange CompareSources(const SourceMap &before, std::string_view before_text, const SourceMap &after, std::string_view after_text);

// Whether one of the words is in it, outside strings and comments. `*` is any word.
bool MentionsAny(std::string_view text, const std::vector<std::string> &words);
// Adds the macros the text defines, anywhere in it, that have one of the words in them or another such macro.
void AddMacrosWith(std::string_view text, std::vector<std::string> &words);
// Whether there's an attribute of that name, or a macro with one, and not only something else called that.
bool HasAttribute(std::string_view text, std::string_view name);
// Whether a function has things of its own that outlive a call, or may: lambdas, static variables, types.
bool HasLocalThings(std::string_view text);

UZ LineOf(std::string_view text, UZ offset); // from 1

bool MentionsWord(std::string_view text, std::string_view word);
