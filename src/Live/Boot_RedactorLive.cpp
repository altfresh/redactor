// redactor-live: runs a C++ program and keeps it in step with its source. Saving a
// function gets it into the running program; what can't be swapped in is built and the
// program restarted, and it says so. With --json it prints an event per line, for the editor.

#include "LiveEngine.hpp"

#include <cJSON.h>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <poll.h>
#include <set>
#include <sys/inotify.h>
#include <unistd.h>
#include <unordered_map>

namespace fs = std::filesystem;

static volatile sig_atomic_t quit_requested = 0;

static const char *USAGE =
  "usage: redactor-live -p <build dir> [options] <program> [args...]\n"
  "\n"
  "  -p <dir>            the build directory, with compile_commands.json; configure it with\n"
  "                      -DCMAKE_BUILD_TYPE=Debug -DCMAKE_CXX_COMPILER=clang++\n"
  "                      -DCMAKE_CXX_FLAGS=-fpatchable-function-entry=5 -DCMAKE_EXPORT_COMPILE_COMMANDS=ON\n"
  "  -s <dir>            the sources to watch (default: the current directory)\n"
  "  --build <command>   how to build (default: cmake --build <build dir>)\n"
  "  --no-build          only say what needs a build\n"
  "  --cwd <dir>         where the program runs\n"
  "  --warm <file>       parse this file's unit right away (can be repeated)\n"
  "  --debug-info        full debug info in every patch, not only under a debugger\n"
  "  --wait              don't start the program: print the environment to start it with, under a\n"
  "                      debugger say, and wait for it\n"
  "  --json              print events as JSON lines\n";

struct Reporter
{
  bool json = false;

  void Say(const char *event, const std::string &file, const LiveResult *result, const std::string &detail, double ms) const
  {
    if (json) {
      cJSON *line = cJSON_CreateObject();
      cJSON_AddStringToObject(line, "event", event);
      if (!file.empty()) cJSON_AddStringToObject(line, "file", file.c_str());
      if (!detail.empty()) cJSON_AddStringToObject(line, "detail", detail.c_str());
      if (ms > 0) cJSON_AddNumberToObject(line, "ms", ms);
      if (result) {
        cJSON_AddNumberToObject(line, "functions", result->functions);
        cJSON_AddBoolToObject(line, "whole", result->whole);
        if (!result->whole_because.empty()) cJSON_AddStringToObject(line, "wholeBecause", result->whole_because.c_str());
        if (!result->notes.empty()) {
          cJSON *notes = cJSON_AddArrayToObject(line, "notes");
          for (const std::string &note : result->notes) cJSON_AddItemToArray(notes, cJSON_CreateString(note.c_str()));
        }
        cJSON_AddNumberToObject(line, "waitMs", result->wait_ms);
        cJSON_AddNumberToObject(line, "compileMs", result->compile_ms);
        cJSON_AddNumberToObject(line, "forkMs", result->fork_ms);
        cJSON_AddNumberToObject(line, "frontMs", result->front_ms);
        cJSON_AddNumberToObject(line, "backMs", result->back_ms);
        cJSON_AddNumberToObject(line, "linkMs", result->link_ms);
        cJSON_AddNumberToObject(line, "applyMs", result->apply_ms);
        cJSON *units = result->units.empty() ? nullptr : cJSON_AddArrayToObject(line, "units");
        for (const UnitTimes &unit : result->units) {
          cJSON *one = cJSON_CreateObject();
          cJSON_AddStringToObject(one, "file", unit.file.c_str());
          cJSON_AddItemToArray(units, one);
          if (unit.skipped) { cJSON_AddBoolToObject(one, "skipped", true); continue; }
          cJSON_AddNumberToObject(one, "ms", unit.total_ms);
          cJSON_AddBoolToObject(one, "fromStart", unit.from_start);
          cJSON_AddNumberToObject(one, "compareMs", unit.compare_ms);
          for (auto [name, times] : {std::pair("old", &unit.old_text), std::pair("new", &unit.new_text)}) {
            cJSON *text = cJSON_AddObjectToObject(one, name);
            cJSON_AddNumberToObject(text, "commonMs", times->common_ms);
            cJSON_AddNumberToObject(text, "frontMs", times->front_ms);
            cJSON_AddNumberToObject(text, "codeMs", times->code_ms);
            cJSON_AddNumberToObject(text, "summaryMs", times->summary_ms);
            cJSON_AddNumberToObject(text, "backMs", times->back_ms);
          }
        }
      }
      char *text = cJSON_PrintUnformatted(line);
      printf("%s\n", text);
      cJSON_free(text);
      cJSON_Delete(line);
    } else {
      fprintf(stderr, "[live] %s%s%s", event, file.empty() ? "" : " ", fs::path(file).filename().c_str());
      if (ms > 0) fprintf(stderr, " %.0f ms", ms);
      if (!detail.empty()) fprintf(stderr, ": %s", detail.c_str());
      fprintf(stderr, "\n");
      for (UZ i = 0; result && i < result->notes.size(); i++) fprintf(stderr, "[live]   note: %s\n", result->notes[i].c_str());
    }
    fflush(json ? stdout : stderr);
  }
};

static bool IsSource(const fs::path &path)
{
  if (path.filename() == "CMakeLists.txt" || path.extension() == ".cmake") return true; // it has to be built again
  static const std::set<std::string> kinds = {".cpp", ".cc", ".cxx", ".c", ".inl", ".hpp", ".hh", ".hxx", ".h", ".ipp", ".tpp"};
  return kinds.contains(path.extension().string());
}

int main(int argc, char **argv)
{
  LiveOptions options;
  Reporter report;
  std::vector<std::string> warm;
  bool wait_for_program = false;
  bool never_build = false;
  options.source_dir = fs::current_path().string();
  int i = 1;
  for (; i < argc && argv[i][0] == '-'; i++) {
    std::string arg = argv[i];
    auto value = [&]() -> std::string {
      if (i + 1 >= argc) { fputs(USAGE, stderr); exit(2); }
      return argv[++i];
    };
    if (arg == "-p") options.build_dir = fs::absolute(value()).string();
    else if (arg == "-s") options.source_dir = fs::absolute(value()).string();
    else if (arg == "--build") options.build_command = value();
    else if (arg == "--no-build") never_build = true;
    else if (arg == "--cwd") options.program_cwd = value();
    else if (arg == "--warm") warm.push_back(value());
    else if (arg == "--debug-info") options.debug_info = true;
    else if (arg == "--wait") wait_for_program = true;
    else if (arg == "--check-skips") options.check_skips = true; // for tests, so not in the usage
    else if (arg == "--json") report.json = true;
    else { fputs(USAGE, stderr); return arg == "--help" || arg == "-h" ? 0 : 2; }
  }
  if (i >= argc || options.build_dir.empty()) { fputs(USAGE, stderr); return 2; }
  options.program = fs::absolute(argv[i++]).string();
  for (; i < argc; i++) options.program_args.push_back(argv[i]);
  options.agent = (fs::read_symlink("/proc/self/exe").parent_path() / "libredactor_live_agent.so").string();

  struct sigaction action = {};
  action.sa_handler = [](int) { quit_requested = 1; };
  sigaction(SIGINT, &action, nullptr);
  sigaction(SIGTERM, &action, nullptr);

  // Watching starts before the program does, so no save is missed.
  int watcher = inotify_init1(IN_CLOEXEC | IN_NONBLOCK);
  std::unordered_map<int, std::string> watched;
  auto watch = [&](const std::string &dir) {
    int id = inotify_add_watch(watcher, dir.c_str(), IN_CLOSE_WRITE | IN_MOVED_TO | IN_ONLYDIR);
    if (id >= 0) watched[id] = dir;
  };
  watch(options.source_dir);
  std::error_code ignored;
  for (auto it = fs::recursive_directory_iterator(options.source_dir, fs::directory_options::skip_permission_denied, ignored);
       it != fs::recursive_directory_iterator(); it.increment(ignored)) {
    if (!it->is_directory(ignored)) continue;
    std::string name = it->path().filename().string();
    if (name.starts_with(".") || name == "node_modules" || fs::exists(it->path() / "CMakeCache.txt", ignored)) {
      it.disable_recursion_pending();
      continue;
    }
    watch(it->path().string());
  }

  if (wait_for_program) {
    options.started_elsewhere = [&](const std::vector<std::string> &environment) {
      std::string all;
      for (const std::string &variable : environment) all += (all.empty() ? "" : " ") + variable;
      report.Say("waiting", "", nullptr, all, 0);
    };
    options.give_up = [] { return quit_requested != 0; };
  }

  InitCompiler();
  LiveEngine engine(options);
  std::string error;
  if (!engine.Start(error)) {
    report.Say("error", "", nullptr, error, 0);
    return 1;
  }
  report.Say("running", options.program, nullptr, "pid " + std::to_string(engine.Pid()), 0);
  for (const std::string &file : warm) engine.Warm(file);

  int quiet = 0; // how many times nothing was saved
  while (!quit_requested) {
    if (int status = engine.Poll(); status >= 0) {
      report.Say("exited", "", nullptr, "status " + std::to_string(status), 0);
      return status;
    }
    std::set<std::string> saved;
    auto read_saves = [&](int timeout) {
      pollfd wait = {watcher, POLLIN, 0};
      if (poll(&wait, 1, timeout) <= 0) return false;
      UZ before = saved.size();
      alignas(inotify_event) char buffer[16384];
      ssize_t got;
      while ((got = read(watcher, buffer, sizeof buffer)) > 0) {
        for (ssize_t at = 0; at < got;) {
          const inotify_event *event = (const inotify_event *)(buffer + at);
          at += (ssize_t)(sizeof *event + event->len);
          if (!event->len || !watched.contains(event->wd)) continue;
          fs::path path = fs::path(watched[event->wd]) / event->name;
          if (IsSource(path) || engine.Knows(path.string())) saved.insert(path.string());
        }
      }
      return saved.size() > before;
    };
    if (!read_saves(100)) {
      if (++quiet > 10) engine.Idle(); // a second after the last save, so as not to be in the way of the next
      continue;
    }
    quiet = 0;
    // Files written together (a checkout, a rename across files) are one change.
    while (read_saves(2)) {}
    LiveResult result = engine.Save(std::vector<std::string>(saved.begin(), saved.end()));
    // One that doesn't work as it is may be half of something that is still being written.
    while ((result.outcome == LiveOutcome::NEEDS_BUILD || result.outcome == LiveOutcome::BAD_CODE) && read_saves(60)) {
      while (read_saves(2)) {}
      result = engine.Save(std::vector<std::string>(saved.begin(), saved.end()));
    }
    bool build = result.outcome == LiveOutcome::NEEDS_BUILD;
    const char *event = result.outcome == LiveOutcome::SWAPPED   ? "swapped"
                        : result.outcome == LiveOutcome::BAD_CODE ? "bad-code"
                        : result.outcome == LiveOutcome::UNCHANGED ? "unchanged"
                                                                   : "needs-build";
    for (const std::string &file : saved) report.Say(event, file, &result, result.detail, result.total_ms);
    if (!build || never_build) continue;
    report.Say("building", "", nullptr, "a full build and a restart; the program's state is lost", 0);
    double ms = 0;
    if (engine.Rebuild(error, ms)) {
      report.Say("restarted", options.program, nullptr, "pid " + std::to_string(engine.Pid()), ms);
      if (!saved.empty()) engine.Warm(*saved.begin());
    } else {
      report.Say("build-failed", "", nullptr, error, ms);
      if (engine.Pid() < 0) return 1;
    }
  }
  return 0;
}
