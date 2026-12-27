#include "TaskHost.hpp"
#include "Basics/SpawnHygiene.hpp"
#include "Basics/PosixSpawnShim.hpp"
#include "Basics/Owned.hpp"
#include "LuaRunner.hpp"
#include "Doctor/Doctor.hpp"
#include <algorithm>
#include <chrono>
#include <cerrno>
#include <filesystem>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <spawn.h>
#include <sys/wait.h>
#include <signal.h>
#include <poll.h>
#include <unistd.h>
#include <fcntl.h>
extern char **environ;
#endif

#if !defined(_WIN32)
// A temporary file holding text for a program's stdin; removed when it goes.
struct StdinFile
{
  std::string path;

  bool Create(const std::string &text)
  {
    std::error_code ec;
    std::string tmpl = (std::filesystem::temp_directory_path(ec) / "redactor-stdin-XXXXXX").string();
    if (ec) return false;
    int fd = mkstemp(tmpl.data());  // private to the user (0600)
    if (fd < 0) return false;
    size_t done = 0;
    while (done < text.size()) {
      ssize_t n = write(fd, text.data() + done, text.size() - done);
      if (n < 0 && errno == EINTR) continue;
      if (n <= 0) {
        close(fd);
        unlink(tmpl.c_str());
        return false;
      }
      done += (size_t)n;
    }
    close(fd);
    path = tmpl;
    return true;
  }

  ~StdinFile() { if (!path.empty()) unlink(path.c_str()); }
};
#endif

#if defined(_WIN32)
static TaskResult ExecuteTaskInternal(const TaskRequest &req, std::mutex &tasks_mutex, std::unordered_map<int, ProcessHandle> &active_pids)
{
  TaskResult res;
  res.task_id = req.task_id;
  if (req.command.empty()) {
    res.exit_code = -1;
    res.output = "Empty command";
    return res;
  }

  std::string cmdline = req.command;
  for (const auto &a : req.args) {
    cmdline += " \"";
    for (char c : a) {
      if (c == '"') cmdline += "\\\"";
      else cmdline += c;
    }
    cmdline += "\"";
  }

  SECURITY_ATTRIBUTES sa;
  sa.nLength = sizeof(SECURITY_ATTRIBUTES);
  sa.bInheritHandle = TRUE;
  sa.lpSecurityDescriptor = NULL;

  HANDLE hRead = NULL, hWrite = NULL;
  if (!CreatePipe(&hRead, &hWrite, &sa, 0)) {
    res.exit_code = -1;
    res.output = "Failed to create pipe";
    return res;
  }
  SetHandleInformation(hRead, HANDLE_FLAG_INHERIT, 0);

  // What the program reads on stdin: a temporary file that is deleted when the
  // last handle to it closes (the program's, once ours is closed below).
  HANDLE hIn = NULL;
  if (!req.input.empty()) {
    char dir[MAX_PATH], path[MAX_PATH];
    HANDLE hOut = INVALID_HANDLE_VALUE;
    if (GetTempPathA(MAX_PATH, dir) && GetTempFileNameA(dir, "rdx", 0, path)) {
      hOut = CreateFileA(path, GENERIC_WRITE, 0, NULL, TRUNCATE_EXISTING, FILE_ATTRIBUTE_TEMPORARY, NULL);
    }
    DWORD written = 0;
    bool ok = hOut != INVALID_HANDLE_VALUE &&
              WriteFile(hOut, req.input.data(), (DWORD)req.input.size(), &written, NULL) && written == req.input.size();
    if (hOut != INVALID_HANDLE_VALUE) CloseHandle(hOut);
    if (ok) {
      hIn = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, &sa, OPEN_EXISTING,
                        FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, NULL);
    }
    if (hIn == NULL || hIn == INVALID_HANDLE_VALUE) {
      DeleteFileA(path);
      CloseHandle(hWrite);
      CloseHandle(hRead);
      res.exit_code = -1;
      res.output = "Failed to prepare the program's input";
      return res;
    }
  }

  STARTUPINFOA si;
  ZeroMemory(&si, sizeof(si));
  si.cb = sizeof(si);
  si.hStdError = hWrite;
  si.hStdOutput = hWrite;
  if (hIn) si.hStdInput = hIn;
  si.dwFlags |= STARTF_USESTDHANDLES;

  PROCESS_INFORMATION pi;
  ZeroMemory(&pi, sizeof(pi));

  const char *cwd = req.cwd.empty() ? nullptr : req.cwd.c_str();
  if (!CreateProcessA(NULL, cmdline.data(), NULL, NULL, TRUE, CREATE_NO_WINDOW, NULL, cwd, &si, &pi)) {
    if (hIn) CloseHandle(hIn);
    CloseHandle(hWrite);
    CloseHandle(hRead);
    res.exit_code = -1;
    res.output = "Failed to spawn command: " + req.command;
    return res;
  }
  CloseHandle(hWrite);
  if (hIn) CloseHandle(hIn);

  {
    std::lock_guard<std::mutex> lock(tasks_mutex);
    active_pids[req.task_id] = pi.hProcess;
  }

  char buf[4096];
  DWORD bytesRead = 0;
  while (ReadFile(hRead, buf, sizeof(buf), &bytesRead, NULL) && bytesRead > 0) {
    res.output.append(buf, bytesRead);
  }
  CloseHandle(hRead);

  DWORD waitRes = WaitForSingleObject(pi.hProcess, req.timeout_ms > 0 ? (DWORD)req.timeout_ms : INFINITE);
  if (waitRes == WAIT_TIMEOUT) {
    res.timed_out = true;
    TerminateProcess(pi.hProcess, 1);
  }

  DWORD exitCode = 0;
  GetExitCodeProcess(pi.hProcess, &exitCode);
  res.exit_code = (int)exitCode;

  CloseHandle(pi.hProcess);
  CloseHandle(pi.hThread);
  return res;
}
#elif defined(__EMSCRIPTEN__)
// A browser starts no processes (and Emscripten's libc has no posix_spawnp).
static TaskResult ExecuteTaskInternal(const TaskRequest &req, std::mutex &, std::unordered_map<int, ProcessHandle> &)
{
  TaskResult res;
  res.task_id = req.task_id;
  res.exit_code = -1;
  res.output = "Tasks can't run in the browser";
  return res;
}
#else
static TaskResult ExecuteTaskInternal(const TaskRequest &req, std::mutex &tasks_mutex, std::unordered_map<int, ProcessHandle> &active_pids)
{
  TaskResult res;
  res.task_id = req.task_id;
  if (req.command.empty()) {
    res.exit_code = -1;
    res.output = "Empty command";
    return res;
  }

  std::vector<std::string> args;
  args.push_back(req.command);
  for (const auto &a : req.args) args.push_back(a);

  std::vector<char *> argv;
  argv.reserve(args.size() + 1);
  for (auto &a : args) argv.push_back(a.data());
  argv.push_back(nullptr);

  int fds[2] = {-1, -1};
#ifdef __APPLE__
  if (pipe(fds) != 0) {
    res.exit_code = -1;
    res.output = "Failed to create pipe";
    return res;
  }
  fcntl(fds[0], F_SETFD, FD_CLOEXEC);
  fcntl(fds[1], F_SETFD, FD_CLOEXEC);
#else
  if (pipe2(fds, O_CLOEXEC) != 0) {
    res.exit_code = -1;
    res.output = "Failed to create pipe";
    return res;
  }
#endif
  Owned<int, close, -1> read_end(fds[0]);
  Owned<int, close, -1> write_end(fds[1]);

  // What the program reads on stdin comes from a private file that goes when
  // the task ends. A pipe would have to be fed while the output is read (a
  // program that fills its output first would deadlock a blocking write), and
  // writing to one the program has closed raises SIGPIPE in the editor.
  StdinFile input;
  if (!req.input.empty() && !input.Create(req.input)) {
    res.exit_code = -1;
    res.output = "Failed to prepare the program's input";
    return res;
  }

  posix_spawn_file_actions_t actions;
  posix_spawn_file_actions_init(&actions);
  posix_spawn_file_actions_addopen(&actions, STDIN_FILENO, input.path.empty() ? "/dev/null" : input.path.c_str(), O_RDONLY, 0);
  posix_spawn_file_actions_adddup2(&actions, write_end, STDOUT_FILENO);
  posix_spawn_file_actions_adddup2(&actions, write_end, STDERR_FILENO);

  if (!req.cwd.empty()) {
#if defined(__GLIBC__) || defined(__APPLE__)
    posix_spawn_file_actions_addchdir_np(&actions, req.cwd.c_str());
#endif
  }

  // A plugin's program gets none of the editor's sockets or files.
  if (!AddCloseInheritedFds(&actions)) {
    posix_spawn_file_actions_destroy(&actions);
    res.exit_code = -1;
    res.output = "Failed to prepare the program's file descriptors";
    return res;
  }

  pid_t pid = -1;
  int spawned = posix_spawnp(&pid, argv[0], &actions, nullptr, argv.data(), environ);
  posix_spawn_file_actions_destroy(&actions);
  write_end.Reset(); // Close write end in parent process

  if (spawned != 0) {
    read_end.Reset();
    res.exit_code = -1;
    res.output = "Failed to spawn command: " + req.command;
    return res;
  }

  {
    std::lock_guard<std::mutex> lock(tasks_mutex);
    active_pids[req.task_id] = pid;
  }

  auto now_ms = []() -> U64 {
    return (U64)std::chrono::duration_cast<std::chrono::milliseconds>(
      std::chrono::steady_clock::now().time_since_epoch()).count();
  };

  U64 deadline = req.timeout_ms > 0 ? now_ms() + (U64)req.timeout_ms : ~(U64)0;
  char buf[4096];

  while (true) {
    U64 now = now_ms();
    if (now >= deadline) {
      res.timed_out = true;
      break;
    }
    U64 left = deadline - now;
    int wait_ms = left > 100 ? 100 : (int)left;
    pollfd pfd = {read_end, POLLIN, 0};
    int ready = poll(&pfd, 1, wait_ms);
    if (ready < 0 && errno != EINTR) break;
    if (ready <= 0) continue;

    ssize_t n = read(read_end, buf, sizeof(buf));
    if (n > 0) {
      res.output.append(buf, (size_t)n);
    } else if (n < 0 && errno == EINTR) {
      continue;
    } else {
      break; // EOF
    }
  }
  read_end.Reset();

  int status = 0;
  bool gone = false;
  if (res.timed_out) {
    kill(pid, SIGTERM);
    U64 grace = now_ms() + 2000;
    while (now_ms() < grace) {
      pid_t got = waitpid(pid, &status, WNOHANG);
      if (got == pid || (got < 0 && errno != EINTR)) { gone = true; break; }
      usleep(10 * 1000);
    }
  } else {
    U64 grace = now_ms() + 5000;
    while (now_ms() < grace) {
      pid_t got = waitpid(pid, &status, WNOHANG);
      if (got == pid || (got < 0 && errno != EINTR)) { gone = true; break; }
      usleep(10 * 1000);
    }
  }

  if (!gone) {
    kill(pid, SIGKILL);
    while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
  }

  if (res.timed_out) {
    res.exit_code = -1;
  } else {
    res.exit_code = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
  }

  return res;
}
#endif

TaskRequest MakeScriptTaskRequest(ScriptTaskSpec spec)
{
  constexpr long long MAX_TIMEOUT_MS = 600000;
  TaskRequest req;
  req.command = std::move(spec.command);
  req.args = std::move(spec.args);
  req.cwd = std::move(spec.cwd);
  req.input = std::move(spec.input);
  if (spec.timeout_ms > 0) req.timeout_ms = (int)std::min<long long>(spec.timeout_ms, MAX_TIMEOUT_MS);
  return req;
}

TaskHost::TaskHost() = default;

TaskHost::~TaskHost() = default;

bool TaskHost::Permitted(const UmkaRunner &runner) const
{
  return runner.Has(Capability::TASKS) && consent &&
         consent->GrantOf(runner.plugin_name, Capability::TASKS) != ConsentGate::Grant::DENIED;
}

bool TaskHost::Permitted(const LuaRunner &runner) const
{
  return runner.Has(Capability::TASKS) && consent &&
         consent->GrantOf(runner.plugin_name, Capability::TASKS) != ConsentGate::Grant::DENIED;
}

static const char *const kTasksRefused = "The user did not allow this plugin to run tasks";

int TaskHost::Dispatch(Pending pending)
{
  int id = pending.request.task_id;
  switch (consent->GrantOf(pending.plugin, Capability::TASKS)) {
  case ConsentGate::Grant::GRANTED:
    Start(std::move(pending));
    break;
  case ConsentGate::Grant::DENIED:
    queue.Finish(std::move(pending), {id, -1, false, kTasksRefused});
    break;
  case ConsentGate::Grant::ASKING:
    waiting_for_consent.push_back(std::move(pending));
    break;
  case ConsentGate::Grant::UNASKED: {
    bool parked = false;
    consent->Request(pending.window, pending.plugin, Capability::TASKS, [&] {
      waiting_for_consent.push_back(pending);
      parked = true;
    });
    if (!parked) queue.Finish(std::move(pending), {id, -1, false, "No way to ask the user"});
    break;
  }
  }
  return id;
}

int TaskHost::Submit(const RefCnt<UmkaRunner> &runner, void *window, TaskRequest request)
{
  if (!runner || !Permitted(*runner)) {
    Doctor::LogWarning("tasks: plugin '%s' does not have 'tasks' permission", runner ? runner->plugin_name.c_str() : "unknown");
    return 0;
  }
  if (request.command.empty()) return 0;
  if (request.command == "@umka") request.command = umka_cli.empty() ? "umka" : umka_cli;

  int id = next_task_id++;
  request.task_id = id;

  if (request.cwd.empty() && cwd_of) {
    request.cwd = cwd_of(window);
  }

  Pending pending = queue.NewPending(runner, window, std::move(request));
  pending.extra = -1;
  return Dispatch(std::move(pending));
}

int TaskHost::Submit(const RefCnt<LuaRunner> &runner, void *window, TaskRequest request, int lua_cb_ref)
{
  if (!runner || !Permitted(*runner)) {
    Doctor::LogWarning("tasks: Lua plugin '%s' does not have 'tasks' permission", runner ? runner->plugin_name.c_str() : "unknown");
    return 0;
  }
  if (request.command.empty()) return 0;
  if (request.command == "@umka") request.command = umka_cli.empty() ? "umka" : umka_cli;

  int id = next_task_id++;
  request.task_id = id;

  if (request.cwd.empty() && cwd_of) {
    request.cwd = cwd_of(window);
  }

  Pending pending = queue.NewPending(runner, window, std::move(request));
  pending.extra = lua_cb_ref;
  return Dispatch(std::move(pending));
}

void TaskHost::Answer(const std::string &plugin, bool granted)
{
  if (!consent || !consent->Answer(plugin, Capability::TASKS, granted)) return;
  Doctor::At("Proc").Info("plugin '%s' %s permission to run tasks", plugin.c_str(), granted ? "was given" : "was refused");

  std::vector<Pending> mine;
  for (auto it = waiting_for_consent.begin(); it != waiting_for_consent.end();) {
    if (it->plugin == plugin) {
      mine.push_back(std::move(*it));
      it = waiting_for_consent.erase(it);
    } else {
      ++it;
    }
  }
  for (Pending &pending : mine) {
    if (granted) Start(std::move(pending));
    else queue.Finish(pending, {pending.request.task_id, -1, false, kTasksRefused});
  }
}

void TaskHost::Start(Pending pending)
{
  int task_id = pending.request.task_id;
  {
    std::lock_guard<std::mutex> lock(tasks_mutex);
    active_tasks[task_id] = true;
  }

  // Runs on a worker: the job's answer is queued by the queue, after the task is no longer
  // active.
  queue.Start(pool, std::move(pending), [this, task_id](TaskResult &out, const TaskRequest &request) {
    out = ExecuteTaskInternal(request, tasks_mutex, active_pids);
    std::lock_guard<std::mutex> lock(tasks_mutex);
    active_tasks.erase(task_id);
    active_pids.erase(task_id);
  });
}

bool TaskHost::Cancel(int task_id)
{
  std::lock_guard<std::mutex> lock(tasks_mutex);
  auto it = active_pids.find(task_id);
  if (it != active_pids.end()) {
#if defined(_WIN32)
    TerminateProcess((HANDLE)it->second, 1);
#else
    kill(it->second, SIGTERM);
#endif
    return true;
  }
  return false;
}

bool TaskHost::IsRunning(int task_id) const
{
  std::lock_guard<std::mutex> lock(tasks_mutex);
  return active_tasks.find(task_id) != active_tasks.end();
}

void TaskHost::Reload(const std::string &plugin)
{
  queue.Reload(plugin);
}

void TaskHost::ForgetWindow(void *window)
{
  queue.ForgetWindow(window);
  // A plugin whose prompt was in that window asks again in the next one.
  std::vector<std::string> dropped;
  for (const Pending &p : waiting_for_consent) if (p.window == window) dropped.push_back(p.plugin);
  std::erase_if(waiting_for_consent, [&](const Pending &p) { return p.window == window; });
  for (const std::string &plugin : dropped) {
    bool still_waiting = false;
    for (const Pending &p : waiting_for_consent) still_waiting |= p.plugin == plugin;
    if (!still_waiting && consent) consent->Withdraw(plugin, Capability::TASKS);
  }
}

void TaskHost::Pump(void *window, const Deliver &deliver, const DeliverLua &deliver_lua)
{
  queue.Pump(window, deliver, [&](const RefCnt<LuaRunner> &runner, const TaskResult &result, const Queue::Pending &from) {
    if (deliver_lua) deliver_lua(runner, result, from.extra);
  });
}
