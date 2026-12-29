#pragma once

#include "Basics/Types.hpp"
#include "LiveCompare.hpp"
#include "LiveIR.hpp"

#include <functional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

// Clang, kept in memory. For each translation unit the engine works on there is
// a process that has parsed it and left a frozen copy of itself (a checkpoint, by
// fork, so they share their memory) at every source file it went into. Two ways to compile
// an edit start from there:
//
// - Only function bodies changed: the file's checkpoint forks, reads the new text of the
//   file with every other body skipped, and emits just those functions. No headers
//   read, no types built again.
// - Anything else: the old and the new text are compiled whole, each in a process of
//   its own, the engine compares what came out, and the new one emits what differs. They fork from
//   the checkpoint, or, for a header, from a process that has parsed the unit up to it.
//
// LiveCompiler.cpp is the only file that includes clang. Clang's API hands over
// std::unique_ptr and std::shared_ptr; they stay inside it (see AGENTS.md, issue #112).

struct CompileCommand
{
  std::string directory;
  std::string file;    // absolute
  std::string spelled; // as the command has it
  std::string output; // the object file, absolute; may be empty
  std::vector<std::string> args; // the compiler first
};

bool LoadCompileCommands(const std::string &build_dir, std::vector<CompileCommand> &out, std::string &error);

// Texts of files by their real path, to read instead of what is on the disk.
using FileTexts = std::unordered_map<std::string, std::string>;

// A source file as a checkpoint sees it: its leading #includes stay parsed, the
// rest is read again for every edit.
struct LiveFile
{
  std::string path;  // as clang will spell it, for __FILE__ and the debug info
  std::string text;
  UZ preamble_end = 0;
};

struct UnitRequest
{
  CompileCommand command;
  std::vector<LiveFile> files; // the main file and the .cpp files it includes
  const FileTexts *texts = nullptr; // what the program was built from, for everything else of the project's
  // Whether the running program already has this symbol, so a patch needn't.
  std::function<bool(std::string_view name, bool shared)> has_symbol; // shared: not a static one
  // Variables and types too, not only lines and functions. Takes longer.
  bool full_debug_info = false;
};

struct WantedFunction
{
  UZ begin = 0; // offsets in `rest`
  UZ end = 0;
  bool is_added = false; // there was no such function before
  std::string called;    // its name, for one that others may find by it
  bool is_macro = false; // `TEST(A, b) { }`: may make types and variables too
  bool only_if_placed = false; // it only moved: wanted if something it calls is told the line
};

struct UnneededBody // of a function that nothing wanted uses, but clang would read for its type
{
  UZ begin = 0; // offsets in `rest`
  UZ end = 0;
  std::string name;
};

struct SessionRequest
{
  // Everything from the file on, for comparing; or only the functions wanted.
  bool whole = false;
  std::string path;      // the file to go on from
  std::string rest;      // its text from its preamble on (if not whole, up to the last function wanted)
  std::string rest_line; // the line number `rest` starts at
  std::vector<WantedFunction> functions;
  std::vector<UnneededBody> unneeded;
  // Where the part begins that is on other lines now, if something in the unit is told its caller's line by
  // a default argument: what isn't one of `functions` mustn't use it from there on.
  UZ places_from = ~(UZ)0;
  std::string old_text;  // of the whole file, if a macro adds something: whether what it adds had a meaning there
  bool names_only = false; // no object, just how the lambdas in them are numbered
  bool in_background = false; // nobody waits for it yet
  // What changed since the unit was started:
  FileTexts texts;
  std::vector<std::string> added_symbols;   // the program has them now
  std::vector<std::string> outdated_symbols; // what it has under these names isn't what the source says
};

struct PatchTimes
{
  double fork_ms = 0;
  double front_ms = 0;
  double common_ms = 0;  // the part of front_ms before the old text and the new one part ways: for both
  double code_ms = 0;    // from the parsed text to LLVM's
  double summary_ms = 0; // of that
  double back_ms = 0;
};

struct PatchResult
{
  bool ok = false;
  bool unsupported = false; // it failed for a reason a normal build may not have
  bool unaffected = false;  // or because none of the changed files is part of the unit
  std::string errors;       // the compiler's, if not ok
  std::string object; // an ELF .o
  std::vector<std::string> functions; // symbols that replace what the program has
  std::vector<std::string> locals;    // names it refers to that are the unit's own
  std::vector<std::string> skipped;      // numbers of the wanted functions that needn't change after all
  std::vector<std::string> constructors; // of variables that came with an added function, to run in this order
  PatchTimes times;
};

// One compilation of an edit, in a process of its own that ends with this. In order:
// ReadNames, SendIds, then for a whole one ReadSummary and SendCut, then ReadObject (or for
// names_only, ReadSummary, which has nothing but the lambdas).
struct CompileSession
{
  CompileSession() = default;
  explicit CompileSession(int fd) : socket(fd) {}
  ~CompileSession();
  CompileSession(CompileSession &&other) noexcept : socket(other.socket) { other.socket = -1; }
  CompileSession &operator=(CompileSession &&other) noexcept;
  CompileSession(const CompileSession &) = delete;
  CompileSession &operator=(const CompileSession &) = delete;

  bool Open() const { return socket >= 0; }
  bool Ready() const; // whether the next Read has something to read
  // The lambdas, static variables, types and files. On failure `result` says why.
  bool ReadNames(UnitSummary &out, PatchResult &result);
  void SendIds(const std::vector<std::string> &ids); // per lambda; none, or an empty one: as clang numbers it
  bool ReadSummary(UnitSummary &out, PatchResult &result);
  void SendCut(const ModuleCut &cut);
  PatchResult ReadObject();

private:
  int socket = -1;
};

// A translation unit's checkpoints. Not thread-safe.
struct CompilerUnit
{
  struct Checkpoint
  {
    std::string path;
    int fd = -1; // to its process
    // Macros that expand to __LINE__ or __COUNTER__ one way or another.
    std::vector<std::string> line_macros;
    std::vector<std::string> counter_macros;
    // The words that a default argument, or a macro in one, gets the caller's line with.
    std::vector<std::string> place_words;
    std::vector<std::string> inline_words; // `always_inline` and the macros with it
    std::vector<std::string> flatten_words;
    bool tells_callers_line = false; // something in the headers has such a default
    bool inlines_calls = false; // a header has a function or statement that copies what it calls into itself
    std::unordered_set<std::string> files; // the project's that it has read, by real path; none if there are too many to say
  };

  CompilerUnit() = default;
  ~CompilerUnit();
  CompilerUnit(const CompilerUnit &) = delete;
  CompilerUnit &operator=(const CompilerUnit &) = delete;

  // Starts parsing, in another process, and returns at once.
  bool Start(const UnitRequest &request, std::string &error);
  // Waits until `path` can be patched; null if the unit doesn't compile or
  // never includes it.
  const Checkpoint *WaitFor(const std::string &path, std::string &error);
  CompileSession Compile(const SessionRequest &request);

private:
  bool ReadEvent(std::string &error);

  int events = -1; // checkpoints announce themselves here
  int leader = -1; // the process that parses; its checkpoints end with it
  bool finished = false;
  std::string failure;
  std::vector<Checkpoint> checkpoints;
};

// Compiles a unit twice from the start, with the old texts of the changed files and with the
// new ones, in one process up to the first of them. Everything is `whole`.
struct UnitComparison
{
  CompileSession before; // not open if it wasn't asked for
  CompileSession after;
  int leader = -1;

  UnitComparison() = default;
  ~UnitComparison();
  UnitComparison(const UnitComparison &) = delete;
  UnitComparison &operator=(const UnitComparison &) = delete;
  // `main_split`: how much of the main file is the same in both, at the start of a line and outside of
  // everything; only read if the main file is one of those changed.
  bool Start(const UnitRequest &request, const FileTexts &old_texts, const FileTexts &new_texts, UZ main_split, bool want_before, std::string &error);
};

std::string RealPath(const std::string &path);
std::string Demangle(std::string_view name);

void InitCompiler(); // once, before the first unit
