#include "LiveSource.hpp"

#include <algorithm>
#include <cstring>

namespace
{

enum class TokenKind : U8 { END, WORD, PUNCT, LITERAL, DIRECTIVE };

struct Token
{
  TokenKind kind;
  UZ begin;
  UZ end;
};

bool IsWord(char c)
{
  return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || (U8)c >= 0x80;
}

struct Scanner
{
  std::string_view text;
  UZ at = 0;
  bool line_start = true;

  char Peek(UZ ahead = 0) const { return at + ahead < text.size() ? text[at + ahead] : '\0'; }

  void SkipQuoted(char quote)
  {
    at++;
    while (at < text.size() && text[at] != quote && text[at] != '\n') at += text[at] == '\\' ? 2 : 1;
    at = std::min(at + 1, text.size());
  }

  void SkipRawString()
  {
    UZ open = text.find('(', at);
    if (open == std::string_view::npos) { at = text.size(); return; }
    std::string close = ")" + std::string(text.substr(at + 1, open - at - 1)) + "\"";
    UZ found = text.find(close, open);
    at = found == std::string_view::npos ? text.size() : found + close.size();
  }

  Token Next()
  {
    for (;;) {
      char c = Peek();
      if (at >= text.size()) return {TokenKind::END, text.size(), text.size()};
      if (c == '\n') { line_start = true; at++; }
      else if (c == ' ' || c == '\t' || c == '\r' || c == '\f' || c == '\v') at++;
      else if (c == '\\' && (Peek(1) == '\n' || Peek(1) == '\r')) at++;
      else if (c == '/' && Peek(1) == '/') {
        while (at < text.size() && text[at] != '\n') at += text[at] == '\\' && at + 1 < text.size() ? 2 : 1;
        at = std::min(at, text.size());
      }
      else if (c == '/' && Peek(1) == '*') {
        UZ close = text.find("*/", at + 2);
        at = close == std::string_view::npos ? text.size() : close + 2;
      }
      else break;
    }
    UZ begin = at;
    char c = Peek();
    if (c == '#' && line_start) {
      while (at < text.size() && text[at] != '\n') {
        if (text[at] == '\\') { at += Peek(1) == '\r' ? 3 : 2; continue; }
        if (text[at] == '/' && Peek(1) == '/') { at = std::min(text.find('\n', at), text.size()); break; }
        if (text[at] == '/' && Peek(1) == '*') {
          UZ close = text.find("*/", at + 2);
          at = close == std::string_view::npos ? text.size() : close + 2;
          continue;
        }
        at++;
      }
      at = std::min(at, text.size());
      return {TokenKind::DIRECTIVE, begin, at};
    }
    line_start = false;
    if (IsWord(c)) {
      bool number = c >= '0' && c <= '9';
      while (at < text.size() && (IsWord(text[at]) || (number && (text[at] == '.' || (text[at] == '\'' && IsWord(Peek(1))))))) at++;
      std::string_view word = text.substr(begin, at - begin);
      if (Peek() == '"' && !word.empty() && word.size() <= 3 && word.back() == 'R') {
        SkipRawString();
        return {TokenKind::LITERAL, begin, at};
      }
      if ((Peek() == '"' || Peek() == '\'') && (word == "L" || word == "u" || word == "U" || word == "u8")) {
        SkipQuoted(Peek());
        return {TokenKind::LITERAL, begin, at};
      }
      return {TokenKind::WORD, begin, at};
    }
    if (c == '"' || c == '\'') {
      SkipQuoted(c);
      return {TokenKind::LITERAL, begin, at};
    }
    at += c == ':' && Peek(1) == ':' ? 2 : 1;
    return {TokenKind::PUNCT, begin, at};
  }
};

U64 HashInto(U64 hash, std::string_view token)
{
  for (char c : token) hash = (hash ^ (U8)c) * 0x100000001b3ull;
  return (hash ^ 0xff) * 0x100000001b3ull; // "ab c" isn't "a bc"
}

constexpr U64 HASH_START = 0xcbf29ce484222325ull;

// Words that make a function's body part of what other code compiles to, or
// that say it isn't a function at all.
bool RulesOutPlainFunction(std::string_view word)
{
  static const std::string_view words[] = {
    "inline", "constexpr", "consteval", "template", "auto", "class", "struct", "union", "enum", "concept",
    "requires", "decltype", "typedef", "using", "namespace", "friend", "__forceinline", "always_inline", "constinit",
  };
  return std::find(std::begin(words), std::end(words), word) != std::end(words);
}

struct Head
{
  std::vector<Token> tokens;
  U64 hash = HASH_START;
};

// The token that closes the parenthesis at `from`.
UZ ClosingParen(std::string_view text, const Head &head, UZ from)
{
  int depth = 0;
  for (UZ i = from; i < head.tokens.size(); i++) {
    if (head.tokens[i].kind != TokenKind::PUNCT) continue;
    if (text[head.tokens[i].begin] == '(') depth++;
    if (text[head.tokens[i].begin] == ')' && --depth == 0) return i;
  }
  return head.tokens.size();
}

// Where `-> T` begins after the parameters of `auto f() -> T`; past the last token if there's none, or if the
// type isn't said there either.
UZ TrailingReturn(std::string_view text, const Head &head)
{
  auto word_at = [&](UZ i) { return text.substr(head.tokens[i].begin, head.tokens[i].end - head.tokens[i].begin); };
  UZ none = head.tokens.size();
  int depth = 0;
  UZ arrow = none;
  for (UZ i = 0; i < head.tokens.size(); i++) {
    if (head.tokens[i].kind == TokenKind::LITERAL) continue;
    std::string_view word = word_at(i);
    if (arrow != none && (word == "auto" || word == "requires")) return none;
    if (word == "(") depth++;
    if (word == ")") depth--;
    if (word == "=" && depth == 0 && arrow == none && (i == 0 || word_at(i - 1) != "operator")) return none; // a value, maybe a lambda
    if (arrow != none || depth != 0 || word != "-" || i == 0 || i + 1 == none || word_at(i - 1) == "operator") continue;
    if (word_at(i + 1) == ">" && head.tokens[i + 1].begin == head.tokens[i].end) arrow = i;
  }
  return arrow;
}

// The name in `ret Name::Name(args) const : init(...) {`, if it is that.
std::string_view PlainFunctionName(std::string_view text, const Head &head)
{
  int angle = 0;
  UZ paren = 0;
  UZ start = 0; // past attributes, and macros with arguments
  bool says_type = TrailingReturn(text, head) < head.tokens.size();
  UZ operator_at = 0; // in `A::operator<=(`; 0 if it has an ordinary name
  bool found = false;
  auto char_at = [&](UZ i) { return i < head.tokens.size() && head.tokens[i].kind == TokenKind::PUNCT ? text[head.tokens[i].begin] : '\0'; };
  while (char_at(start) == '[' && char_at(start + 1) == '[') {
    while (start < head.tokens.size() && !(char_at(start) == ']' && char_at(start + 1) == ']')) start++;
    start += 2;
  }
  for (UZ i = start; i < head.tokens.size() && !found; i++) {
    std::string_view word = text.substr(head.tokens[i].begin, head.tokens[i].end - head.tokens[i].begin);
    if (word == "auto" && says_type) continue;
    if (head.tokens[i].kind == TokenKind::WORD && RulesOutPlainFunction(word)) return {};
    if (word == "operator" && angle <= 0) {
      // Its name goes on to the parameters: `=`, `<`, `bool`, `()`, `[]`, `std::vector<int>`.
      operator_at = i++;
      if (i + 1 < head.tokens.size() && text[head.tokens[i].begin] == '(' && text[head.tokens[i + 1].begin] == ')') i += 2;
      while (i < head.tokens.size() && text[head.tokens[i].begin] != '(') i++;
      if (i >= head.tokens.size() || i == operator_at + 1 || operator_at == 0) return {};
      paren = i;
      found = true;
      break;
    }
    if (word == "<") angle++;
    else if (word == ">") angle--;
    else if (word == "=" && angle <= 0) return {};
    else if (word == "[" && angle <= 0) return {}; // an attribute or an array
    else if (word == "(" && angle <= 0) { paren = i; found = true; }
  }
  if (!found || paren <= start || (!operator_at && head.tokens[paren - 1].kind != TokenKind::WORD)) return {};
  auto closing = [&](UZ from) { return ClosingParen(text, head, from); };
  // Where a name that ends before `at` begins, with its qualifiers.
  auto beginning = [&](UZ at) {
    UZ first = at;
    while (first > start) {
      std::string_view before = text.substr(head.tokens[first - 1].begin, head.tokens[first - 1].end - head.tokens[first - 1].begin);
      if (before == "~") { first--; continue; }
      if (before == "::" && first >= start + 2 && head.tokens[first - 2].kind == TokenKind::WORD) { first -= 2; continue; }
      break;
    }
    return first;
  };
  // What follows are qualifiers, `-> T` or macros, unless this was a macro that comes before the function: `API(int) f() {`, `NOTE("x") void f() {`.
  for (UZ close = closing(paren); !operator_at && close + 1 < head.tokens.size(); close = closing(paren)) {
    std::string_view next = text.substr(head.tokens[close + 1].begin, head.tokens[close + 1].end - head.tokens[close + 1].begin);
    if (next == "const" || next == "noexcept" || next == "override" || next == "final" || next == ":" || next == "&" || next == "try" || next == "-") break;
    if (head.tokens[close + 1].kind != TokenKind::WORD) return {};
    UZ again = close + 1;
    while (again < head.tokens.size() && char_at(again) != '(' && !(char_at(again) == ':' && head.tokens[again].end == head.tokens[again].begin + 1)) again++;
    if (char_at(again) != '(') break; // `void f() MACRO {`
    if (head.tokens[again - 1].kind != TokenKind::WORD) return {};
    bool has_type = beginning(again - 1) > close + 1 || beginning(again - 1) + 1 < again;
    if (!has_type && beginning(paren - 1) > start) break; // `void f() MACRO(1) {`
    start = close + 1;
    paren = again;
  }
  for (UZ i = paren; i < closing(paren); i++) { // `f(auto x)` is a template
    if (text.substr(head.tokens[i].begin, head.tokens[i].end - head.tokens[i].begin) == "auto") return {};
  }
  UZ first = beginning(operator_at ? operator_at : paren - 1);
  return text.substr(head.tokens[first].begin, head.tokens[paren - 1].end - head.tokens[first].begin);
}

// The name in `static auto Name(args) {`: a function of its own whose body has to be read to know its type.
std::string_view DeducedName(std::string_view text, const Head &head)
{
  auto word_at = [&](UZ i) { return i < head.tokens.size() ? text.substr(head.tokens[i].begin, head.tokens[i].end - head.tokens[i].begin) : std::string_view(); };
  UZ at = word_at(0) == "static" ? 1 : 0;
  if (word_at(at++) != "auto") return {};
  if (word_at(at) == "&" || word_at(at) == "*") at++;
  if (at + 1 >= head.tokens.size() || head.tokens[at].kind != TokenKind::WORD || word_at(at + 1) != "(" || ClosingParen(text, head, at + 1) + 1 != head.tokens.size()) return {};
  for (UZ i = at + 1; i < head.tokens.size(); i++) {
    if (word_at(i) == "auto") return {}; // a template
  }
  return word_at(at);
}

} // namespace

SourceMap MapSource(std::string_view text)
{
  SourceMap map;
  Scanner scan{text};
  if (text.starts_with("\xef\xbb\xbf")) map.preamble_end = scan.at = 3; // a byte order mark, which clang takes only at the start
  int scopes = 0;
  int conditionals = 0;
  bool in_preamble = true;

  Head head;
  int parens = 0; // open in the head
  U64 hash = HASH_START;
  bool open = false; // a chunk has started
  UZ begin = 0;
  UZ line = 1, line_at = 0;
  bool has_directives = false;
  UZ body = 0;

  auto finish = [&](ChunkKind kind, UZ end, std::string_view name) {
    SourceChunk chunk;
    chunk.kind = kind;
    chunk.begin = begin;
    chunk.end = end;
    chunk.scope_depth = scopes;
    chunk.conditional_depth = conditionals;
    chunk.head_hash = head.hash;
    chunk.hash = hash;
    chunk.name = std::string(name);
    line += (UZ)std::count(text.begin() + (IZ)line_at, text.begin() + (IZ)begin, '\n');
    line_at = begin;
    chunk.line = line;
    chunk.has_directives = has_directives;
    chunk.body = kind == ChunkKind::FUNCTION ? body : end;
    // No type and no class: a definition can't look like that at namespace scope, unless a macro makes one of it.
    chunk.is_macro = kind == ChunkKind::FUNCTION && head.tokens.size() > 2 && head.tokens[0].kind == TokenKind::WORD &&
                     text[head.tokens[1].begin] == '(' && ClosingParen(text, head, 1) + 1 == head.tokens.size();
    has_directives = false;
    map.chunks.push_back(chunk);
    head = {};
    parens = 0;
    hash = HASH_START;
    open = false;
  };

  for (;;) {
    Token token = scan.Next();
    if (token.kind == TokenKind::END) break;
    std::string_view word = text.substr(token.begin, token.end - token.begin);

    if (token.kind == TokenKind::DIRECTIVE) {
      UZ from = word.find_first_not_of(" \t", 1);
      std::string_view name = from == std::string_view::npos ? std::string_view() : word.substr(from);
      if (name.starts_with("if")) conditionals++;
      if (name.starts_with("endif")) conditionals--;
      // One in the middle of a declaration is part of it.
      if (open) {
        hash = HashInto(hash, word);
        head.hash = HashInto(head.hash, word);
        continue;
      }
      begin = token.begin;
      hash = HashInto(hash, word);
      finish(ChunkKind::DIRECTIVE, token.end, {});
      if (in_preamble && conditionals == 0) {
        UZ line_end = text.find('\n', token.end);
        map.preamble_end = line_end == std::string_view::npos ? text.size() : line_end + 1;
      }
      continue;
    }

    in_preamble = false;
    if (!open) {
      open = true;
      begin = token.begin;
      UZ after = text.find_first_not_of(" \t\r", token.end);
      static const std::string_view ordinary[] = {"static", "inline", "extern", "constexpr", "const", "namespace", "auto", "void", "int", "bool", "struct", "class", "enum", "template"};
      bool may_be_macro = token.kind == TokenKind::WORD && std::find(std::begin(ordinary), std::end(ordinary), word) == std::end(ordinary);
      if (may_be_macro && (after == std::string_view::npos || text[after] == '\n')) map.may_open_scopes = true;
    }

    if (word == "}" && parens <= 0) {
      hash = HashInto(hash, word);
      if (scopes > 0) scopes--;
      else map.balanced = false;
      finish(ChunkKind::SCOPE, token.end, {});
      continue;
    }

    if (word == ";" && parens <= 0) {
      hash = HashInto(hash, word);
      head.hash = HashInto(head.hash, word);
      finish(ChunkKind::OTHER, token.end, {});
      continue;
    }

    // `f(X x = {})` and `: a([] { ... })`: braces in parentheses aren't the body.
    if (token.kind == TokenKind::PUNCT) {
      if (word == "(") parens++;
      if (word == ")") parens--;
    }
    if (word != "{" || parens > 0) {
      hash = HashInto(hash, word);
      head.hash = HashInto(head.hash, word);
      head.tokens.push_back(token);
      continue;
    }

    auto head_word = [&](UZ i) {
      return i < head.tokens.size() ? text.substr(head.tokens[i].begin, head.tokens[i].end - head.tokens[i].begin) : std::string_view();
    };
    // A macro may come before `namespace`, or a name with colons and macros after it.
    bool is_scope = std::any_of(head.tokens.begin(), head.tokens.end(), [&](const Token &t) { return text.substr(t.begin, t.end - t.begin) == "namespace"; }) ||
                    (head_word(0) == "extern" && head.tokens.size() == 2 && head.tokens[1].kind == TokenKind::LITERAL);
    if (is_scope) {
      hash = HashInto(hash, word);
      finish(ChunkKind::SCOPE, token.end, {});
      scopes++;
      continue;
    }

    std::string_view name = PlainFunctionName(text, head);
    body = token.begin;
    // Through the matching brace. `: a{1}, b{2} {` has bodies of its own first.
    bool has_init_list = false;
    for (UZ i = 0; i < head.tokens.size(); i++) has_init_list |= head_word(i) == ":";
    int depth = 1;
    // `#if A` `if (a) {` `#else` `if (b) {` `#endif` opens one brace. What each #if we're in began and its first part ended with:
    std::vector<std::pair<int, int>> parts;
    hash = HashInto(hash, word);
    UZ end = token.end;
    while (depth > 0) {
      token = scan.Next();
      if (token.kind == TokenKind::END) { map.balanced = false; break; }
      word = text.substr(token.begin, token.end - token.begin);
      hash = HashInto(hash, word);
      if (token.kind == TokenKind::DIRECTIVE) {
        UZ from = word.find_first_not_of(" \t", 1);
        std::string_view what = from == std::string_view::npos ? std::string_view() : word.substr(from);
        has_directives |= !what.starts_with("if") && !what.starts_with("el") && !what.starts_with("endif");
        if (what.starts_with("if")) {
          parts.push_back({depth, 0});
        } else if (!parts.empty() && (what.starts_with("el") || what.starts_with("endif"))) {
          auto &[before, first] = parts.back();
          if (first != 0 && depth != first) map.balanced = false; // they differ: no telling which one counts
          if (first == 0) first = depth;
          depth = what.starts_with("el") ? before : first;
          if (what.starts_with("endif")) parts.pop_back();
        }
      }
      if (token.kind == TokenKind::PUNCT && word == "{") depth++;
      if (token.kind == TokenKind::PUNCT && word == "}") depth--;
      end = token.end;
      if (depth == 0) {
        Scanner peek = scan;
        Token next = peek.Next();
        std::string_view follows = text.substr(next.begin, next.end - next.begin);
        if (follows == "catch") { // `F() try { } catch (..) { }`
          while (next.kind != TokenKind::END && follows != "{") {
            next = scan.Next();
            follows = text.substr(next.begin, next.end - next.begin);
            hash = HashInto(hash, follows);
          }
          depth = 1;
        } else if (has_init_list && next.kind == TokenKind::PUNCT && (follows == "," || follows == "{")) {
          // An initializer's braces; go on to the next ones.
          while (next.kind != TokenKind::END && follows != "{") {
            next = scan.Next();
            follows = text.substr(next.begin, next.end - next.begin);
            hash = HashInto(hash, follows);
          }
          if (scan.at < next.end) { next = scan.Next(); hash = HashInto(hash, follows); }
          depth = 1;
        }
      }
    }
    // The body is where `{` came at depth 0; a function ends with it, a class or an
    // initializer goes on to its `;`.
    if (!name.empty()) {
      finish(ChunkKind::FUNCTION, end, name);
      continue;
    }
    Scanner peek = scan;
    Token next = peek.Next();
    bool is_type_or_value = false;
    // `struct stat F() {` is a function too, as is anything named operator.
    std::string_view last = head_word(head.tokens.size() - 1);
    bool ends_like_function = last == ")" || last == "const" || last == "noexcept" || last == "override" || TrailingReturn(text, head) < head.tokens.size();
    for (UZ i = 0; i < head.tokens.size(); i++) {
      std::string_view w = head_word(i);
      if (w == "(" || w == "operator") break;
      if (ends_like_function && w != "=") continue;
      if (w == "struct" || w == "class" || w == "union" || w == "enum" || w == "=") is_type_or_value = true;
    }
    std::string deduced(DeducedName(text, head));
    if (is_type_or_value) {
      while (next.kind != TokenKind::END) {
        next = scan.Next();
        std::string_view follows = text.substr(next.begin, next.end - next.begin);
        hash = HashInto(hash, follows);
        end = next.end;
        if (follows == ";") break;
        if (follows == "{") { // `struct A { } a = { }` and the like
          int nested = 1;
          while (nested > 0) {
            next = scan.Next();
            if (next.kind == TokenKind::END) { map.balanced = false; break; }
            follows = text.substr(next.begin, next.end - next.begin);
            hash = HashInto(hash, follows);
            if (follows == "{") nested++;
            if (follows == "}") nested--;
          }
        }
      }
    }
    finish(ChunkKind::OTHER, end, {});
    if (!deduced.empty()) {
      map.chunks.back().body = body;
      map.chunks.back().deduced = std::move(deduced);
    }
  }

  if (open) finish(ChunkKind::OTHER, text.size(), {});
  if (scopes != 0 || conditionals != 0) map.balanced = false;
  return map;
}

bool MentionsWord(std::string_view text, std::string_view word)
{
  for (UZ at = text.find(word); at != std::string_view::npos; at = text.find(word, at + 1)) {
    if ((at == 0 || !IsWord(text[at - 1])) && (at + word.size() == text.size() || !IsWord(text[at + word.size()]))) return true;
  }
  return false;
}

SourceChange CompareSources(const SourceMap &before, std::string_view before_text, const SourceMap &after, std::string_view after_text)
{
  SourceChange change;
  if (!after.balanced) {
    change.other = "the braces or #ifs don't match";
    return change;
  }

  const auto &a = before.chunks;
  const auto &b = after.chunks;
  auto at_line = [&](const SourceChunk &chunk) { return "(line " + std::to_string(chunk.line) + ")"; };
  std::unordered_map<U64, int> old_heads, new_heads; // head hash -> how many definitions
  for (const SourceChunk &chunk : a) old_heads[chunk.head_hash] += chunk.kind == ChunkKind::FUNCTION;
  for (const SourceChunk &chunk : b) new_heads[chunk.head_hash] += chunk.kind == ChunkKind::FUNCTION;

  // Everything has to be there still, in the same order: what a name means depends on what
  // was declared before it. Only whole new functions may come in between.
  UZ i = 0;
  for (UZ j = 0; j < b.size(); j++) {
    const SourceChunk &now = b[j];
    if (now.kind == ChunkKind::FUNCTION && !old_heads[now.head_hash]) {
      if (now.name.find("operator") != std::string::npos) {
        change.other = "`" + now.name + "` was added"; // used without being named
        return change;
      }
      if (now.has_directives) {
        change.other = "a preprocessor line changed " + at_line(now);
        return change;
      }
      // A new function is safe to add only if nothing already there could call it
      // instead of what it calls now (a new overload, a changed parameter).
      std::string_view name = now.name;
      if (UZ colon = name.rfind(':'); colon != std::string_view::npos) name.remove_prefix(colon + 1);
      // What a macro makes has names that can't be told from here: the compiler checks them.
      if (!now.is_macro && MentionsWord(before_text, name)) {
        change.other = "the signature of `" + now.name + "` changed";
        return change;
      }
      change.functions.push_back(j);
      change.added.push_back(j);
      continue;
    }
    if (i == a.size()) {
      change.other = "a declaration outside function bodies changed " + at_line(now);
      return change;
    }
    const SourceChunk &was = a[i];
    if (was.kind == ChunkKind::FUNCTION && !new_heads[was.head_hash]) {
      change.other = "`" + was.name + "` was removed or its signature changed";
      return change;
    }
    bool same_place = now.kind == was.kind && now.scope_depth == was.scope_depth;
    if (now.kind == ChunkKind::FUNCTION ? !same_place || now.head_hash != was.head_hash : !same_place || now.hash != was.hash) {
      change.other = now.kind == ChunkKind::DIRECTIVE  ? "a preprocessor line changed " + at_line(now)
                     : now.kind == ChunkKind::FUNCTION ? "`" + now.name + "` moved " + at_line(now)
                                                       : "a declaration outside function bodies changed " + at_line(now);
      return change;
    }
    i++;
    if (now.hash != was.hash) {
      if (now.name == "main") {
        change.other = "main changed";
        return change;
      }
      if (now.has_directives || was.has_directives) {
        change.other = "a preprocessor line changed " + at_line(now);
        return change;
      }
      change.functions.push_back(j);
      change.before.push_back({i - 1, j});
    } else if (now.line != was.line || after_text.substr(now.begin, now.end - now.begin) != before_text.substr(was.begin, was.end - was.begin)) {
      change.moved.push_back({i - 1, j});
    }
  }
  if (i < a.size()) change.other = a[i].kind == ChunkKind::FUNCTION ? "`" + a[i].name + "` was removed" : "a declaration was removed";
  return change;
}

bool MentionsAny(std::string_view text, const std::vector<std::string> &words)
{
  Scanner scan{text};
  for (Token token = scan.Next(); token.kind != TokenKind::END; token = scan.Next()) {
    std::string_view word = text.substr(token.begin, token.end - token.begin);
    if (token.kind == TokenKind::DIRECTIVE && std::any_of(words.begin(), words.end(), [&](const std::string &w) { return MentionsWord(word, w); })) return true;
    if (token.kind != TokenKind::WORD) continue;
    if (std::any_of(words.begin(), words.end(), [&](const std::string &w) { return w == word || w == "*"; })) return true;
  }
  return false;
}

void AddMacrosWith(std::string_view text, std::vector<std::string> &words)
{
  std::vector<std::pair<std::string_view, std::string_view>> macros; // name, the rest of the line
  Scanner scan{text};
  for (Token token = scan.Next(); token.kind != TokenKind::END; token = scan.Next()) {
    if (token.kind != TokenKind::DIRECTIVE) continue;
    std::string_view line = text.substr(token.begin, token.end - token.begin);
    UZ from = line.find_first_not_of(" \t", 1);
    if (from == std::string_view::npos || !line.substr(from).starts_with("define")) continue;
    from = line.find_first_not_of(" \t\\\r\n", from + std::string_view("define").size());
    if (from == std::string_view::npos) continue;
    UZ to = from;
    while (to < line.size() && IsWord(line[to])) to++;
    macros.emplace_back(line.substr(from, to - from), line.substr(to));
  }
  for (bool again = true; again;) {
    again = false;
    for (auto &[name, rest] : macros) {
      if (name.empty() || std::none_of(words.begin(), words.end(), [&, r = rest](const std::string &w) { return MentionsWord(r, w); })) continue;
      words.emplace_back(name);
      name = {};
      again = true;
    }
  }
}

bool HasAttribute(std::string_view text, std::string_view name)
{
  if (text.find(name) == std::string_view::npos) return false;
  auto in = [&](UZ from, UZ to) { // `[[gnu::name]]`, `__attribute__((a, __name__))`
    for (UZ at = text.substr(0, to).find(name, from); at != std::string_view::npos; at = text.substr(0, to).find(name, at + 1)) {
      UZ before = at, after = at + name.size();
      while (before > 0 && text[before - 1] == '_') before--;
      while (after < text.size() && text[after] == '_') after++;
      while (before > 0 && isspace((unsigned char)text[before - 1])) before--;
      while (after < text.size() && isspace((unsigned char)text[after])) after++;
      if (before > 0 && after < text.size() && strchr("(,:", text[before - 1]) && strchr("),]", text[after])) return true;
    }
    return false;
  };
  Scanner scan{text};
  for (Token token = scan.Next(); token.kind != TokenKind::END; token = scan.Next()) {
    if ((token.kind == TokenKind::DIRECTIVE || token.kind == TokenKind::WORD) && in(token.begin, token.end)) return true;
  }
  return false;
}

bool HasLocalThings(std::string_view text)
{
  Scanner scan{text};
  bool after_value = false; // `a[` and `f()[` are subscripts
  for (Token token = scan.Next(); token.kind != TokenKind::END; token = scan.Next()) {
    std::string_view word = text.substr(token.begin, token.end - token.begin);
    if (word == "static" || word == "struct" || word == "class" || word == "union" || word == "enum" || word == "thread_local") return true;
    if (word == "[" && !after_value) return true;
    after_value = word == ")" || word == "]" || token.kind == TokenKind::LITERAL ||
                  (token.kind == TokenKind::WORD && word != "return" && word != "case" && word != "else" && word != "do" && !word.starts_with("co_"));
  }
  return false;
}

UZ LineOf(std::string_view text, UZ offset)
{
  return 1 + (UZ)std::count(text.begin(), text.begin() + (IZ)std::min(offset, text.size()), '\n');
}
