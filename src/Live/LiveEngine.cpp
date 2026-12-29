#include "LiveEngine.hpp"

#include "Basics/FS.hpp"
#include "LiveProtocol.hpp"

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <filesystem>
#include <optional>
#include <poll.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>

namespace fs = std::filesystem;

static double NowMs()
{
  return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

static bool ReadAll(int fd, void *to, UZ size)
{
  char *at = (char *)to;
  while (size) {
    ssize_t got = read(fd, at, size);
    if (got < 0 && errno == EINTR) continue;
    if (got <= 0) return false;
    at += got;
    size -= (UZ)got;
  }
  return true;
}

static bool WriteAll(int fd, const void *from, UZ size)
{
  const char *at = (const char *)from;
  while (size) {
    ssize_t put = send(fd, at, size, MSG_NOSIGNAL);
    if (put < 0 && errno == EINTR) continue;
    if (put <= 0) return false;
    at += put;
    size -= (UZ)put;
  }
  return true;
}

LiveEngine::~LiveEngine() { Stop(); }

// A file the kernel makes as it's read: it has no size to ask for first. Empty if there is none.
static std::string ReadProc(const std::string &path)
{
  std::string text;
  int file = open(path.c_str(), O_RDONLY | O_CLOEXEC);
  if (file < 0) return text;
  char buffer[16384];
  for (ssize_t got; (got = read(file, buffer, sizeof buffer)) > 0;) text.append(buffer, (UZ)got);
  close(file);
  return text;
}

// The .cpp files a unity file includes: `#include "x.cpp"`, next to it.
static std::vector<std::string> IncludedSources(std::string_view text)
{
  std::vector<std::string> found;
  for (UZ at = text.find("#include"); at != std::string_view::npos; at = text.find("#include", at + 1)) {
    UZ open = text.find_first_not_of(" \t", at + 8);
    if (open == std::string_view::npos || text[open] != '"') continue;
    UZ close = text.find('"', open + 1);
    if (close == std::string_view::npos) break;
    std::string name(text.substr(open + 1, close - open - 1));
    std::string ext = fs::path(name).extension().string();
    if (ext == ".cpp" || ext == ".cc" || ext == ".cxx" || ext == ".c" || ext == ".inl") found.push_back(name);
  }
  return found;
}

// Whether including it again has no effect.
static bool IncludedOnce(const SourceMap &map, std::string_view text)
{
  for (const SourceChunk &chunk : map.chunks) {
    if (chunk.kind != ChunkKind::DIRECTIVE || chunk.end > map.preamble_end) break;
    std::string_view line = text.substr(chunk.begin + 1, chunk.end - chunk.begin - 1);
    UZ word = line.find_first_not_of(" \t");
    if (word == std::string_view::npos || !line.substr(word).starts_with("pragma")) continue;
    UZ what = line.find_first_not_of(" \t", word + 6);
    if (what != std::string_view::npos && line.substr(what, 4) == "once") return true;
  }
  return false;
}

// Where clang finds `#include "name"`, as it spells that and in full; empty if it's in neither the directory of
// the file that says it nor one of the project's.
static std::pair<std::string, std::string> FindIncluded(const CompileCommand &command, const std::string &spelled, const std::string &full, const std::string &name)
{
  std::error_code ignored;
  fs::path beside = fs::path(full).parent_path() / name;
  if (fs::exists(beside, ignored)) return {(fs::path(spelled).parent_path() / name).string(), beside.string()};
  for (std::string_view flag : {"-iquote", "-I"}) { // in the order clang goes through them
    for (UZ i = 0; i < command.args.size(); i++) {
      if (!command.args[i].starts_with(flag)) continue;
      std::string dir = command.args[i].substr(flag.size());
      if (dir.empty() && i + 1 < command.args.size()) dir = command.args[i + 1];
      if (dir.empty()) continue;
      fs::path found = fs::path(command.directory) / dir / name; // just `dir` if that's absolute
      if (fs::exists(found, ignored)) return {(fs::path(dir) / name).string(), found.string()};
    }
  }
  return {};
}

// The last -O wins. Without one, clang doesn't optimize.
static std::string OptimizationFlag(const std::vector<std::string> &args)
{
  std::string flag;
  for (const std::string &arg : args) {
    if (arg.starts_with("-O") && arg != "-O0") flag = arg;
    else if (arg == "-O0") flag.clear();
  }
  return flag;
}

bool LiveEngine::ReadBuild(std::string &error)
{
  units.clear();
  others.clear();
  edits++;
  ahead = {};
  last_saved = {~(UZ)0, 0};
  where.clear();
  running.clear();
  system_files.clear();
  stamps.clear();
  image = {};
  if (!image.Load(options.program, error)) return false;
  std::vector<CompileCommand> commands;
  if (!LoadCompileCommands(options.build_dir, commands, error)) return false;

  std::unordered_map<std::string, int> named;
  for (const CompileCommand &command : commands) named[fs::path(command.file).filename().string()]++;
  // Another program's main.cpp isn't this one's: of two that seem to be the same part of it, it's the one that fits better.
  std::vector<int> image_units;
  std::unordered_map<int, std::pair<UZ, UZ>> taken; // by which command, with how many differences
  for (UZ i = 0; i < commands.size(); i++) {
    UZ differences = 0;
    int found = image.FindUnit(commands[i].file, commands[i].output, named[fs::path(commands[i].file).filename().string()] == 1, differences);
    if (found >= 0) {
      auto [other, fresh] = taken.try_emplace(found, std::pair{i, differences});
      if (!fresh && differences >= other->second.second) found = -1;
      else if (!fresh) { image_units[other->second.first] = -1; other->second = {i, differences}; }
    }
    image_units.push_back(found);
  }
  for (UZ i = 0; i < commands.size(); i++) {
    CompileCommand &command = commands[i];
    int image_unit = image_units[i];
    if (image_unit < 0) continue; // another program's
    Unit unit;
    unit.command = std::move(command);
    unit.image_unit = image_unit;
    std::string base = fs::path(unit.command.file).filename().string();
    if (fs::path(unit.command.file).extension() == ".c") unit.cant = base + " is C, which only a build can change";
    std::string flag = OptimizationFlag(unit.command.args);
    if (!flag.empty()) unit.cant = base + " is compiled with " + flag + ", which puts copies of functions into others; live editing needs a debug build (-O0)";
    auto add = [&](const std::string &spelled, const std::string &full) {
      SourceFile file;
      file.key = RealPath(full);
      file.path = spelled;
      Track(file.key);
      auto text = running.find(file.key);
      if (text == running.end()) return false;
      file.map = MapSource(text->second);
      unit.includes.insert(file.key);
      unit.files.push_back(std::move(file));
      return true;
    };
    if (!add(unit.command.spelled, unit.command.file)) continue;
    for (const std::string &name : IncludedSources(running[unit.files[0].key])) {
      add((fs::path(unit.command.spelled).parent_path() / name).string(), (fs::path(unit.command.file).parent_path() / name).string());
    }
    units.push_back(std::move(unit));
  }
  if (units.empty()) {
    error = "none of the sources in " + options.build_dir + "/compile_commands.json are in " + options.program;
    return false;
  }
  ReadIncludes();
  for (Unit &unit : units) {
    if (unit.includes_known) FindSources(unit);
  }
  for (UZ at = 0; at < units.size(); at++) {
    for (UZ i = 0; i < units[at].files.size(); i++) where[units[at].files[i].key].push_back({at, i});
  }
  // If the build doesn't say, any header there may be in any unit. The compiler finds out when one changes.
  if (std::any_of(units.begin(), units.end(), [](const Unit &unit) { return !unit.includes_known; })) {
    std::error_code ignored;
    for (auto it = fs::recursive_directory_iterator(options.source_dir, fs::directory_options::skip_permission_denied, ignored); it != fs::recursive_directory_iterator(); it.increment(ignored)) {
      std::string name = it->path().filename().string();
      if (it->is_directory(ignored)) {
        if (name.starts_with(".") || name == "node_modules" || fs::exists(it->path() / "CMakeCache.txt", ignored)) it.disable_recursion_pending();
        continue;
      }
      static const std::unordered_set<std::string> kinds = {".h", ".hh", ".hpp", ".hxx", ".inl", ".ipp", ".tpp", ".inc", ".def", ".cpp", ".cc", ".cxx", ".c"};
      if (kinds.contains(it->path().extension().string())) Track(RealPath(it->path().string()));
    }
  }
  CheckAge();
  return true;
}

// The .cpp files the unit's file includes, and those that these include at their start, which a unity file's parts
// may do too. In the order in which the compiler gets to what comes after their #includes, but for the unit's own file,
// which is the first here.
void LiveEngine::FindSources(Unit &unit)
{
  std::vector<SourceFile> files;
  std::vector<std::string> inside; // the files being gone through
  std::function<void(const std::string &, const std::string &)> visit = [&](const std::string &spelled, const std::string &full) {
    SourceFile file;
    file.key = RealPath(full);
    file.path = spelled;
    auto text = running.find(file.key);
    if (text == running.end() || !unit.includes.contains(file.key)) return; // it's in an #if that's false
    if (std::find(inside.begin(), inside.end(), file.key) != inside.end()) return;
    file.map = MapSource(text->second);
    bool is_main = inside.empty();
    auto known = std::find_if(files.begin(), files.end(), [&](const SourceFile &other) { return other.key == file.key; });
    if (known != files.end() && IncludedOnce(file.map, text->second)) return;
    std::string directives; // of a part, those at its start: it can only be cut in two outside of everything
    for (const SourceChunk &chunk : file.map.chunks) {
      if (chunk.kind != ChunkKind::DIRECTIVE || chunk.end > file.map.preamble_end) break;
      directives += text->second.substr(chunk.begin, chunk.end - chunk.begin) + "\n";
    }
    inside.push_back(file.key);
    for (const std::string &name : IncludedSources(is_main ? text->second : directives)) {
      auto [as_spelled, in_full] = FindIncluded(unit.command, spelled, full, name);
      if (!in_full.empty()) visit(as_spelled, in_full);
    }
    inside.pop_back();
    if (is_main) files.insert(files.begin(), std::move(file));
    else files.push_back(std::move(file));
  };
  visit(unit.command.spelled, unit.command.file);
  if (!files.empty()) unit.files = std::move(files);
}

// A source saved after it was compiled isn't what the program runs, and there is no telling what is.
void LiveEngine::CheckAge()
{
  for (Unit &unit : units) {
    Stamp built = StampOf(unit.command.output);
    if (built.size < 0) built = StampOf(options.program);
    for (const std::string &key : unit.includes) {
      if (stamps[key].time > built.time && unit.cant.empty()) unit.cant = fs::path(key).filename().string() + " was saved after the program was built";
    }
  }
}

// A file whose text the program is made of. Those of the system aren't edited.
void LiveEngine::Track(const std::string &key)
{
  if (running.contains(key) || key.starts_with("/usr/") || key.starts_with("/lib")) return;
  Stamp stamp = StampOf(key);
  auto text = FS::Local::ReadRawFileString(key);
  if (!text) return;
  running[key] = std::move(*text);
  stamps[key] = stamp;
}

LiveEngine::Stamp LiveEngine::StampOf(const std::string &path)
{
  struct stat info;
  if (stat(path.c_str(), &info) != 0) return {};
  return {(I64)info.st_mtim.tv_sec * 1000000000 + info.st_mtim.tv_nsec, (I64)info.st_size};
}

// Which headers each unit is made of, from what the build noted when it compiled them.
void LiveEngine::ReadIncludes()
{
  std::unordered_map<std::string, std::string> real_paths; // the same headers come up in every unit
  auto include = [&](Unit &unit, const std::string &path) {
    std::string full = (fs::path(unit.command.directory) / path).lexically_normal().string();
    if (full.starts_with("/usr/")) {
      system_files.insert(full);
      // Some builds only note the project's own. Every header of the library reads one of these.
      unit.system_known |= full.find("/c++/") != std::string::npos || full.ends_with("/features.h");
      return;
    }
    auto [entry, fresh] = real_paths.try_emplace(full);
    if (fresh) entry->second = RealPath(full);
    Track(entry->second);
    if (running.contains(entry->second)) unit.includes.insert(entry->second);
  };

  // Ninja keeps them in a file of its own.
  if (fs::exists(options.build_dir + "/build.ninja")) {
    std::unordered_map<std::string, Unit *> by_output;
    for (Unit &unit : units) {
      if (!unit.command.output.empty()) by_output[RealPath(unit.command.output)] = &unit;
    }
    std::string output;
    if (FILE *pipe = popen(("ninja -C '" + options.build_dir + "' -t deps 2>/dev/null").c_str(), "r")) {
      char buffer[65536];
      while (UZ got = fread(buffer, 1, sizeof buffer, pipe)) output.append(buffer, got);
      pclose(pipe);
    }
    Unit *unit = nullptr;
    for (UZ at = 0; at < output.size();) {
      UZ end = std::min(output.find('\n', at), output.size());
      std::string line = output.substr(at, end - at);
      at = end + 1;
      if (line.starts_with("    ")) {
        if (unit) include(*unit, line.substr(4));
      } else if (UZ colon = line.find(": #deps"); colon != std::string::npos) {
        auto found = by_output.find(RealPath((fs::path(options.build_dir) / line.substr(0, colon)).string()));
        unit = found == by_output.end() ? nullptr : found->second;
        if (unit) unit->includes_known = true;
      }
    }
  }
  // Make has a file for each object: `x.o: a.cpp b.h \`
  for (Unit &unit : units) {
    if (unit.includes_known || unit.command.output.empty()) continue;
    auto text = FS::Local::ReadRawFileString(unit.command.output + ".d");
    if (!text) text = FS::Local::ReadRawFileString(fs::path(unit.command.output).replace_extension(".d").string());
    if (!text) continue;
    std::string path;
    bool names = false; // past the colon
    for (UZ at = 0; at <= text->size(); at++) {
      char c = at < text->size() ? (*text)[at] : ' ';
      if (c == '\\' && at + 1 < text->size() && (*text)[at + 1] == ' ') { path += ' '; at++; continue; }
      if (c == '\\') continue;
      if (c != ' ' && c != '\n' && c != '\r' && c != '\t') { path += c; continue; }
      if (path.ends_with(":")) names = true;
      else if (names && !path.empty()) include(unit, path);
      path.clear();
    }
    unit.includes_known = names;
  }
}

bool LiveEngine::Start(std::string &error) { return ReadBuild(error) && Launch(error); }

bool LiveEngine::Launch(std::string &error)
{
  char dir[] = "/tmp/redactor-live-XXXXXX"; // only this user can get into it
  if (!mkdtemp(dir)) { error = "can't make a temporary directory"; return false; }
  std::string path = std::string(dir) + "/agent";
  sockaddr_un address = {};
  address.sun_family = AF_UNIX;
  strncpy(address.sun_path, path.c_str(), sizeof address.sun_path - 1);
  int listener = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
  bool listening = listener >= 0 && bind(listener, (sockaddr *)&address, sizeof address) == 0 && listen(listener, 1) == 0;

  is_child = !options.started_elsewhere;
  if (listening && !is_child) {
    options.started_elsewhere({"LD_PRELOAD=" + options.agent, "REDACTOR_LIVE_SOCKET=" + path, "REDACTOR_LIVE_PROGRAM=" + RealPath(options.program)});
    pollfd wait = {listener, POLLIN, 0};
    while (agent_socket < 0 && !(options.give_up && options.give_up())) {
      if (poll(&wait, 1, 100) > 0) agent_socket = accept4(listener, nullptr, nullptr, SOCK_CLOEXEC);
    }
  } else if (listening) {
    program_pid = fork();
    if (program_pid == 0) {
      const char *preload = getenv("LD_PRELOAD");
      std::string preloads = options.agent + (preload && *preload ? std::string(":") + preload : "");
      setenv("REDACTOR_LIVE_PRELOAD", preload ? preload : "", 1);
      setenv("LD_PRELOAD", preloads.c_str(), 1);
      setenv("REDACTOR_LIVE_SOCKET", path.c_str(), 1);
      setenv("REDACTOR_LIVE_PROGRAM", RealPath(options.program).c_str(), 1);
      if (!options.program_cwd.empty() && chdir(options.program_cwd.c_str()) != 0) _exit(127);
      std::vector<char *> args = {options.program.data()};
      for (std::string &arg : options.program_args) args.push_back(arg.data());
      args.push_back(nullptr);
      execv(options.program.c_str(), args.data());
      _exit(127);
    }
    pollfd wait = {listener, POLLIN, 0};
    for (int i = 0; i < 100 && agent_socket < 0; i++) {
      if (poll(&wait, 1, 100) > 0) agent_socket = accept4(listener, nullptr, nullptr, SOCK_CLOEXEC);
      else if (Poll() != -1) break;
    }
  }
  if (listener >= 0) close(listener);
  std::error_code ignored;
  fs::remove(path, ignored);
  fs::remove(dir, ignored);

  LiveMsg msg;
  LiveHello hello;
  if (agent_socket < 0 || !ReadAll(agent_socket, &msg, sizeof msg) || msg.type != LIVE_MSG_HELLO || msg.size != sizeof hello ||
      !ReadAll(agent_socket, &hello, sizeof hello)) {
    error = program_pid > 0 && exit_status >= 0 ? "the program ended as soon as it started" : "the program didn't load the live agent (is it statically linked?)";
    return false;
  }
  if (!hello.arena) {
    error = "there's no free memory near the program for new code";
    return false;
  }
  program_pid = (int)hello.pid;
  image.exe_base = hello.exe_base;
  arena = hello.arena;
  arena_end = hello.arena + hello.arena_size;
  patched = {};
  patch_names.clear();
  outdated.clear();
  resolved.clear();
  return true;
}

int LiveEngine::Poll()
{
  if (!is_child) {
    // Its status is its parent's to have.
    if (program_pid > 0 && exit_status < 0 && kill(program_pid, 0) != 0 && errno == ESRCH) exit_status = 0;
    return exit_status;
  }
  if (program_pid > 0 && exit_status < 0) {
    int status = 0;
    if (waitpid(program_pid, &status, WNOHANG) == program_pid) {
      exit_status = WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
    }
  }
  return exit_status;
}

void LiveEngine::Stop()
{
  if (agent_socket >= 0) close(agent_socket);
  agent_socket = -1;
  if (is_child && program_pid > 0 && Poll() < 0) {
    kill(program_pid, SIGTERM);
    for (int i = 0; i < 200 && Poll() < 0; i++) usleep(10000);
    if (Poll() < 0) {
      kill(program_pid, SIGKILL);
      waitpid(program_pid, nullptr, 0);
    }
  }
  program_pid = -1;
  exit_status = -1;
}

bool LiveEngine::Knows(const std::string &path) const { return running.contains(RealPath(path)); }

bool LiveEngine::BeingDebugged() const
{
  auto status = ReadProc("/proc/" + std::to_string(program_pid) + "/status");
  UZ at = status.find("TracerPid:\t");
  return at != std::string::npos && status[at + 11] != '0';
}

bool LiveEngine::Request(U32 type, const std::string &body, U32 answer, std::string &reply)
{
  if (agent_socket < 0) return false;
  LiveMsg msg = {type, (U32)body.size()};
  if (!WriteAll(agent_socket, &msg, sizeof msg) || !WriteAll(agent_socket, body.data(), body.size())) return false;
  // It may be running constructors, which may wait for something that never comes.
  pollfd wait = {agent_socket, POLLIN, 0};
  for (int i = 0; poll(&wait, 1, 100) <= 0; i++) {
    if (i < 150) continue;
    close(agent_socket); // what it says later would be taken for the answer to something else
    agent_socket = -1;
    return false;
  }
  if (!ReadAll(agent_socket, &msg, sizeof msg) || msg.type != answer) return false;
  reply.resize(msg.size);
  return ReadAll(agent_socket, reply.data(), reply.size());
}

std::vector<U64> LiveEngine::Resolve(const std::vector<std::string> &names)
{
  std::string ask;
  for (const std::string &name : names) {
    if (!resolved.contains(name)) { ask += name; ask += '\0'; }
  }
  std::string reply;
  if (!ask.empty() && Request(LIVE_MSG_RESOLVE, ask, LIVE_MSG_RESOLVED, reply)) {
    UZ i = 0;
    for (UZ at = 0; at < ask.size() && (i + 1) * 8 <= reply.size(); at = ask.find('\0', at) + 1, i++) {
      U64 address;
      memcpy(&address, reply.data() + i * 8, 8);
      if (address) resolved[ask.c_str() + at] = address;
    }
  }
  std::vector<U64> found;
  for (const std::string &name : names) {
    auto known = resolved.find(name);
    found.push_back(known == resolved.end() ? 0 : known->second);
  }
  return found;
}

UnitRequest LiveEngine::RequestFor(const Unit &unit)
{
  UnitRequest request;
  request.command = unit.command;
  request.full_debug_info = options.debug_info || BeingDebugged();
  request.texts = &running;
  for (const SourceFile &file : unit.files) request.files.push_back({file.path, running[file.key], file.map.preamble_end});
  int image_unit = unit.image_unit;
  request.has_symbol = [this, image_unit](std::string_view name, bool shared) {
    if (Outdated(name, image_unit)) return false;
    return image.Find(name, image_unit, shared) || patched.globals.contains(std::string(name)) ||
           patched.locals.contains(std::to_string(image_unit) + ":" + std::string(name));
  };
  return request;
}

CompilerUnit *LiveEngine::Compiler(Unit &unit, std::string &error)
{
  unit.used = ++clock;
  bool full = options.debug_info || BeingDebugged();
  if (unit.compiler && unit.full_debug_info == full) return unit.compiler.get();
  unit.compiler = {};
  unit.full_debug_info = full;

  UZ alive = 0;
  Unit *oldest = nullptr;
  for (Unit &other : units) {
    if (!other.compiler) continue;
    alive++;
    if (!oldest || other.used < oldest->used) oldest = &other;
  }
  if (alive >= options.max_units && oldest) oldest->compiler = {};

  auto compiler = Box<CompilerUnit>::Make();
  if (!compiler->Start(RequestFor(unit), error)) return nullptr;
  unit.compiler = std::move(compiler);
  unit.compiler_patches = patch_names.size();
  return unit.compiler.get();
}

void LiveEngine::Warm(const std::string &path)
{
  auto found = where.find(RealPath(path));
  std::string ignored;
  if (found != where.end() && units[found->second[0].first].cant.empty()) Compiler(units[found->second[0].first], ignored);
}

// What the objects of the build define and want: read once, when something is asked about them.
void LiveEngine::IndexUnits()
{
  for (Unit &unit : units) {
    if (unit.indexed) continue;
    if (auto object = FS::Local::ReadRawFileString(unit.command.output)) ReadObjectSymbols(*object, unit.symbols);
    unit.indexed = true;
  }
}

bool LiveEngine::Outdated(std::string_view name, int image_unit) const
{
  return !outdated.empty() && (outdated.contains(std::string(name)) || outdated.contains(std::to_string(image_unit) + ":" + std::string(name)));
}

// Files that aren't what the program is made of. All of them are part of any change, whichever
// was saved: compiling one with the old version of another would make a program no build has.
FileTexts LiveEngine::Changed(bool &half_written)
{
  FileTexts changed;
  for (auto &[key, text] : running) {
    Stamp stamp = StampOf(key);
    if (stamp.size < 0) {
      half_written = true; // gone, or about to be replaced
      continue;
    }
    if (stamp == stamps[key]) continue;
    auto now = FS::Local::ReadRawFileString(key);
    if (!now) continue;
    if (*now == text) { stamps[key] = stamp; continue; }
    half_written |= now->empty() && !text.empty();
    changed[key] = std::move(*now);
  }
  return changed;
}

// Whether a header says what it said, on other lines, and nothing in it tells which: then no code changes.
// It takes the compiler to know what does: `assert` is a macro with __LINE__ in it.
bool LiveEngine::OnlyLinesMoved(const std::string &key, const std::string &text)
{
  const std::string &old_text = running[key];
  SourceMap was = MapSource(old_text), now = MapSource(text);
  SourceChange change = CompareSources(was, old_text, now, text);
  if (!change.other.empty() || !change.functions.empty() || !now.balanced || !was.balanced) return false;
  if (change.moved.empty()) return true;
  IZ with = -1;
  for (UZ i = 0; i < units.size(); i++) {
    if (!units[i].includes_known || !units[i].includes.contains(key) || !units[i].cant.empty()) continue;
    if (with < 0 || (units[i].compiler && !units[(UZ)with].compiler)) with = (IZ)i;
  }
  if (with < 0) return false;
  std::string ignored;
  CompilerUnit *compiler = Compiler(units[(UZ)with], ignored);
  const CompilerUnit::Checkpoint *checkpoint = compiler ? compiler->WaitFor(units[(UZ)with].files[0].path, ignored) : nullptr;
  // One read after the checkpoint may use macros that aren't known there.
  if (!checkpoint || checkpoint->tells_callers_line || !checkpoint->files.contains(key)) return false;
  std::vector<std::string> words = checkpoint->line_macros;
  words.insert(words.end(), checkpoint->place_words.begin(), checkpoint->place_words.end());
  for (UZ before = 0; before != words.size();) { // a header may take its macros back at its end
    before = words.size();
    for (const auto &[path, project_text] : running) {
      if (std::any_of(words.begin(), words.end(), [&, &in = project_text](const std::string &word) { return in.find(word) != std::string::npos; })) AddMacrosWith(project_text, words);
    }
    std::sort(words.begin(), words.end());
    words.erase(std::unique(words.begin(), words.end()), words.end());
  }
  for (auto [before, after] : change.moved) {
    const SourceChunk &chunk = now.chunks[after];
    if (chunk.kind == ChunkKind::DIRECTIVE) continue; // a macro says the line of where it's used
    if (MentionsAny(std::string_view(text).substr(chunk.begin, chunk.end - chunk.begin), words)) return false;
  }
  return true;
}

void LiveEngine::Commit(const FileTexts &changed)
{
  edits++;
  ahead = {}; // of what no longer runs; that ends its process
  for (const auto &[key, text] : changed) {
    auto found = where.find(key);
    if (found != where.end()) {
      for (auto [unit, file] : found->second) units[unit].files[file].map = MapSource(text);
    }
    running[key] = text;
  }
}

LiveResult LiveEngine::Save(const std::vector<std::string> &paths)
{
  double start = NowMs();
  LiveResult result;
  auto done = [&](LiveOutcome outcome, std::string detail) {
    result.outcome = outcome;
    result.detail = std::move(detail);
    result.total_ms = NowMs() - start;
    return result;
  };
  for (const std::string &path : paths) {
    std::string name = fs::path(path).filename().string();
    if (name == "CMakeLists.txt" || name.ends_with(".cmake")) return done(LiveOutcome::NEEDS_BUILD, name + " says how to build, so the build has to read it");
  }
  bool half_written = false;
  FileTexts changed = Changed(half_written);
  for (int i = 0; half_written && i < 5; i++) { // by something that empties a file before it fills it
    usleep(10000);
    half_written = false;
    changed = Changed(half_written);
  }
  if (half_written) return done(LiveOutcome::BAD_CODE, "a source file is empty or missing");
  if (changed.empty()) {
    bool known = std::any_of(paths.begin(), paths.end(), [&](const std::string &path) { return Knows(path); });
    return done(LiveOutcome::UNCHANGED, known || paths.empty() ? "" : fs::path(paths[0]).filename().string() + " isn't part of the running program");
  }

  // Comments in headers: known to change nothing without compiling every file that includes them.
  FileTexts moved;
  for (const auto &[key, text] : changed) {
    if (!where.contains(key) && OnlyLinesMoved(key, text)) moved[key] = text;
  }
  if (!moved.empty()) {
    Commit(moved);
    for (const auto &[key, text] : moved) changed.erase(key);
    if (changed.empty()) return done(LiveOutcome::UNCHANGED, "");
  }

  bool handled = false;
  std::string because = "more than one file changed"; // why it has to be compared whole
  if (changed.size() == 1) {
    const auto &[key, text] = *changed.begin();
    auto found = where.find(key);
    std::string base = fs::path(key).filename().string();
    because = found == where.end() ? base + " isn't a source file of its own, nor one that such a file includes at its start" : base + " is compiled in more than one place";
    if (found != where.end() && found->second.size() == 1) {
      auto [unit, file] = found->second[0];
      last_saved = found->second[0];
      // Another unit may have it too, by way of a header.
      std::string quoted = base + "\"";
      bool only_here = true;
      for (UZ i = 0; i < units.size(); i++) {
        if (i == unit) continue;
        if (units[i].includes_known) only_here &= !units[i].includes.contains(key);
        else only_here &= std::none_of(running.begin(), running.end(), [&](const auto &other) { return other.first != units[unit].files[0].key && other.second.find(quoted) != std::string::npos; });
      }
      if (only_here) {
        handled = SaveBodies(unit, file, text, result);
        because = std::move(result.whole_because);
      }
    }
  }
  if (!handled) {
    result = {};
    SaveWhole(changed, result);
    result.whole_because = std::move(because);
  }
  if (result.outcome == LiveOutcome::UNCHANGED || result.outcome == LiveOutcome::SWAPPED) Commit(changed);
  if (std::string ignored; warm_next >= 0) Compiler(units[(UZ)warm_next], ignored); // from the new text
  warm_next = -1;
  result.total_ms = NowMs() - start;
  return result;
}

void LiveEngine::AddNews(const Unit &unit, SessionRequest &request)
{
  for (UZ i = unit.compiler_patches; i < patch_names.size(); i++) {
    if (patch_names[i].first < 0 || patch_names[i].first == unit.image_unit) request.added_symbols.push_back(patch_names[i].second);
  }
  std::string own = std::to_string(unit.image_unit) + ":";
  for (const std::string &name : outdated) {
    UZ colon = name.find(':');
    if (colon == std::string::npos) request.outdated_symbols.push_back(name);
    else if (name.starts_with(own)) request.outdated_symbols.push_back(name.substr(colon + 1));
  }
}

// The file up to the end of the last function wanted, with what is open there closed.
static SessionRequest RequestBodies(const std::string &path, const SourceMap &map, const std::string &text, const std::vector<UZ> &functions, bool to_the_end = false)
{
  SessionRequest request;
  request.path = path;
  if (to_the_end || map.may_open_scopes) { // then what is open there can't be told
    request.rest = text.substr(map.preamble_end);
  } else {
    const SourceChunk &last = map.chunks[*std::max_element(functions.begin(), functions.end())];
    request.rest = text.substr(map.preamble_end, last.end - map.preamble_end) + "\n";
    for (int i = 0; i < last.conditional_depth; i++) request.rest += "#endif\n";
    for (int i = 0; i < last.scope_depth; i++) request.rest += "}\n";
  }
  request.rest_line = "#line " + std::to_string(LineOf(text, map.preamble_end)) + " \"" + path + "\"\n";
  for (UZ index : functions) {
    const SourceChunk &chunk = map.chunks[index];
    request.functions.push_back({chunk.begin - map.preamble_end, chunk.end - map.preamble_end, false, {}});
  }

  // Clang skips the bodies that aren't wanted, but for those that say what a function returns. If one of these is used
  // after all, clang says there's no telling its type, and the unit is compared whole.
  std::vector<const SourceChunk *> unsure;
  std::vector<std::string_view> read;
  auto text_of = [&](const SourceChunk &chunk) { return std::string_view(text).substr(chunk.begin, chunk.end - chunk.begin); };
  for (UZ i = 0; i < map.chunks.size(); i++) {
    const SourceChunk &chunk = map.chunks[i];
    if (chunk.begin < map.preamble_end || chunk.end - map.preamble_end > request.rest.size()) continue;
    if (!chunk.deduced.empty() && text_of(chunk).find('#') == std::string_view::npos) unsure.push_back(&chunk);
    else if (chunk.kind != ChunkKind::FUNCTION || std::find(functions.begin(), functions.end(), i) != functions.end()) read.push_back(text_of(chunk));
  }
  for (UZ i = 0; i < read.size() && !unsure.empty(); i++) { // what's used by one that is used is too
    std::erase_if(unsure, [&](const SourceChunk *chunk) {
      if (!MentionsWord(read[i], chunk->deduced)) return false;
      read.push_back(text_of(*chunk));
      return true;
    });
  }
  for (const SourceChunk *chunk : unsure) request.unneeded.push_back({chunk->body - map.preamble_end, chunk->end - map.preamble_end, chunk->deduced});
  return request;
}

// One file as the program runs it and all that comes after it in the unit, to summarize.
SessionRequest LiveEngine::RequestRunning(const Unit &unit, UZ from)
{
  const SourceFile &file = unit.files[from];
  const std::string &text = running[file.key];
  SessionRequest request;
  request.whole = true;
  request.path = file.path;
  request.rest = text.substr(file.map.preamble_end);
  request.rest_line = "#line " + std::to_string(LineOf(text, file.map.preamble_end)) + " \"" + file.path + "\"\n";
  for (UZ i = from + 1; i < unit.files.size(); i++) request.texts[unit.files[i].key] = running[unit.files[i].key];
  if (from > 0) request.texts[unit.files[0].key] = running[unit.files[0].key]; // which goes on after all the others
  return request;
}

static std::string LambdaNote(int left)
{
  return left == 1 ? "a lambda is gone or captures other things: what was made with it keeps the old code"
                   : std::to_string(left) + " lambdas are gone or capture other things: what was made with them keeps the old code";
}

bool LiveEngine::SaveBodies(UZ unit_index, UZ file_index, const std::string &text, LiveResult &result)
{
  Unit &unit = units[unit_index];
  SourceFile &file = unit.files[file_index];
  const std::string &old_text = running[file.key];
  SourceMap map = MapSource(text);
  SourceChange change = CompareSources(file.map, old_text, map, text);
  if (change.Nothing()) return true;
  auto leave = [&](std::string why) { // it has to be compared whole
    if (why.find("error:") != std::string::npos) why = "a changed function doesn't compile on its own";
    if (why.empty()) why = "the changed functions can't be compiled on their own";
    result.whole_because = std::move(why);
    return false;
  };
  if (!unit.cant.empty()) return leave(unit.cant);
  if (!change.other.empty()) return leave(change.other);
  if (HasAttribute(text, "flatten")) return leave("a function may have copies of others in it (`flatten`)");

  double at = NowMs();
  std::string error;
  CompilerUnit *compiler = Compiler(unit, error);
  const CompilerUnit::Checkpoint *checkpoint = compiler ? compiler->WaitFor(file.path, error) : nullptr;
  result.wait_ms = NowMs() - at;
  if (!checkpoint) {
    unit.compiler = {};
    result.outcome = LiveOutcome::NEEDS_BUILD;
    result.detail = "the live compiler can't parse its file: " + error;
    return true;
  }

  // The file's own macros come after what the checkpoint has seen.
  std::vector<std::string> line_macros = checkpoint->line_macros, counter_macros = checkpoint->counter_macros;
  std::vector<std::string> place_words = checkpoint->place_words, inline_words = checkpoint->inline_words;
  for (auto *words : {&line_macros, &counter_macros, &place_words, &inline_words}) AddMacrosWith(text, *words);
  if (checkpoint->inlines_calls) return leave("a header has code with copies of what it calls (`always_inline`, `flatten`)");
  std::vector<std::string> flatten_words = checkpoint->flatten_words; // the word itself is a name like any other
  std::erase_if(flatten_words, [](const std::string &word) { return word == "flatten" || word == "__flatten__"; });
  if (MentionsAny(text, flatten_words)) return leave("a function may have copies of others in it (`flatten`)");
  for (const SourceChunk &chunk : map.chunks) { // before the body it's about the function itself, which the compiler tells
    std::string_view all = std::string_view(text).substr(chunk.begin, chunk.end - chunk.begin);
    UZ body = chunk.kind == ChunkKind::FUNCTION ? chunk.body - chunk.begin : all.find('{');
    if (body != std::string_view::npos && MentionsAny(all.substr(body), inline_words)) return leave("a function may have copies of others in it (`always_inline`)");
  }

  // What only moved is as it was, unless it says where it is.
  auto text_of = [](const SourceMap &in, std::string_view of, UZ chunk) { return of.substr(in.chunks[chunk].begin, in.chunks[chunk].end - in.chunks[chunk].begin); };
  std::vector<std::pair<UZ, UZ>> pairs = change.before;
  std::vector<std::string> line_words = line_macros; // `assert` has __LINE__ in it, or __builtin_LINE()
  line_words.insert(line_words.end(), place_words.begin(), place_words.end());
  // Something may be told its caller's line by a default argument, without the caller saying so. Then the
  // compiler looks at everything that moved.
  bool tells = checkpoint->tells_callers_line;
  for (const SourceChunk &chunk : map.chunks) {
    if (tells || change.moved.empty()) break;
    if (chunk.kind != ChunkKind::DIRECTIVE) tells = MentionsAny(std::string_view(text).substr(chunk.begin, chunk.body - chunk.begin), place_words);
  }
  std::unordered_set<UZ> only_if_placed;
  UZ places_from = ~(UZ)0;
  for (auto [was, now] : change.moved) {
    if (map.chunks[now].kind == ChunkKind::DIRECTIVE) continue; // a macro says the line of where it's used
    if (tells) places_from = std::min(places_from, map.chunks[now].begin - map.preamble_end);
    bool says = MentionsAny(text_of(map, text, now), line_words);
    if (!says && !tells) continue;
    if (map.chunks[now].kind != ChunkKind::FUNCTION) {
      if (says) return leave("a declaration that says its line moved");
      continue;
    }
    if (map.chunks[now].name == "main") { result.notes.push_back("main keeps its old line numbers"); continue; }
    if (!says) only_if_placed.insert(now);
    change.functions.push_back(now);
    pairs.push_back({was, now});
  }
  if (change.functions.empty() && places_from == ~(UZ)0) return true;
  for (auto [was, now] : pairs) { // `TEST(A, b)` may have registered itself with its line when the program started
    if (!map.chunks[now].is_macro || map.chunks[now].line == file.map.chunks[was].line || !MentionsAny(map.chunks[now].name, line_words)) continue;
    result.notes.push_back("what " + map.chunks[now].name + " did when the program started keeps its old line numbers");
    break;
  }
  bool compare = false;
  for (auto [was, now] : pairs) {
    std::string_view before = text_of(file.map, old_text, was), after = text_of(map, text, now);
    if (MentionsAny(before, counter_macros) || MentionsAny(after, counter_macros)) return leave("__COUNTER__ is used");
    if (!only_if_placed.contains(now)) compare |= HasLocalThings(before) || HasLocalThings(after);
  }
  for (UZ added : change.added) {
    if (MentionsAny(text_of(map, text, added), counter_macros)) return leave("__COUNTER__ is used");
  }

  at = NowMs();
  SessionRequest request = RequestBodies(file.path, map, text, change.functions, places_from != ~(UZ)0);
  request.places_from = places_from;
  for (UZ i = 0; i < change.functions.size(); i++) {
    request.functions[i].only_if_placed = only_if_placed.contains(change.functions[i]);
    if (std::find(change.added.begin(), change.added.end(), change.functions[i]) == change.added.end()) continue;
    const std::string &name = map.chunks[change.functions[i]].name;
    request.functions[i].is_added = true;
    request.functions[i].is_macro = map.chunks[change.functions[i]].is_macro;
    if (request.functions[i].is_macro) request.old_text = old_text;
    else if (name.find("::") == std::string::npos) request.functions[i].called = name; // a member has been declared
  }
  AddNews(unit, request);
  SessionRequest old_request;
  if (!pairs.empty()) {
    std::vector<UZ> old_functions;
    for (auto [was, now] : pairs) old_functions.push_back(was);
    old_request = RequestBodies(file.path, file.map, old_text, old_functions);
    old_request.names_only = true;
    for (UZ i = 0; i < pairs.size(); i++) old_request.functions[i].only_if_placed = only_if_placed.contains(pairs[i].second);
    old_request.added_symbols = request.added_symbols;
    old_request.outdated_symbols = request.outdated_symbols;
  }
  CompileSession after = compiler->Compile(request), before;
  if (compare && !pairs.empty()) before = compiler->Compile(old_request);
  UnitSummary now, was;
  PatchResult patch;
  // An error here may be ours, from taking the text apart: clang has the say on it whole.
  if (!after.ReadNames(now, patch)) return patch.unaffected || leave(patch.errors); // nothing that moved says where it is
  std::vector<std::string> ids;
  int left_behind = 0;
  // Macros can hide lambdas and static variables from HasLocalThings.
  if (!pairs.empty() && (compare || !now.lambdas.empty() || !now.statics.empty() || !now.records.empty())) {
    if (!before.Open()) before = compiler->Compile(old_request);
    bool had = before.ReadNames(was, patch);
    if (!had && !patch.unaffected) return leave(patch.errors);
    if (!CompareStatics(was.statics, now.statics).empty() || !CompareRecords(was.records, now.records).empty()) return leave("a static variable or type in a function changed");
    if (!was.lambdas.empty() || !now.lambdas.empty()) {
      std::unordered_map<std::string_view, UZ> seen;
      for (const LambdaInfo &lambda : was.lambdas) {
        auto known = unit.lambda_ids.find(lambda.context);
        UZ index = seen[lambda.context]++;
        ids.push_back(known != unit.lambda_ids.end() && index < known->second.size() ? known->second[index] : "");
      }
      if (had) before.SendIds(ids);
      if (had && !before.ReadSummary(was, patch)) return leave(patch.errors);
      LambdaMatch match = MatchLambdas(was.lambdas, now.lambdas, next_lambda);
      ids = match.ids;
      left_behind = match.left_behind;
    }
  } else if (!now.lambdas.empty()) {
    ids = MatchLambdas({}, now.lambdas, next_lambda).ids;
  }
  after.SendIds(ids);
  patch = after.ReadObject();
  result.compile_ms = NowMs() - at;
  result.fork_ms = patch.times.fork_ms;
  result.front_ms = patch.times.front_ms;
  result.back_ms = patch.times.back_ms;
  if (!patch.ok) return leave(patch.errors);

  LinkObject object;
  object.object = &patch.object;
  object.functions = &patch.functions;
  object.constructors = &patch.constructors;
  object.unit = unit.image_unit;
  LinkOutput linked;
  if (!Apply({object}, result, linked)) return linked.ok || leave(linked.error); // what can't be linked may work as a whole; what the program refused won't

  result.outcome = LiveOutcome::SWAPPED;
  for (UZ i = 0; i < change.functions.size(); i++) {
    if (std::find(patch.skipped.begin(), patch.skipped.end(), std::to_string(i)) != patch.skipped.end()) continue;
    result.functions++;
    result.detail += (result.detail.empty() ? "" : ", ") + map.chunks[change.functions[i]].name;
  }
  if (left_behind) result.notes.push_back(LambdaNote(left_behind));
  std::unordered_map<std::string, std::vector<std::string>> lists;
  for (UZ i = 0; i < now.lambdas.size(); i++) lists[now.lambdas[i].context].push_back(ids[i]);
  for (const LambdaInfo &lambda : was.lambdas) unit.lambda_ids.erase(lambda.context);
  for (auto &[context, list] : lists) unit.lambda_ids[context] = std::move(list);
  for (const std::string &name : patch.functions) {
    outdated.erase(name);
    outdated.erase(std::to_string(unit.image_unit) + ":" + name);
  }
  ReadObjectSymbols(patch.object, unit.symbols);
  unit.base_known = false;
  unit.patched_in_part = true;
  unit.original.try_emplace(file.key, old_text);
  NoteRunning(linked, result);
  // The files after this one in the unit don't know its new functions.
  if (!change.added.empty() && file_index + 1 < unit.files.size()) {
    unit.compiler = {};
    warm_next = (IZ)unit_index;
  }
  return true;
}

bool LiveEngine::Apply(std::vector<LinkObject> objects, LiveResult &result, LinkOutput &linked)
{
  double at = NowMs();
  LinkInput link;
  link.objects = std::move(objects);
  link.image = &image;
  link.patched = &patched;
  link.outdated = [this](std::string_view name, int unit) { return Outdated(name, unit); };
  link.arena = arena;
  link.arena_end = arena_end;
  link.resolve = [this](const std::vector<std::string> &names) { return Resolve(names); };
  linked = LinkPatch(link);
  result.link_ms = NowMs() - at;
  result.outcome = LiveOutcome::NEEDS_BUILD;
  if (!linked.ok) {
    result.detail = linked.error;
    return false;
  }

  at = NowMs();
  std::string reply;
  LiveApplied applied = {};
  bool answered = Request(LIVE_MSG_APPLY, linked.message, LIVE_MSG_APPLIED, reply) && reply.size() == sizeof applied;
  if (answered) memcpy(&applied, reply.data(), sizeof applied);
  result.apply_ms = NowMs() - at;
  if (!answered || !applied.ok) {
    result.detail = !answered ? "the program has ended, or doesn't answer" : applied.error;
    if (answered && applied.error[0] == '\x01') {
      std::string names;
      for (const std::string &name : linked.untouched) names += (names.empty() ? "`" : ", `") + Demangle(name) + "`";
      result.detail = "the initial value of " + names + " changed, and the program has given it another value since";
    }
    return false;
  }
  arena = linked.arena;
  patched.Add(linked.changes);
  for (const auto &[name, address] : linked.changes.globals) patch_names.push_back({-1, name});
  for (const auto &[name, address] : linked.changes.locals) {
    UZ colon = name.find(':');
    patch_names.push_back({atoi(name.c_str()), name.substr(colon + 1)});
  }
  return true;
}

// Functions that are running have to be called again for their new code to run.
void LiveEngine::NoteRunning(const LinkOutput &linked, LiveResult &result)
{
  if (linked.coroutines) result.notes.push_back("coroutines that have already started finish in the old code");
  if (linked.old_code.empty()) return;
  std::vector<std::pair<U64, U64>> old_code = linked.old_code;
  std::sort(old_code.begin(), old_code.end());
  int memory = open(("/proc/" + std::to_string(program_pid) + "/mem").c_str(), O_RDONLY | O_CLOEXEC);
  if (memory < 0) return;
  std::unordered_set<U64> on_stack;
  std::error_code ignored;
  auto maps = ReadProc("/proc/" + std::to_string(program_pid) + "/maps");
  for (const auto &thread : fs::directory_iterator("/proc/" + std::to_string(program_pid) + "/task", ignored)) {
    // `nr args.. sp pc` for a thread that waits in the kernel; `running` for one that doesn't.
    auto call = ReadProc(thread.path().string() + "/syscall");
    if (call.empty() || maps.empty()) continue;
    UZ last = call.rfind(' ');
    UZ before = last == std::string::npos ? last : call.rfind(' ', last - 1);
    if (before == std::string::npos) continue;
    U64 stack = strtoull(call.c_str() + before + 1, nullptr, 16);
    U64 end = 0;
    for (UZ at = 0; at < maps.size() && !end; at = maps.find('\n', at) + 1) {
      char *next = nullptr;
      U64 from = strtoull(maps.c_str() + at, &next, 16);
      U64 to = strtoull(next + 1, nullptr, 16);
      if (stack >= from && stack < to) end = to;
      if (maps.find('\n', at) == std::string::npos) break;
    }
    if (!end) continue;
    std::vector<U64> words((std::min<U64>(end - stack, 1 << 20)) / 8);
    ssize_t got = pread(memory, words.data(), words.size() * 8, (off_t)stack);
    for (ssize_t i = 0; i < got / 8; i++) {
      auto code = std::upper_bound(old_code.begin(), old_code.end(), std::pair<U64, U64>{words[(UZ)i], ~0ull});
      if (code == old_code.begin()) continue;
      --code;
      if (words[(UZ)i] > code->first && words[(UZ)i] <= code->first + code->second) on_stack.insert(code->first);
    }
  }
  close(memory);
  if (on_stack.empty()) return;
  std::string names;
  U64 base = image.position_independent ? image.exe_base : 0;
  for (const ProgramImage::Table *table : {&image.globals, &image.demoted}) {
    for (const auto &[name, symbol] : *table) {
      if (symbol.type == 2 && on_stack.erase(base + symbol.value)) names += (names.empty() ? "" : ", ") + Demangle(name);
    }
  }
  if (!names.empty()) result.notes.push_back(names + " seems to be running: the new code starts the next time it's called");
}

// How much of the start two versions of a file have in common, up to a line outside of any declaration.
static UZ CommonStart(const SourceMap &map, const std::string &before, const std::string &after)
{
  if (!map.balanced) return 0;
  UZ same = (UZ)(std::mismatch(before.begin(), before.end(), after.begin(), after.end()).first - before.begin());
  UZ start = 0;
  int conditionals = 0;
  for (UZ i = 0; i < map.chunks.size() && map.chunks[i].end < same; i++) {
    const SourceChunk &chunk = map.chunks[i];
    if (chunk.kind == ChunkKind::DIRECTIVE) {
      std::string_view line = std::string_view(before).substr(chunk.begin + 1, chunk.end - chunk.begin - 1);
      line.remove_prefix(std::min(line.find_first_not_of(" \t"), line.size()));
      if (line.starts_with("if")) conditionals++;
      if (line.starts_with("endif")) conditionals--;
    }
    UZ line_end = before.find('\n', chunk.end);
    if (conditionals != 0 || line_end == std::string::npos || line_end >= same) continue;
    if (before.find("/*", chunk.end) < line_end) continue;
    if (i + 1 < map.chunks.size() && map.chunks[i + 1].begin < line_end) continue;
    start = line_end + 1;
  }
  return start;
}

// Finds out what the lambdas outside functions are called in the program, from the text it was built from.
bool LiveEngine::NumberLambdas(Unit &unit, std::string &error)
{
  FileTexts now;
  for (const auto &[key, text] : unit.original) now[key] = running[key];
  UnitComparison comparison;
  if (!comparison.Start(RequestFor(unit), unit.original, now, 0, true, error)) return false;
  PatchResult why;
  UnitSummary built;
  bool ok = comparison.before.ReadNames(built, why);
  if (ok) {
    comparison.before.SendIds(std::vector<std::string>(built.lambdas.size()));
    ok = comparison.before.ReadSummary(built, why);
  }
  if (!ok) {
    error = "the live compiler can't compile what the program was built from: " + why.errors;
    return false;
  }
  std::unordered_map<std::string, std::vector<std::string>> ids;
  for (const LambdaInfo &lambda : built.lambdas) {
    if (lambda.at_namespace_scope) ids[lambda.context].push_back(lambda.id);
  }
  for (auto &[context, list] : ids) unit.lambda_ids.try_emplace(context, std::move(list));
  unit.original.clear();
  return true;
}

// What the program calls the lambdas of what it runs, for giving them the same names again; empty for as
// clang does. `numbered_here`: there are some with a number that counts everything in the unit.
std::vector<std::string> LiveEngine::RunningIds(const Unit &unit, const UnitSummary &was, bool &numbered_here)
{
  std::vector<std::string> ids;
  std::unordered_map<std::string_view, UZ> seen;
  numbered_here = false;
  for (const LambdaInfo &lambda : was.lambdas) {
    auto known = unit.lambda_ids.find(lambda.context);
    UZ index = seen[lambda.context]++;
    ids.push_back(known != unit.lambda_ids.end() && index < known->second.size() ? known->second[index] : "");
    numbered_here |= lambda.at_namespace_scope && lambda.id.empty() && ids.back().empty();
  }
  return ids;
}

// In MB. Compiling ahead of time isn't worth making the machine swap.
static U64 MemoryAvailable()
{
  auto text = ReadProc("/proc/meminfo");
  UZ at = text.find("MemAvailable:");
  return at == std::string::npos ? 0 : strtoull(text.c_str() + at + strlen("MemAvailable:"), nullptr, 10) / 1024;
}

void LiveEngine::Idle()
{
  if (!ahead.session.Open()) {
    if (ahead_tried == edits || last_saved.first >= units.size() || MemoryAvailable() < 1500) return;
    ahead_tried = edits;
    auto [index, from] = last_saved;
    Unit &unit = units[index];
    std::string ignored;
    // Only for one whose compiler is there already, and has got that far.
    if (!unit.compiler || !unit.cant.empty() || (unit.base_known && unit.base_from == from)) return;
    SessionRequest request = RequestRunning(unit, from);
    request.in_background = true;
    ahead.session = unit.compiler->Compile(request);
    ahead.unit = index;
    ahead.from = from;
    ahead.edits = edits;
    ahead.has_ids = false;
    return;
  }
  if (!ahead.session.Ready()) return;
  Unit &unit = units[ahead.unit];
  UnitSummary was;
  PatchResult why;
  if (!ahead.has_ids) {
    bool numbered_here = false;
    if (!ahead.session.ReadNames(was, why)) { ahead = {}; return; }
    std::vector<std::string> ids = RunningIds(unit, was, numbered_here);
    // Then it takes more than this to find out what they are called.
    if (numbered_here && (ahead.from > 0 || unit.patched_in_part)) { ahead = {}; return; }
    ahead.session.SendIds(ids);
    ahead.has_ids = true;
    return;
  }
  if (ahead.session.ReadSummary(was, why)) {
    unit.base = std::move(was);
    unit.base_known = true;
    unit.base_from = ahead.from;
  }
  ahead = {};
}

// Which of the unit's files has the checkpoint to compare from, if all that changed comes after one; past the last if none.
UZ LiveEngine::CheckpointFor(const Unit &unit, const FileTexts &changed, const FileTexts &running)
{
  UZ from = unit.files.size();
  int changed_files = 0;
  for (const auto &[key, text] : changed) {
    if (unit.includes_known && !unit.includes.contains(key)) continue;
    changed_files++;
    for (UZ i = 0; i < unit.files.size(); i++) {
      if (unit.files[i].key != key) continue;
      const std::string &was = running.at(key);
      SourceMap map = MapSource(text);
      UZ preamble = unit.files[i].map.preamble_end;
      if (map.preamble_end == preamble && text.compare(0, preamble, was, 0, preamble) == 0) from = i;
    }
  }
  return changed_files == 1 ? from : unit.files.size();
}

Box<UnitComparison> LiveEngine::StartComparison(const Unit &unit, const FileTexts &changed, bool want_before, std::string &error)
{
  auto main = changed.find(unit.files[0].key);
  UZ split = main == changed.end() ? 0 : CommonStart(unit.files[0].map, running[main->first], main->second);
  FileTexts old_texts;
  for (const auto &[key, text] : changed) {
    if (auto was = running.find(key); was != running.end()) old_texts[key] = was->second;
  }
  auto comparison = Box<UnitComparison>::Make();
  if (!comparison->Start(RequestFor(unit), old_texts, changed, split, want_before, error)) return {};
  return comparison;
}

bool LiveEngine::CompareUnit(const FileTexts &changed, const std::vector<UZ> &affected, const std::vector<UnitChange> &before, UnitChange &change, LiveResult &result, Box<UnitComparison> started)
{
  Unit &unit = units[change.unit];
  auto refuse = [&](LiveOutcome outcome, std::string why) {
    result.outcome = outcome;
    result.detail = std::move(why);
    return false;
  };

  UZ from = CheckpointFor(unit, changed, running);
  bool use_checkpoint = from < unit.files.size();
  double at = NowMs();
  UnitTimes times;
  times.file = unit.files[0].path;
  struct Saying // however it goes
  {
    LiveResult &result; UnitTimes &times; double at;
    ~Saying() { times.total_ms = NowMs() - at; result.units.push_back(times); }
  } saying{result, times, at};
  Box<UnitComparison> comparison;
  CompileSession before_session, after_session;
  bool compared = false;
  bool started_ahead = false; // `before_session` was, while nothing was being saved
  for (int attempt = 0; attempt < 4; attempt++) {
    change.from = use_checkpoint ? from : 0;
    change.from_start = !use_checkpoint;
    bool want_before = !unit.base_known || unit.base_from != change.from;
    std::string error;
    if (use_checkpoint) {
      double wait_from = NowMs();
      CompilerUnit *compiler = Compiler(unit, error);
      const CompilerUnit::Checkpoint *checkpoint = compiler ? compiler->WaitFor(unit.files[from].path, error) : nullptr;
      result.wait_ms += NowMs() - wait_from;
      if (!checkpoint) {
        unit.compiler = {};
        return refuse(LiveOutcome::NEEDS_BUILD, "the live compiler can't parse its file: " + error);
      }
      const SourceFile &file = unit.files[from];
      SessionRequest request = RequestRunning(unit, from);
      started_ahead = want_before && ahead.session.Open() && ahead.edits == edits && ahead.unit == change.unit && ahead.from == from;
      if (started_ahead) before_session = std::move(ahead.session);
      else if (want_before) before_session = compiler->Compile(request);
      request.rest = changed.at(file.key).substr(file.map.preamble_end);
      after_session = compiler->Compile(request);
    } else {
      started_ahead = false;
      if (started && started->before.Open() == want_before) comparison = std::move(started);
      else comparison = StartComparison(unit, changed, want_before, error);
      if (!comparison) return refuse(LiveOutcome::NEEDS_BUILD, error);
      before_session = std::move(comparison->before);
      after_session = std::move(comparison->after);
    }

    PatchResult why, old_why;
    UnitSummary now, was;
    times.from_start = change.from_start;
    if (!after_session.ReadNames(now, why)) {
      if (why.unaffected) return true;
      return refuse(why.unsupported ? LiveOutcome::NEEDS_BUILD : LiveOutcome::BAD_CODE, why.errors);
    }
    // One started ahead of time ends with the compiler it came from. Then it's done again.
    auto again = [&] {
      if (!started_ahead) return false;
      before_session = {};
      after_session = {};
      return true;
    };
    if (want_before && started_ahead && ahead.has_ids) {
      if (!before_session.ReadSummary(was, old_why)) { again(); continue; }
      unit.base = std::move(was);
      unit.base_known = true;
      unit.base_from = change.from;
    } else if (want_before) {
      if (!before_session.ReadNames(was, old_why)) {
        if (again()) continue;
        return refuse(LiveOutcome::NEEDS_BUILD, "the live compiler can't compile what the program was built from: " + old_why.errors);
      }
      bool numbered_here = false;
      std::vector<std::string> ids = RunningIds(unit, was, numbered_here);
      // Clang gives the numbers it gave in the build only to the whole of what the build compiled.
      if (numbered_here && use_checkpoint && from > 0) {
        use_checkpoint = false;
        continue;
      }
      if (numbered_here && unit.patched_in_part) {
        if (unit.original.empty()) return refuse(LiveOutcome::NEEDS_BUILD, "the file has lambdas outside functions, which can't be told apart after the edits made before this one");
        // The numbers count the lambdas in functions too, and those have changed since.
        before_session = {};
        after_session = {};
        comparison = {};
        if (!NumberLambdas(unit, error)) return refuse(LiveOutcome::NEEDS_BUILD, error);
        continue;
      }
      before_session.SendIds(ids);
      if (!before_session.ReadSummary(was, old_why)) {
        if (again()) continue;
        return refuse(LiveOutcome::NEEDS_BUILD, "the live compiler can't compile what the program was built from: " + old_why.errors);
      }
      unit.base = std::move(was);
      unit.base_known = true;
      unit.base_from = change.from;
    }
    LambdaMatch match = MatchLambdas(unit.base.lambdas, now.lambdas, next_lambda);
    change.lambdas_left = match.left_behind;
    after_session.SendIds(match.ids);
    if (!after_session.ReadSummary(change.after, why)) return refuse(why.unsupported ? LiveOutcome::NEEDS_BUILD : LiveOutcome::BAD_CODE, why.errors);
    times.old_text = old_why.times;
    times.new_text = why.times;
    compared = true;
    break;
  }
  if (!compared) return refuse(LiveOutcome::NEEDS_BUILD, "the live compiler couldn't compare the two versions of the file");

  // Which other units' code is current: those that aren't part of this, and those done.
  std::vector<const UnitChange *> done(units.size(), nullptr);
  std::vector<bool> to_come(units.size(), false);
  for (UZ index : affected) to_come[index] = true;
  for (const UnitChange &other : before) { done[other.unit] = &other; to_come[other.unit] = false; }
  std::unordered_set<std::string_view> done_names;
  for (const UnitChange &other : before) {
    for (const FunctionInfo &function : other.after.functions) done_names.insert(function.name);
    for (const VariableInfo &variable : other.after.variables) done_names.insert(variable.name);
  }
  auto has = [&](const Unit &other, std::string_view name) { std::string key(name); return other.symbols.shared.contains(key) || other.symbols.strong.contains(key); };
  CompareContext context;
  context.live_elsewhere = [&](std::string_view name) {
    if (done_names.contains(name)) return true;
    if (outdated.contains(std::string(name))) return false;
    IndexUnits();
    for (UZ i = 0; i < units.size(); i++) {
      if (i != change.unit && !done[i] && !to_come[i] && has(units[i], name)) return true;
    }
    return false;
  };
  context.earlier_elsewhere = [&](std::string_view name) {
    IndexUnits();
    for (UZ i = 0; i < units.size(); i++) {
      if (i != change.unit && !done[i] && !to_come[i] && units[i].image_unit < unit.image_unit && has(units[i], name)) return true;
    }
    return false;
  };
  context.done_already = [&](std::string_view name) {
    return std::any_of(before.begin(), before.end(), [&](const UnitChange &other) { return other.plan.symbols.contains(std::string(name)); });
  };
  context.demangle = Demangle;
  double compare_from = NowMs();
  change.plan = CompareUnits(unit.base, change.after, context);
  times.compare_ms = NowMs() - compare_from;
  if (!change.plan.refusal.empty()) return refuse(LiveOutcome::NEEDS_BUILD, change.plan.refusal);
  if (!change.plan.Nothing()) {
    ModuleCut cut;
    for (const auto &[name, action] : change.plan.symbols) cut.keep.insert(name);
    cut.constructors = change.plan.constructors;
    after_session.SendCut(cut);
    change.object = after_session.ReadObject();
    if (!change.object.ok) return refuse(LiveOutcome::NEEDS_BUILD, change.object.errors);
    times.new_text.back_ms = change.object.times.back_ms;
    result.fork_ms += change.object.times.fork_ms;
    result.front_ms += change.object.times.front_ms;
    result.back_ms += change.object.times.back_ms;
  }
  result.compile_ms += NowMs() - at;
  return true;
}

// Which of the units a change can't matter to, by the names in them (see CompareHeaders). Compiling each to find
// that out is what makes saving a header slow.
std::vector<bool> LiveEngine::CanSkip(const FileTexts &changed, const std::vector<UZ> &affected)
{
  std::vector<bool> skip(affected.size(), false);
  bool any_header = false;
  for (const auto &[key, text] : changed) any_header |= !where.contains(key);
  if (!any_header || (affected.size() < 2 && !options.check_skips)) return skip;

  for (const std::string &path : system_files) {
    if (system_texts.contains(path)) continue;
    std::string &text = system_texts[path];
    if (auto read = FS::Local::ReadRawFileString(path)) text = std::move(*read);
    bool ignored = false;
    CollectMacros(text, system_macros, ignored);
    system_line_words.clear();
  }
  MacroTexts macros = system_macros, own_macros;
  bool pastes = false;
  for (const FileTexts *texts : {(const FileTexts *)&running, &changed}) {
    for (const auto &[key, text] : *texts) CollectMacros(text, own_macros, pastes);
  }
  macros.insert(own_macros.begin(), own_macros.end());

  // The words and the macros that have one of them in them, one way or another.
  auto with = [](std::vector<std::string> words, const MacroTexts &from) {
    for (bool again = true; again;) {
      again = false;
      for (const auto &[name, text] : from) {
        if (std::find(words.begin(), words.end(), name) != words.end()) continue;
        if (std::none_of(words.begin(), words.end(), [&, &in = text](const std::string &word) { return MentionsWord(in, word); })) continue;
        words.push_back(name);
        again = true;
      }
    }
    return words;
  };
  const std::vector<std::string> places = {"source_location", "__builtin_source_location", "__builtin_LINE", "__builtin_COLUMN"};
  std::vector<std::string> line_words = places;
  line_words.push_back("__LINE__");
  if (system_line_words.empty()) { // there are many macros, always the same
    system_line_words = with(std::move(line_words), system_macros);
    system_counter_words = with({"__COUNTER__"}, system_macros);
  }
  line_words = with(system_line_words, own_macros);
  std::vector<std::string> counter_words = with(system_counter_words, own_macros), place_words = with(places, own_macros);

  std::unordered_map<std::string, HeaderChange> headers;
  bool moves = false;
  for (const auto &[key, text] : changed) {
    if (where.contains(key)) continue;
    auto was = running.find(key);
    HeaderChange change;
    if (was == running.end()) change.unclear = "it's new";
    else change = CompareHeaders(was->second, text, macros);
    if (change.unclear.empty() && (MentionsAny(change.moved, line_words) || MentionsAny(change.changed, counter_words))) change.unclear = "something in it says its line";
    for (const std::string &name : change.names) {
      if (change.unclear.empty() && UsedUnnamed(name)) change.unclear = "`" + name + "` can be used without being named";
    }
    moves |= !change.moved.empty();
    headers[key] = std::move(change);
  }
  std::unordered_map<std::string, bool> in_system;
  auto system_has = [&](const std::string &name) {
    auto [entry, fresh] = in_system.try_emplace(name, false);
    if (fresh) entry->second = std::any_of(system_texts.begin(), system_texts.end(), [&](const auto &file) { return MentionsWord(file.second, name); });
    return entry->second;
  };

  for (UZ i = 0; i < affected.size(); i++) {
    const Unit &unit = units[affected[i]];
    bool ordinary = unit.includes_known && unit.system_known;
    for (const std::string &arg : unit.command.args) { // these compile what nobody calls too, or read a file nobody said
      ordinary &= !arg.starts_with("-femit-all-decls") && !arg.starts_with("-fkeep-") && !arg.starts_with("-fcoverage") && !arg.starts_with("-fprofile") && !arg.starts_with("--coverage") &&
                  !arg.starts_with("-include") && !arg.starts_with("-imacros") && !arg.starts_with("-finstrument") && !arg.starts_with("-fmodules");
    }
    std::vector<const HeaderChange *> changes;
    std::vector<std::string> names;
    for (const auto &[key, text] : changed) {
      if (!unit.includes.contains(key)) continue;
      auto header = headers.find(key);
      ordinary &= header != headers.end() && header->second.unclear.empty();
      if (!ordinary) break;
      changes.push_back(&header->second);
      names.insert(names.end(), header->second.names.begin(), header->second.names.end());
    }
    if (!ordinary) continue;
    // Everything else it's made of.
    std::vector<std::string_view> texts;
    for (const HeaderChange *change : changes) texts.push_back(change->rest);
    for (const std::string &key : unit.includes) {
      if (!changed.contains(key)) texts.push_back(running[key]);
    }
    bool mentions = false;
    for (std::string_view text : texts) {
      for (const std::string &name : names) mentions |= MentionsWord(text, name);
      // A function that's told where it's called from may be called by one that moved.
      if (!mentions && moves) mentions = MentionsAny(text, place_words);
      if (mentions) break;
    }
    for (UZ n = 0; n < names.size() && !mentions; n++) {
      mentions = system_has(names[n]) || std::any_of(unit.command.args.begin(), unit.command.args.end(), [&](const std::string &arg) { return MentionsWord(arg, names[n]); }); // -DX=name
    }
    if (!mentions && pastes) {
      std::unordered_set<std::string> words;
      CollectPasted(texts, own_macros, system_macros, words);
      mentions = std::any_of(names.begin(), names.end(), [&](const std::string &name) { return CanPaste(name, words); });
    }
    skip[i] = !mentions;
  }
  // Someone has to say whether it compiles.
  if (std::find(skip.begin(), skip.end(), false) == skip.end()) {
    UZ least = 0;
    for (UZ i = 1; i < affected.size(); i++) {
      if (units[affected[i]].includes.size() < units[affected[least]].includes.size()) least = i;
    }
    skip[least] = false;
  }
  return skip;
}

void LiveEngine::SaveWhole(const FileTexts &changed, LiveResult &result)
{
  result.whole = true;
  std::vector<UZ> affected;
  for (UZ i = 0; i < units.size(); i++) {
    bool includes = !units[i].includes_known;
    for (const auto &[key, text] : changed) includes |= units[i].includes.contains(key);
    if (!includes) continue;
    if (!units[i].cant.empty()) {
      result.outcome = LiveOutcome::NEEDS_BUILD;
      result.detail = units[i].cant;
      return;
    }
    affected.push_back(i);
  }
  // As they are linked: of the copies of an inline function, the first is the program's.
  std::sort(affected.begin(), affected.end(), [&](UZ a, UZ b) { return units[a].image_unit < units[b].image_unit; });

  std::vector<bool> skip = CanSkip(changed, affected);
  std::vector<UZ> skipped;
  std::string doesnt_compile;
  for (UZ i = affected.size(); i-- > 0;) {
    if (!skip[i]) continue;
    UZ index = affected[i];
    if (options.check_skips) {
      UnitChange change;
      change.unit = index;
      LiveResult alone;
      bool compared = CompareUnit(changed, affected, {}, change, alone);
      if (!compared && alone.outcome == LiveOutcome::BAD_CODE) { // then the others have to say so too
        doesnt_compile = units[index].files[0].path + ": " + alone.detail;
      } else if (!compared || !change.plan.Nothing()) {
        result.outcome = LiveOutcome::NEEDS_BUILD;
        result.detail = "SKIPPED BY MISTAKE: " + units[index].files[0].path + ": " + alone.detail;
        for (const auto &[name, action] : change.plan.symbols) result.detail += " " + Demangle(name);
        return;
      }
    }
    affected.erase(affected.begin() + (IZ)i);
    skipped.push_back(index);
    UnitTimes times;
    times.file = units[index].files[0].path;
    times.skipped = true;
    result.units.push_back(std::move(times));
  }

  struct Dropping // what was started for nothing ends
  {
    Box<UnitComparison> &next;
    ~Dropping() { next = {}; }
  } dropping{next_comparison};
  std::vector<UnitChange> changes;
  for (UZ at = 0; at < affected.size(); at++) {
    UnitChange change;
    change.unit = affected[at];
    // Two units at a time, if there's memory for it: nearly all of the time goes into parsing.
    std::string ignored;
    auto start = [&](UZ index) {
      const Unit &unit = units[index];
      if (next_comparison || CheckpointFor(unit, changed, running) < unit.files.size() || MemoryAvailable() < 1500) return;
      next_comparison = StartComparison(unit, changed, !unit.base_known || unit.base_from != 0, ignored);
      next_unit = index;
    };
    Box<UnitComparison> own = next_unit == change.unit ? std::move(next_comparison) : Box<UnitComparison>();
    next_comparison = {};
    if (!own && at + 1 < affected.size()) {
      start(change.unit);
      own = std::move(next_comparison);
    }
    if (own && at + 1 < affected.size()) start(affected[at + 1]);
    if (!CompareUnit(changed, affected, changes, change, result, std::move(own))) return;
    changes.push_back(std::move(change));
  }
  if (!doesnt_compile.empty()) {
    result.outcome = LiveOutcome::NEEDS_BUILD;
    result.detail = "SKIPPED BY MISTAKE: " + doesnt_compile;
    return;
  }

  // Something removed may be used by a file that didn't change, which a build would complain about.
  for (const UnitChange &change : changes) {
    for (const std::string &name : change.plan.gone) {
      bool defined = false, wanted = false;
      IndexUnits();
      for (UZ i = 0; i < units.size(); i++) {
        auto other = std::find_if(changes.begin(), changes.end(), [&](const UnitChange &c) { return c.unit == i; });
        if (other == changes.end() || other->after.functions.empty()) {
          defined |= units[i].symbols.shared.contains(name) || units[i].symbols.strong.contains(name);
          wanted |= units[i].symbols.wanted.contains(name);
        } else {
          auto named = [&](const auto &info) { return info.name == name; };
          defined |= std::any_of(other->after.functions.begin(), other->after.functions.end(), named) || std::any_of(other->after.variables.begin(), other->after.variables.end(), named);
          wanted |= std::find(other->after.referenced.begin(), other->after.referenced.end(), name) != other->after.referenced.end();
        }
      }
      if (defined || !wanted) continue;
      result.outcome = LiveOutcome::NEEDS_BUILD;
      result.detail = "`" + Demangle(name) + "` was removed, but another file uses it";
      return;
    }
  }

  std::vector<LinkObject> objects;
  for (UnitChange &change : changes) {
    if (change.plan.Nothing()) continue;
    LinkObject object;
    object.object = &change.object.object;
    object.unit = units[change.unit].image_unit;
    object.symbols = &change.plan.symbols;
    object.locals = &change.object.locals;
    object.constructors = &change.plan.constructors;
    objects.push_back(object);
  }
  LinkOutput linked;
  if (!objects.empty() && !Apply(std::move(objects), result, linked)) return;
  result.outcome = linked.ok ? LiveOutcome::SWAPPED : LiveOutcome::UNCHANGED;
  result.detail.clear();

  int left = 0;
  std::vector<std::string> names;
  for (UnitChange &change : changes) {
    Unit &unit = units[change.unit];
    left += change.lambdas_left;
    for (const std::string &note : change.plan.notes) {
      if (std::find(result.notes.begin(), result.notes.end(), note) == result.notes.end()) result.notes.push_back(note);
    }
    for (const std::string &name : change.plan.changed) {
      std::string shown = Demangle(name);
      if (std::find(names.begin(), names.end(), shown) == names.end()) names.push_back(shown);
    }
    if (change.after.files.empty()) continue; // nothing that changed is in it

    // What the program has of this unit that the unit hasn't any more, or not as it was: later code mustn't take it for current.
    std::unordered_set<std::string> current;
    for (const FunctionInfo &function : change.after.functions) current.insert(function.name);
    for (const VariableInfo &variable : change.after.variables) current.insert(variable.name);
    IndexUnits();
    std::vector<std::string> lost;
    for (const auto *list : {&unit.symbols.shared, &unit.symbols.strong}) {
      for (const std::string &name : *list) {
        if (!current.contains(name)) lost.push_back(name);
      }
    }
    if (change.from == 0) {
      unit.symbols = {};
      for (const FunctionInfo &function : change.after.functions) {
        if (function.linkage != LiveLinkage::LOCAL) (function.linkage == LiveLinkage::SHARED ? unit.symbols.shared : unit.symbols.strong).insert(function.name);
      }
      for (const VariableInfo &variable : change.after.variables) {
        if (variable.linkage != LiveLinkage::LOCAL) (variable.linkage == LiveLinkage::SHARED ? unit.symbols.shared : unit.symbols.strong).insert(variable.name);
      }
      unit.symbols.wanted.insert(change.after.referenced.begin(), change.after.referenced.end());
    }
    for (std::string &name : lost) {
      // Guards, type information and the like aren't in summaries, and change with what is.
      if (name.starts_with("_ZGV") || name.starts_with("_ZT") || name.starts_with("DW.ref.")) continue;
      bool elsewhere = false;
      for (const Unit &other : units) elsewhere |= &other != &unit && (other.symbols.shared.contains(name) || other.symbols.strong.contains(name));
      if (!elsewhere) outdated.insert(std::move(name));
    }
    std::string own = std::to_string(unit.image_unit) + ":";
    for (const FunctionInfo &function : unit.base.functions) {
      if (function.linkage == LiveLinkage::LOCAL && !current.contains(function.name)) outdated.insert(own + function.name);
    }
    for (const VariableInfo &variable : unit.base.variables) {
      if (variable.linkage == LiveLinkage::LOCAL && !current.contains(variable.name)) outdated.insert(own + variable.name);
    }
    for (const std::string &name : current) {
      outdated.erase(name);
      outdated.erase(own + name);
    }

    unit.original.clear();
    if (change.from == 0) unit.includes_known = true;
    unit.lambda_ids.clear();
    for (const LambdaInfo &lambda : change.after.lambdas) unit.lambda_ids[lambda.context].push_back(lambda.id);
    unit.base = std::move(change.after);
    unit.base_known = true;
    unit.base_from = change.from;
    for (const std::string &path : unit.base.files) {
      std::string key = RealPath((fs::path(unit.command.directory) / path).string());
      if (key.starts_with("/usr/")) system_files.insert(key);
      Track(key);
      if (running.contains(key)) unit.includes.insert(key);
    }
    // Checkpoints that have parsed the old text of something. The last unit used is likely to be edited again.
    bool stale = change.from_start || change.from + 1 < unit.files.size();
    if (stale) {
      if (unit.compiler || warm_next < 0) warm_next = (IZ)change.unit;
      unit.compiler = {};
    }
  }
  for (UZ index : skipped) { // their checkpoints have parsed the old text too
    if (!units[index].compiler) continue;
    units[index].compiler = {};
    if (warm_next < 0 || index == last_saved.first) warm_next = (IZ)index;
  }
  result.functions = (int)names.size();
  for (const UnitChange &change : changes) { // only variables: say which
    if (result.functions) break;
    for (const auto &[name, action] : change.plan.symbols) {
      std::string shown = Demangle(name);
      if (std::find(names.begin(), names.end(), shown) == names.end()) names.push_back(shown);
    }
  }
  std::sort(names.begin(), names.end());
  for (UZ i = 0; i < names.size() && i < 8; i++) result.detail += (i ? ", " : "") + names[i];
  if (names.size() > 8) result.detail += " and " + std::to_string(names.size() - 8) + " more";
  if (left) result.notes.push_back(LambdaNote(left));
  if (linked.ok) NoteRunning(linked, result);
}

bool LiveEngine::Rebuild(std::string &error, double &ms)
{
  double start = NowMs();
  std::string command = options.build_command.empty() ? "cmake --build '" + options.build_dir + "'" : options.build_command;
  std::string output;
  FILE *pipe = popen((command + " 2>&1").c_str(), "r");
  if (!pipe) { error = "can't run " + command; return false; }
  char buffer[4096];
  while (UZ got = fread(buffer, 1, sizeof buffer, pipe)) output.append(buffer, got);
  if (pclose(pipe) != 0) {
    error = output;
    ms = NowMs() - start;
    return false;
  }
  Stop();
  bool started = Start(error);
  ms = NowMs() - start;
  return started;
}
