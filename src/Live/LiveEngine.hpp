#pragma once

#include "Basics/Box.hpp"
#include "LiveCompare.hpp"
#include "LiveCompiler.hpp"
#include "LiveLinker.hpp"
#include "LiveSource.hpp"

#include <functional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

struct LiveOptions
{
  std::string build_dir;   // has compile_commands.json
  std::string source_dir;  // watched for saves
  std::string program;
  std::vector<std::string> program_args;
  std::string program_cwd;
  std::string build_command; // for what can't be swapped in; empty: `cmake --build <build_dir>`
  std::string agent;       // libredactor_live_agent.so
  bool debug_info = false; // full debug info in every patch, not only while a debugger is attached (then
                           // attaching one costs parsing the unit again)
  // Someone else starts the program (a debugger): called with the environment
  // variables it needs ("NAME=value"), and the engine waits for it.
  std::function<void(const std::vector<std::string> &environment)> started_elsewhere;
  std::function<bool()> give_up; // asked while waiting for it
  bool check_skips = false; // for tests: compares the units that could be skipped all the same, and refuses if one did change
  UZ max_units = 2;        // parsed units kept in memory (each takes a few hundred MB)
};

enum class LiveOutcome : U8
{
  UNCHANGED,   // comments or whitespace, or nothing the program has
  SWAPPED,     // the running program has it
  BAD_CODE,    // it doesn't compile; the program goes on with what it has
  NEEDS_BUILD, // can't be swapped in: only a build and a restart will do
};

// Of comparing one unit. The old and the new text are compiled at the same time.
struct UnitTimes
{
  std::string file;
  double total_ms = 0;
  bool from_start = false; // not from a checkpoint
  bool skipped = false;    // it wasn't: nothing in it can have to do with what changed
  PatchTimes old_text; // nothing if it was known already
  PatchTimes new_text;
  double compare_ms = 0;
};

struct LiveResult
{
  LiveOutcome outcome = LiveOutcome::UNCHANGED;
  std::string detail; // the functions, the compiler's errors, or why it needs a build
  std::vector<std::string> notes; // what a restart would do and this didn't
  int functions = 0;
  bool whole = false;    // units were compiled whole and compared, not only function bodies
  std::string whole_because;
  double wait_ms = 0;    // for the unit to be parsed the first time (0 once it's warm)
  double compile_ms = 0; // of which:
  double fork_ms = 0;
  double front_ms = 0;
  double back_ms = 0;
  double link_ms = 0;
  double apply_ms = 0;   // there and back to the program
  double total_ms = 0;
  std::vector<UnitTimes> units; // of those compared
};

// Keeps a running program in step with its source.
struct LiveEngine
{
  LiveOptions options;

  explicit LiveEngine(LiveOptions live_options) : options(std::move(live_options)) {}
  ~LiveEngine();
  LiveEngine(const LiveEngine &) = delete;
  LiveEngine &operator=(const LiveEngine &) = delete;

  // Reads the build and the program's symbols, and starts it.
  bool Start(std::string &error);
  // Whether the engine can patch this file, so it's worth watching for its own sake.
  bool Knows(const std::string &path) const;
  // Starts parsing the units these files are in, so their first edit is fast too.
  void Warm(const std::string &path);
  // Files have new contents: gets them running if it can, all together or not at all. What
  // couldn't be swapped in stays part of every later change, until Rebuild.
  LiveResult Save(const std::vector<std::string> &paths);
  LiveResult Save(const std::string &path) { return Save(std::vector<std::string>{path}); }
  // For when nothing has been saved for a while: prepares what the next save may need, a step at a time.
  void Idle();
  // Builds, and if that works restarts the program from the new build.
  bool Rebuild(std::string &error, double &ms);
  void Stop();

  // -1 while the program runs, then its exit status.
  int Poll();
  int Pid() const { return program_pid; }

private:
  struct SourceFile
  {
    std::string key;  // its real path
    std::string path; // as clang spells it
    SourceMap map;    // of the text the program runs
  };
  struct Unit
  {
    CompileCommand command;
    std::vector<SourceFile> files; // the first is the main one
    std::unordered_set<std::string> includes; // real paths of the project's files that make it up
    bool includes_known = false;
    bool system_known = false; // whether `system_files` has the system's headers it reads
    std::string cant;              // why nothing in it can be patched; empty if it can
    int image_unit = -1;
    ObjectSymbols symbols;         // what it defines and wants, once `indexed`
    bool indexed = false;

    Box<CompilerUnit> compiler;    // empty until it's needed
    bool full_debug_info = false;  // what `compiler` was started with
    UZ compiler_patches = 0;       // how many patches there had been when it was
    U64 used = 0;

    // The summary of what runs, if `base_known`: of the whole unit, or from a file on.
    UnitSummary base;
    bool base_known = false;
    UZ base_from = 0;
    bool patched_in_part = false;  // since the program started, without a whole comparison
    FileTexts original;            // its files' text as built, of those patched since in part
    // How the lambdas of a function are numbered in the program, where not as clang would.
    std::unordered_map<std::string, std::vector<std::string>> lambda_ids;
  };
  struct UnitChange // of one unit, by comparison
  {
    UZ unit = 0;
    UZ from = 0; // the file it was compared from
    bool from_start = false; // its compiler has parsed something that changed
    UnitSummary after;
    UnitPlan plan;
    PatchResult object;
    int lambdas_left = 0;
  };
  struct Stamp { I64 time = 0; I64 size = -1; bool operator==(const Stamp &) const = default; };

  bool ReadBuild(std::string &error);
  void ReadIncludes();
  void FindSources(Unit &unit);
  void CheckAge();
  bool NumberLambdas(Unit &unit, std::string &error);
  std::vector<std::string> RunningIds(const Unit &unit, const UnitSummary &was, bool &numbered_here);
  bool OnlyLinesMoved(const std::string &key, const std::string &text);
  void Track(const std::string &key);
  static Stamp StampOf(const std::string &path);
  FileTexts Changed(bool &half_written);
  bool Launch(std::string &error);
  CompilerUnit *Compiler(Unit &unit, std::string &error);
  UnitRequest RequestFor(const Unit &unit);
  void IndexUnits();
  bool Outdated(std::string_view name, int image_unit) const;
  std::vector<U64> Resolve(const std::vector<std::string> &names);
  bool Request(U32 type, const std::string &body, U32 answer, std::string &reply);
  bool BeingDebugged() const;

  SessionRequest RequestRunning(const Unit &unit, UZ from);
  // What a session needs to know that changed since the unit's compiler was started.
  void AddNews(const Unit &unit, SessionRequest &request);
  // False if it isn't only function bodies: it has to be compared whole.
  bool SaveBodies(UZ unit_index, UZ file_index, const std::string &text, LiveResult &result);
  void SaveWhole(const FileTexts &changed, LiveResult &result);
  bool CompareUnit(const FileTexts &changed, const std::vector<UZ> &affected, const std::vector<UnitChange> &before, UnitChange &change, LiveResult &result, Box<UnitComparison> started = {});
  bool Apply(std::vector<LinkObject> objects, LiveResult &result, LinkOutput &linked);
  void Commit(const FileTexts &changed);
  static UZ CheckpointFor(const Unit &unit, const FileTexts &changed, const FileTexts &running);
  Box<UnitComparison> StartComparison(const Unit &unit, const FileTexts &changed, bool want_before, std::string &error);
  std::vector<bool> CanSkip(const FileTexts &changed, const std::vector<UZ> &affected);
  void NoteRunning(const LinkOutput &linked, LiveResult &result);

  std::vector<Unit> units;
  std::vector<std::pair<std::string, std::unordered_set<std::string>>> others; // C files in the program, and what they include
  std::unordered_map<std::string, std::vector<std::pair<UZ, UZ>>> where; // source file -> (unit, file in it)
  FileTexts running;      // the text the program is made of, by real path
  std::unordered_set<std::string> system_files; // that units read
  std::unordered_map<std::string, std::string> system_texts; // of those, once they were needed
  MacroTexts system_macros;
  std::vector<std::string> system_line_words, system_counter_words;
  // A unit's comparison, on its way while the one before it is looked at.
  Box<UnitComparison> next_comparison;
  UZ next_unit = ~(UZ)0;
  std::unordered_map<std::string, Stamp> stamps; // of the disk's version last looked at
  std::unordered_map<std::string, U64> resolved;
  ProgramImage image;
  PatchedSymbols patched;
  std::vector<std::pair<int, std::string>> patch_names; // added by patches, in order; -1: for all units
  // Shared and strong names, and "unit:name", whose code in the program isn't what the source says now.
  std::unordered_set<std::string> outdated;
  // The summary of what a unit runs, on its way: so an edit that has to be compared only has the new text to compile.
  struct Ahead
  {
    CompileSession session;
    UZ unit = 0, from = 0;
    U64 edits = 0;          // as of which it is
    bool has_ids = false;   // its lambdas have been named, and the summary comes next
  };
  Ahead ahead;
  U64 ahead_tried = ~0ull;  // `edits` when one was last started
  U64 edits = 0;            // times that what runs changed
  std::pair<UZ, UZ> last_saved = {~(UZ)0, 0}; // unit, and file in it
  IZ warm_next = -1; // a unit whose compiler has to start again after this change
  U64 next_lambda = 1000; // past any number clang gives
  U64 arena = 0;
  U64 arena_end = 0;
  U64 clock = 0;
  int agent_socket = -1;
  int program_pid = -1;
  bool is_child = false; // it was started here
  int exit_status = -1;
};
