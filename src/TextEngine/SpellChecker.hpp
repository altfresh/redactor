#pragma once

#include "Basics/Types.hpp"
#include <array>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_set>
#include <vector>

// A misspelled word's byte columns [col_start, col_end) in a line of text.
struct SpellRange
{
  I32 col_start;
  I32 col_end;
};

// A misspelled word in an editor's buffer: its line and columns.
struct SpellMark
{
  I32 line;
  I32 col_start;
  I32 col_end;
};

// Spellcheck against a word list: the base list (the system dictionary where
// there is one) plus the user's own dictionary file. Words are looked up as
// they are written, with the case rules of IsCorrect.
struct SpellChecker
{
  // Looked up by string_view, without a copy of the word.
  struct WordHash
  {
    using is_transparent = void;
    size_t operator()(std::string_view s) const { return std::hash<std::string_view>{}(s); }
  };
  using Words = std::unordered_set<std::string, WordHash, std::equal_to<>>;

  // Where Unix systems keep their word list; the first that exists is used.
  static constexpr std::array<std::string_view, 2> SYSTEM_DICTIONARY_PATHS = {
    "/usr/share/dict/words",
    "/usr/dict/words",
  };

  SpellChecker() = default;
  SpellChecker(const SpellChecker &) = delete;
  SpellChecker &operator=(const SpellChecker &) = delete;
  ~SpellChecker();

  // Replaces the base list with `list`: one word per line, blank lines and a
  // trailing \r ignored. It counts as loaded: LoadLazily won't replace it.
  void UseWords(std::string_view list);
  // UseWords with the file's text; false (the list unchanged) if it can't be read.
  bool LoadWordFile(std::string_view path);
  // LoadWordFile of the first candidate that exists; false if none does.
  bool LoadSystemDictionary(const std::vector<std::string> &candidates);
  // LoadSystemDictionary(SYSTEM_DICTIONARY_PATHS) off the calling thread: the
  // first call starts reading on a thread of its own, a later one takes the
  // list in, unless one was given meanwhile (UseWords, Load*), which wins.
  // Call it from the thread that uses the checker (the app's, each frame).
  void LoadLazily();
  // There is a base list. Without one nothing is reported misspelled.
  bool HasDictionary() const { return !this->words.empty(); }

  // The user's dictionary file: its words are read now (a missing file has
  // none), and AddToUserDictionary appends to it.
  void SetUserDictionary(std::string path);
  // Accepts `word` from now on and appends it to the user's dictionary as a
  // line of its own (creating its directories). False for an empty word.
  bool AddToUserDictionary(std::string_view word);

  // A lowercase entry accepts the word in lowercase, Capitalised and ALL CAPS;
  // an entry with capitals ("London") only as it is and in ALL CAPS.
  bool IsCorrect(std::string_view word) const;
  // The misspelled words of one line of prose, in order. Not judged: words
  // under 3 letters, tokens with digits or '_', camelCase and PascalCase,
  // URLs and e-mail addresses (any token with an '@': @mentions and doc tags
  // too), words with non-ASCII letters, and words joined
  // to others by '/', '\', '::' or a '.' inside a token (paths, file names,
  // qualified names). A trailing "'s" (or "n't", "'re"...) is left out of the
  // lookup and of the range.
  auto CheckLine(std::string_view text) const -> std::vector<SpellRange>;
  // Up to `max` words of the lists within (Damerau-)Levenshtein distance 2,
  // nearest first, alphabetical among equals, in the case pattern of `word`
  // (Capitalised, ALL CAPS).
  auto Suggest(std::string_view word, size_t max = 5) const -> std::vector<std::string>;

  // Moves with every change of the words, so what was checked against the
  // old ones can be checked again.
  U64 Revision() const { return this->revision; }

private:
  Words words;        // the base list
  Words user_words;   // the user's dictionary
  std::string user_path;
  bool has_list = false;  // a base list was given or loaded (it may be empty)
  U64 revision = 1;

  // LoadLazily's reader: started once, its result handed over under the mutex.
  struct Loader
  {
    std::thread thread;
    std::mutex mutex;
    bool started = false;
    bool done = false;
    std::optional<Words> result;
  } loader;

  bool Has(std::string_view word) const;
  bool HasInflected(std::string_view lower) const;
  void SetWords(Words list);
  static auto ParseWords(std::string_view list) -> Words;
  static auto ReadFile(std::string_view path) -> std::optional<std::string>;
};
