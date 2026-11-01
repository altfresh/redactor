#include "SpellChecker.hpp"
#include "Basics/Threads.hpp"
#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <iterator>

static bool _SpIsUpper(char c) { return c >= 'A' && c <= 'Z'; }
static bool _SpIsLower(char c) { return c >= 'a' && c <= 'z'; }
static bool _SpIsAlpha(char c) { return _SpIsUpper(c) || _SpIsLower(c); }
static bool _SpIsDigit(char c) { return c >= '0' && c <= '9'; }
static bool _SpIsAlnum(char c) { return _SpIsAlpha(c) || _SpIsDigit(c); }
static bool _SpIsSpace(char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; }
static char _SpLower(char c) { return _SpIsUpper(c) ? (char)(c - 'A' + 'a') : c; }
static char _SpUpper(char c) { return _SpIsLower(c) ? (char)(c - 'a' + 'A') : c; }

// What a word is made of: letters and digits, '_' (to recognise identifiers)
// and the bytes of non-ASCII letters.
static bool _SpIsWordByte(char c) { return _SpIsAlnum(c) || c == '_' || (unsigned char)c >= 0x80; }

SpellChecker::~SpellChecker()
{
  if (this->loader.thread.joinable()) this->loader.thread.join();
}

auto SpellChecker::ReadFile(std::string_view path) -> std::optional<std::string>
{
  // The local disk, not FS's backend: the dictionaries are this machine's,
  // whatever folder is open.
  std::ifstream in(std::string(path), std::ios::binary);
  if (!in) return std::nullopt;
  return std::string(std::istreambuf_iterator<char>(in), {});
}

// Everyday programming words the general word lists (macOS's Webster's in
// particular) lack; added to a system dictionary, never in place of one.
static constexpr std::string_view _SP_TECH_WORDS = R"(
api apis app apps arg args argv async auth autocomplete autosave backend backends backslash backtick
backticks bool boolean breadcrumb breakpoint browser buf builtin builtins byte bytecode cancelled
cancelling changelog checkbox checksum chunked cli clipboard codebase codepoint codepoints config configs
configurable const ctor ctrl cursor customizable daemon database dataset datatype debuggable debugger
deduplicate deque deserialize destructor dev diff diffs dir dirs dll dropdown dtor email emoji enum enums
env eof errno executable fallback filename filenames filepath filesystem formatter frontend getter github
gitignore glob globals goto grayscale gutter hardcode hardcoded hashmap hashtable hex hostname hotkey
html http https iframe impl init initializer inline inlined inlining iterator json keybinding keybindings
keymap keymaps keypress keystroke lexer linter linux localhost lookup lookups lowercase macos malloc
markdown metadata middleware minimap mixin multiline mutex namespace namespaces newline newlines noop
nullptr offscreen onscreen param params parsable parser passthrough pathname pixel pixels plaintext
plugin plugins popup popups prepend prepended preprocessor programmatically pty readme readonly realloc
refactor refactoring regex regexes renderer repo repos resize resized resizing runtime runtimes
scrollback scrollbar scrollbars sdk serialization serialize serializer setter shader shortcut sidebar
signup sizeof spellcheck spellchecker sql sqlite stateful stateless stderr stdin stdout struct structs
subclass subclasses subcommand subdirectory submenu submodule substring substrings symlink symlinks
syntax tabbed tcp templated textarea timestamp timestamps tmp todo toml tooltip tooltips tuple typedef
uint unbind unbound uncheck uncomment unfocused unicode unindent unix unlink unmount unregister unsaved
unselect unset untitled untracked uppercase uri url urls usb username utf validator vararg variadic
vector viewport vim vscode wasm webpage websocket whitespace wildcard wildcards workflow workflows
workspace workspaces wrapper xml yaml zoomable
anymore box desktop dialog etc hexdump initialization kilobyte kilobytes mapping mappings megabyte
megabytes multi outdent screenshot screenshots standalone startup baseline debounce debug debugging
)";

auto SpellChecker::ParseWords(std::string_view list) -> Words
{
  Words out;
  size_t start = 0;
  while (start < list.size()) {
    size_t end = list.find('\n', start);
    if (end == std::string_view::npos) end = list.size();
    std::string_view word = list.substr(start, end - start);
    if (!word.empty() && word.back() == '\r') word.remove_suffix(1);
    if (!word.empty()) out.emplace(word);
    start = end + 1;
  }
  return out;
}

void SpellChecker::SetWords(Words list)
{
  this->words = std::move(list);
  this->has_list = true;
  this->revision++;
}

void SpellChecker::UseWords(std::string_view list)
{
  this->SetWords(ParseWords(list));
}

bool SpellChecker::LoadWordFile(std::string_view path)
{
  std::optional<std::string> text = ReadFile(path);
  if (!text) return false;
  this->UseWords(*text);
  return true;
}

// The system list with the programming words added: _SP_TECH_WORDS is one
// or more words per line.
static void _SpAddTechWords(SpellChecker::Words &list)
{
  std::string_view rest = _SP_TECH_WORDS;
  while (!rest.empty()) {
    size_t i = rest.find_first_not_of(" \n");
    if (i == std::string_view::npos) break;
    rest.remove_prefix(i);
    size_t end = rest.find_first_of(" \n");
    if (end == std::string_view::npos) end = rest.size();
    list.emplace(rest.substr(0, end));
    rest.remove_prefix(end);
  }
}

bool SpellChecker::LoadSystemDictionary(const std::vector<std::string> &candidates)
{
  for (const std::string &path : candidates) {
    if (std::optional<std::string> text = ReadFile(path)) {
      Words list = ParseWords(*text);
      _SpAddTechWords(list);
      this->SetWords(std::move(list));
      return true;
    }
  }
  return false;
}

void SpellChecker::LoadLazily()
{
  if (this->has_list) return;
  Loader &l = this->loader;
#if defined(REDACTOR_NO_THREADS)
  // No threads: read it here, once.
  if (!l.started) {
    l.started = true;
    std::vector<std::string> candidates(SYSTEM_DICTIONARY_PATHS.begin(), SYSTEM_DICTIONARY_PATHS.end());
    this->LoadSystemDictionary(candidates);
    this->has_list = true;
  }
#else
  if (!l.started) {
    l.started = true;
    l.thread = std::thread([&l] {
      std::optional<Words> list;
      for (std::string_view path : SYSTEM_DICTIONARY_PATHS) {
        if (std::optional<std::string> text = ReadFile(path)) {
          list = ParseWords(*text);
          _SpAddTechWords(*list);
          break;
        }
      }
      std::lock_guard<std::mutex> lock(l.mutex);
      l.result = std::move(list);
      l.done = true;
    });
    return;
  }
  std::optional<Words> result;
  {
    std::lock_guard<std::mutex> lock(l.mutex);
    if (!l.done) return;
    result = std::move(l.result);
    l.result.reset();
  }
  // Without a system dictionary there is no list to wait for either.
  this->has_list = true;
  if (result) this->SetWords(std::move(*result));
#endif
}

void SpellChecker::SetUserDictionary(std::string path)
{
  this->user_path = std::move(path);
  this->user_words.clear();
  if (std::optional<std::string> text = ReadFile(this->user_path)) this->user_words = ParseWords(*text);
  this->revision++;
}

bool SpellChecker::AddToUserDictionary(std::string_view word)
{
  if (word.empty()) return false;
  this->user_words.emplace(word);
  this->revision++;
  if (!this->user_path.empty()) {
    std::error_code ec;
    std::filesystem::path path(this->user_path);
    if (path.has_parent_path()) std::filesystem::create_directories(path.parent_path(), ec);
    // A file that doesn't end its last line gets the line ended first.
    std::optional<std::string> old = ReadFile(this->user_path);
    std::ofstream out(this->user_path, std::ios::binary | std::ios::app);
    if (old && !old->empty() && old->back() != '\n') out << '\n';
    out << word << '\n';
  }
  return true;
}

bool SpellChecker::Has(std::string_view word) const
{
  return this->words.contains(word) || this->user_words.contains(word);
}

// A regular inflection of a listed word: "includes", "returns", "parsed",
// "loading", "faster", "quickly". Some word lists (macOS's Webster's) have the
// stems only, and a plural in every other comment would bury the typos.
bool SpellChecker::HasInflected(std::string_view lower) const
{
  auto has = [&](std::string_view stem, std::string_view add = {}) {
    if (stem.size() < 2) return false;
    if (add.empty()) return this->Has(stem);
    return this->Has(std::string(stem) + std::string(add));
  };
  // "stopped", "running", "bigger": the stem's last consonant doubled.
  auto doubled = [&](std::string_view stem) {
    size_t n = stem.size();
    return n >= 3 && stem[n - 1] == stem[n - 2] && has(stem.substr(0, n - 1));
  };
  auto cut = [&](std::string_view suffix) -> std::optional<std::string_view> {
    if (lower.size() <= suffix.size() + 1 || !lower.ends_with(suffix)) return std::nullopt;
    return lower.substr(0, lower.size() - suffix.size());
  };
  if (auto stem = cut("ies")) { if (has(*stem, "y")) return true; }
  if (auto stem = cut("es")) { if (has(*stem)) return true; }
  if (auto stem = cut("s"); stem && !lower.ends_with("ss")) { if (has(*stem)) return true; }
  if (auto stem = cut("ied")) { if (has(*stem, "y")) return true; }
  if (auto stem = cut("ed")) { if (has(*stem) || has(*stem, "e") || doubled(*stem)) return true; }
  if (auto stem = cut("ing")) { if (has(*stem) || has(*stem, "e") || doubled(*stem)) return true; }
  if (auto stem = cut("er")) { if (has(*stem) || has(*stem, "e") || doubled(*stem)) return true; }
  if (auto stem = cut("est")) { if (has(*stem) || has(*stem, "e") || doubled(*stem)) return true; }
  if (auto stem = cut("ily")) { if (has(*stem, "y")) return true; }
  if (auto stem = cut("ly")) { if (has(*stem)) return true; }
  return false;
}

bool SpellChecker::IsCorrect(std::string_view word) const
{
  if (word.empty()) return false;
  if (this->Has(word)) return true;
  if (std::none_of(word.begin(), word.end(), _SpIsUpper)) return this->HasInflected(word);

  bool any_lower = false, upper_after_first = false;
  for (size_t i = 0; i < word.size(); i++) {
    any_lower |= _SpIsLower(word[i]);
    upper_after_first |= i > 0 && _SpIsUpper(word[i]);
  }
  bool all_caps = !any_lower;
  bool capitalised = _SpIsUpper(word[0]) && !upper_after_first;
  if (!all_caps && !capitalised) return false;  // lowercase (not found), or a mix

  std::string lower(word);
  for (char &c : lower) c = _SpLower(c);
  if (this->Has(lower) || this->HasInflected(lower)) return true;
  // ALL CAPS also stands for a Capitalised entry ("LONDON").
  if (all_caps) {
    lower[0] = _SpUpper(lower[0]);
    return this->Has(lower);
  }
  return false;
}

// A URL (scheme://..., www....) or an e-mail address, with whatever brackets or
// quotes are around it. Any token with an '@' counts, which also leaves
// @mentions and doc-comment tags (@param) alone.
static bool _SpIsAddress(std::string_view token)
{
  if (token.find("://") != std::string_view::npos || token.find('@') != std::string_view::npos) return true;
  size_t i = 0;
  while (i < token.size() && !_SpIsAlnum(token[i])) i++;
  std::string_view rest = token.substr(i);
  return rest.size() > 4 && (rest.starts_with("www.") || rest.starts_with("WWW."));
}

auto SpellChecker::CheckLine(std::string_view text) const -> std::vector<SpellRange>
{
  std::vector<SpellRange> out;
  if (!this->HasDictionary()) return out;
  size_t n = text.size();

  // One word, [start, end) of the text.
  auto check_word = [&](size_t start, size_t end) {
    std::string_view word = text.substr(start, end - start);
    for (char c : word) {
      if (_SpIsDigit(c) || c == '_' || (unsigned char)c >= 0x80) return;
    }
    // Joined to another word: a path, a file name, a qualified name.
    char before = start > 0 ? text[start - 1] : ' ';
    char after = end < n ? text[end] : ' ';
    if (before == '/' || before == '\\' || after == '/' || after == '\\') return;
    if (before == '.' && start >= 2 && _SpIsAlnum(text[start - 2])) return;
    if (after == '.' && end + 1 < n && _SpIsAlnum(text[end + 1])) return;
    if (before == ':' && start >= 2 && text[start - 2] == ':') return;
    if (after == ':' && end + 1 < n && text[end + 1] == ':') return;

    // "dog's", "doesn't": the stem is looked up (and marked).
    static constexpr std::string_view suffixes[] = {"n't", "'s", "'re", "'ve", "'ll", "'d", "'m"};
    for (std::string_view suffix : suffixes) {
      if (word.size() <= suffix.size()) continue;
      std::string_view tail = word.substr(word.size() - suffix.size());
      bool same = std::equal(tail.begin(), tail.end(), suffix.begin(), [](char a, char b) { return _SpLower(a) == b; });
      if (same) {
        word.remove_suffix(suffix.size());
        break;
      }
    }
    if (word.size() < 3) return;
    for (size_t i = 1; i < word.size(); i++) {
      if (_SpIsUpper(word[i]) && _SpIsLower(word[i - 1])) return;  // camelCase, PascalCase
    }
    // ALL CAPS: acronyms and markers (TODO, FIXME, HTTP), not prose.
    if (std::none_of(word.begin(), word.end(), _SpIsLower)) return;
    if (!this->IsCorrect(word)) out.push_back({(I32)start, (I32)(start + word.size())});
  };

  size_t i = 0;
  while (i < n) {
    while (i < n && _SpIsSpace(text[i])) i++;
    size_t token_end = i;
    while (token_end < n && !_SpIsSpace(text[token_end])) token_end++;
    if (!_SpIsAddress(text.substr(i, token_end - i))) {
      size_t j = i;
      while (j < token_end) {
        if (!_SpIsWordByte(text[j])) {
          j++;
          continue;
        }
        // An apostrophe between letters is part of the word ("don't").
        size_t k = j;
        while (k < token_end && (_SpIsWordByte(text[k]) || (text[k] == '\'' && k + 1 < token_end && _SpIsAlpha(text[k + 1])))) k++;
        check_word(j, k);
        j = k;
      }
    }
    i = token_end;
  }
  return out;
}

// The optimal string alignment distance (Levenshtein, plus a swap of two
// neighbours as one edit) between `a`, in lowercase, and `b` in any case;
// anything over `max` is max + 1.
static int _SpDistance(std::string_view a, std::string_view b, int max)
{
  constexpr size_t LIMIT = 64;
  size_t n = a.size(), m = b.size();
  if (n >= LIMIT || m >= LIMIT || (int)(n > m ? n - m : m - n) > max) return max + 1;
  int rows[3][LIMIT];
  int *prev2 = rows[0], *prev = rows[1], *cur = rows[2];
  for (size_t j = 0; j <= m; j++) prev[j] = (int)j;
  for (size_t i = 1; i <= n; i++) {
    cur[0] = (int)i;
    int row_min = cur[0];
    for (size_t j = 1; j <= m; j++) {
      char bj = _SpLower(b[j - 1]);
      int cost = a[i - 1] == bj ? 0 : 1;
      cur[j] = std::min({prev[j] + 1, cur[j - 1] + 1, prev[j - 1] + cost});
      if (i > 1 && j > 1 && a[i - 1] == _SpLower(b[j - 2]) && a[i - 2] == bj) cur[j] = std::min(cur[j], prev2[j - 2] + 1);
      row_min = std::min(row_min, cur[j]);
    }
    if (row_min > max) return max + 1;
    int *done = prev2;
    prev2 = prev;
    prev = cur;
    cur = done;
  }
  return std::min(prev[m], max + 1);
}

auto SpellChecker::Suggest(std::string_view word, size_t max) const -> std::vector<std::string>
{
  constexpr int MAX_DISTANCE = 2;
  std::string lower(word);
  for (char &c : lower) c = _SpLower(c);

  struct Candidate
  {
    int distance;
    const std::string *word;
  };
  std::vector<Candidate> found;
  for (const Words *list : {&this->words, &this->user_words}) {
    for (const std::string &entry : *list) {
      int d = _SpDistance(lower, entry, MAX_DISTANCE);
      if (d <= MAX_DISTANCE) found.push_back({d, &entry});
    }
  }
  std::sort(found.begin(), found.end(), [](const Candidate &a, const Candidate &b) {
    return a.distance != b.distance ? a.distance < b.distance : *a.word < *b.word;
  });

  // Written the way the misspelling was: Capitalised or ALL CAPS.
  bool any_lower = false, upper_after_first = false;
  for (size_t i = 0; i < word.size(); i++) {
    any_lower |= _SpIsLower(word[i]);
    upper_after_first |= i > 0 && _SpIsUpper(word[i]);
  }
  bool all_caps = !word.empty() && !any_lower && word.size() > 1;
  bool capitalised = !word.empty() && _SpIsUpper(word[0]) && !upper_after_first;

  std::vector<std::string> out;
  for (const Candidate &c : found) {
    if (out.size() >= max) break;
    std::string s = *c.word;
    if (all_caps) {
      for (char &ch : s) ch = _SpUpper(ch);
    } else if (capitalised && !s.empty()) {
      s[0] = _SpUpper(s[0]);
    }
    if (std::find(out.begin(), out.end(), s) == out.end()) out.push_back(std::move(s));
  }
  return out;
}
