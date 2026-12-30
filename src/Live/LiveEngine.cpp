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
  where.clear();
  running.clear();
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
  std::unordered_set<std::string> right; // compilers
  for (UZ i = 0; i < commands.size(); i++) {
    CompileCommand &command = commands[i];
    int image_unit = image_units[i];
    if (image_unit < 0) continue; // another program's
    if (command.args.empty()) continue;
    if (!right.contains(command.args[0])) {
      if (std::string wrong = WrongCompiler(command); !wrong.empty()) {
        error = fs::path(command.file).filename().string() + " is built with " + wrong;
        return false;
      }
      right.insert(command.args[0]);
    }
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
    if (full.starts_with("/usr/")) return;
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

  // It says hello before anything of its own runs. If it doesn't, that's not worth waiting for.
  timeval limit = {20, 0};
  if (agent_socket >= 0) setsockopt(agent_socket, SOL_SOCKET, SO_RCVTIMEO, &limit, sizeof limit);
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
  limit = {};
  setsockopt(agent_socket, SOL_SOCKET, SO_RCVTIMEO, &limit, sizeof limit);
  program_pid = (int)hello.pid;
  image.exe_base = hello.exe_base;
  arena = hello.arena;
  arena_end = hello.arena + hello.arena_size;
  patched = {};
  patch_names.clear();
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

  // Only function bodies can be swapped in. Every file is looked at before any is touched.
  struct Edit
  {
    UZ unit, file;
    std::string key;
    SourceMap map;
    SourceChange change;
  };
  std::vector<Edit> edits;
  for (const auto &[key, text] : changed) {
    if (!IsPart(key)) continue;
    std::string base = fs::path(key).filename().string();
    auto found = where.find(key);
    if (found == where.end()) return done(LiveOutcome::NEEDS_BUILD, base + " is included by other files, and only function bodies in a source file can be swapped in");
    if (found->second.size() > 1 || IsElsewhere(key, found->second[0].first)) return done(LiveOutcome::NEEDS_BUILD, base + " is compiled in more than one place");
    auto [unit, file] = found->second[0];
    Edit edit = {unit, file, key, MapSource(text), {}};
    edit.change = CompareSources(units[unit].files[file].map, running[key], edit.map, text);
    if (!edit.change.other.empty()) return done(LiveOutcome::NEEDS_BUILD, base + ": " + edit.change.other);
    if (!edit.change.Nothing() && !units[unit].cant.empty()) return done(LiveOutcome::NEEDS_BUILD, units[unit].cant);
    edits.push_back(std::move(edit));
  }
  // In the order the compiler comes to them: a unit's own file goes on after those it includes.
  std::sort(edits.begin(), edits.end(), [](const Edit &a, const Edit &b) { return std::pair(a.unit, a.file - 1) < std::pair(b.unit, b.file - 1); });

  std::string swapped;
  for (Edit &edit : edits) {
    LiveOutcome outcome = edit.change.Nothing() ? LiveOutcome::UNCHANGED : SaveBodies(edit.unit, edit.file, changed[edit.key], edit.map, edit.change, result);
    if (outcome == LiveOutcome::BAD_CODE || outcome == LiveOutcome::NEEDS_BUILD) {
      if (!swapped.empty()) result.notes.push_back("already swapped in: " + swapped);
      result.outcome = outcome;
      result.total_ms = NowMs() - start;
      return result;
    }
    if (outcome == LiveOutcome::SWAPPED) swapped += (swapped.empty() ? "" : ", ") + result.detail;
    Commit({{edit.key, changed[edit.key]}});
    changed.erase(edit.key);
  }
  Commit(changed); // what isn't part of the program
  if (std::string ignored; warm_next >= 0) Compiler(units[(UZ)warm_next], ignored); // from the new text
  warm_next = -1;
  return done(swapped.empty() ? LiveOutcome::UNCHANGED : LiveOutcome::SWAPPED, swapped);
}

// Whether a file that isn't what it was may be in the program. If the build doesn't say what a unit
// includes, it's anything that some file names.
bool LiveEngine::IsPart(const std::string &key) const
{
  if (where.contains(key)) return true;
  bool all_known = true;
  for (const Unit &unit : units) {
    if (unit.includes.contains(key)) return true;
    all_known &= unit.includes_known;
  }
  return !all_known && IsNamed(key, "");
}

// Whether another unit than this one has it too, by way of a header.
bool LiveEngine::IsElsewhere(const std::string &key, UZ unit) const
{
  for (UZ i = 0; i < units.size(); i++) {
    if (i != unit && (units[i].includes_known ? units[i].includes.contains(key) : IsNamed(key, units[unit].files[0].key))) return true;
  }
  return false;
}

// Whether a file of the project, but for one, has its name before a quote or a `>`, as an #include does.
bool LiveEngine::IsNamed(const std::string &key, const std::string &but) const
{
  std::string base = fs::path(key).filename().string();
  return std::any_of(running.begin(), running.end(), [&](const auto &other) {
    return other.first != but && (other.second.find(base + "\"") != std::string::npos || other.second.find(base + ">") != std::string::npos);
  });
}

void LiveEngine::AddNews(const Unit &unit, SessionRequest &request)
{
  for (UZ i = unit.compiler_patches; i < patch_names.size(); i++) {
    if (patch_names[i].first < 0 || patch_names[i].first == unit.image_unit) request.added_symbols.push_back(patch_names[i].second);
  }
}

// The file up to the end of the last function wanted, with what is open there closed. `exact`: as it is
// in the file, so that an error in it is one a build would find too.
static SessionRequest RequestBodies(const std::string &path, const SourceMap &map, const std::string &text, const std::vector<UZ> &functions, bool to_the_end, bool exact)
{
  SessionRequest request;
  request.path = path;
  if (to_the_end || exact || map.may_open_scopes) { // then what is open there can't be told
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

  if (exact) return request;

  // Clang skips the bodies that aren't wanted, but for those that say what a function returns. If one of these is used
  // after all, clang says there's no telling its type, and it's compiled again as it is.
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

// A type or a variable in a function goes by the function's mangled name.
static std::string ShowNames(std::string why)
{
  UZ from = why.find("`_Z");
  UZ end = from == std::string::npos ? from : why.find("::", from);
  if (end != std::string::npos) why.replace(from + 1, end - from - 1, Demangle(why.substr(from + 1, end - from - 1)));
  return why;
}

static std::string LambdaNote(int left)
{
  return left == 1 ? "a lambda is gone or captures other things: what was made with it keeps the old code"
                   : std::to_string(left) + " lambdas are gone or capture other things: what was made with them keeps the old code";
}

LiveOutcome LiveEngine::SaveBodies(UZ unit_index, UZ file_index, const std::string &text, const SourceMap &map, SourceChange &change, LiveResult &result)
{
  Unit &unit = units[unit_index];
  SourceFile &file = unit.files[file_index];
  const std::string &old_text = running[file.key];
  auto leave = [&](std::string why) {
    result.detail = why.empty() ? "the live compiler can't compile the changed functions" : std::move(why);
    return LiveOutcome::NEEDS_BUILD;
  };
  if (HasAttribute(text, "flatten")) return leave("a function may have copies of others in it (`flatten`)");

  double at = NowMs();
  std::string error;
  CompilerUnit *compiler = Compiler(unit, error);
  const CompilerUnit::Checkpoint *checkpoint = compiler ? compiler->WaitFor(file.path, error) : nullptr;
  result.wait_ms += NowMs() - at;
  if (!checkpoint) {
    unit.compiler = {};
    return leave("the live compiler can't parse its file: " + error);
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
  if (change.functions.empty() && places_from == ~(UZ)0) return LiveOutcome::UNCHANGED;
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
  UnitSummary now, was;
  PatchResult patch;
  std::vector<std::string> ids;
  int left_behind = 0;
  // An error may be ours, from taking the text apart: then it's compiled again as it is in the file.
  for (bool exact : {false, true}) {
    SessionRequest request = RequestBodies(file.path, map, text, change.functions, places_from != ~(UZ)0, exact);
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
      for (auto [before, after] : pairs) old_functions.push_back(before);
      old_request = RequestBodies(file.path, file.map, old_text, old_functions, false, exact);
      old_request.names_only = true;
      for (UZ i = 0; i < pairs.size(); i++) old_request.functions[i].only_if_placed = only_if_placed.contains(pairs[i].second);
      old_request.added_symbols = request.added_symbols;
    }
    now = {};
    was = {};
    ids.clear();
    left_behind = 0;
    CompileSession after = compiler->Compile(request), before;
    if (compare && !pairs.empty()) before = compiler->Compile(old_request);
    if (!after.ReadNames(now, patch)) {
      if (patch.unaffected) return LiveOutcome::UNCHANGED; // nothing that moved says where it is
      if (patch.unsupported) return leave(patch.errors);
      continue;
    }
    // Macros can hide lambdas and static variables from HasLocalThings.
    if (!pairs.empty() && (compare || !now.lambdas.empty() || !now.statics.empty() || !now.records.empty())) {
      if (!before.Open()) before = compiler->Compile(old_request);
      bool had = before.ReadNames(was, patch);
      if (!had && !patch.unaffected) {
        if (!patch.unsupported && !exact) continue;
        return leave("the live compiler can't compile what the program was built from: " + patch.errors);
      }
      std::string differs = CompareStatics(was.statics, now.statics);
      if (differs.empty()) differs = CompareRecords(was.records, now.records);
      if (!differs.empty()) return leave(ShowNames(differs));
      if (!was.lambdas.empty() || !now.lambdas.empty()) {
        std::unordered_map<std::string_view, UZ> seen;
        for (const LambdaInfo &lambda : was.lambdas) {
          auto known = unit.lambda_ids.find(lambda.context);
          UZ index = seen[lambda.context]++;
          ids.push_back(known != unit.lambda_ids.end() && index < known->second.size() ? known->second[index] : "");
        }
        if (had) before.SendIds(ids);
        if (had && !before.ReadIds(was, patch)) return leave(patch.errors);
        LambdaMatch match = MatchLambdas(was.lambdas, now.lambdas, next_lambda);
        ids = match.ids;
        left_behind = match.left_behind;
      }
    } else if (!now.lambdas.empty()) {
      ids = MatchLambdas({}, now.lambdas, next_lambda).ids;
    }
    after.SendIds(ids);
    patch = after.ReadObject();
    if (patch.ok || patch.unsupported) break;
  }
  result.compile_ms += NowMs() - at;
  result.fork_ms += patch.times.fork_ms;
  result.front_ms += patch.times.front_ms;
  result.back_ms += patch.times.back_ms;
  if (!patch.ok) {
    if (patch.unsupported) return leave(patch.errors);
    result.detail = patch.errors;
    return LiveOutcome::BAD_CODE;
  }

  LinkObject object;
  object.object = &patch.object;
  object.functions = &patch.functions;
  object.constructors = &patch.constructors;
  object.unit = unit.image_unit;
  LinkOutput linked;
  if (!Apply(object, result, linked)) return LiveOutcome::NEEDS_BUILD;

  result.detail.clear();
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
  NoteRunning(linked, result);
  // The files after this one in the unit don't know its new functions.
  if (!change.added.empty() && file_index + 1 < unit.files.size()) {
    unit.compiler = {};
    warm_next = (IZ)unit_index;
  }
  return LiveOutcome::SWAPPED;
}

bool LiveEngine::Apply(const LinkObject &object, LiveResult &result, LinkOutput &linked)
{
  double at = NowMs();
  LinkInput link;
  link.object = object;
  link.image = &image;
  link.patched = &patched;
  link.arena = arena;
  link.arena_end = arena_end;
  link.resolve = [this](const std::vector<std::string> &names) { return Resolve(names); };
  linked = LinkPatch(link);
  result.link_ms += NowMs() - at;
  if (!linked.ok) {
    result.detail = linked.error;
    return false;
  }

  at = NowMs();
  std::string reply;
  LiveApplied applied = {};
  bool answered = Request(LIVE_MSG_APPLY, linked.message, LIVE_MSG_APPLIED, reply) && reply.size() == sizeof applied;
  if (answered) memcpy(&applied, reply.data(), sizeof applied);
  result.apply_ms += NowMs() - at;
  if (!answered || !applied.ok) {
    result.detail = !answered ? "the program has ended, or doesn't answer" : applied.error;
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

bool LiveEngine::Rebuild(std::string &error, double &ms)
{
  double start = NowMs();
  std::string command = options.build_command.empty() ? "cmake --build '" + options.build_dir + "'" : options.build_command;
  // Its output goes to a file, not a pipe: what a build leaves running could keep a pipe open for good.
  char log[] = "/tmp/redactor-live-build-XXXXXX";
  int file = mkostemp(log, O_CLOEXEC);
  if (file < 0) { error = "can't make a temporary file"; return false; }
  pid_t child = fork();
  if (child == 0) {
    dup2(file, 1);
    dup2(file, 2);
    execl("/bin/sh", "sh", "-c", command.c_str(), nullptr);
    _exit(127);
  }
  int status = -1;
  while (child > 0 && waitpid(child, &status, 0) < 0 && errno == EINTR) {}
  std::string output;
  char buffer[4096];
  lseek(file, 0, SEEK_SET);
  for (ssize_t got; (got = read(file, buffer, sizeof buffer)) > 0;) output.append(buffer, (UZ)got);
  close(file);
  unlink(log);
  if (child < 0 || status != 0) {
    error = child < 0 ? "can't run " + command : output;
    ms = NowMs() - start;
    return false;
  }
  Stop();
  bool started = Start(error);
  ms = NowMs() - start;
  return started;
}
