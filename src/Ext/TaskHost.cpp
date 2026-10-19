#include "TaskHost.hpp"
#include "Basics/PosixSpawnShim.hpp"
#include "LuaRunner.hpp"
#include "Doctor/Doctor.hpp"
#include <chrono>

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

  STARTUPINFOA si;
  ZeroMemory(&si, sizeof(si));
  si.cb = sizeof(si);
  si.hStdError = hWrite;
  si.hStdOutput = hWrite;
  si.dwFlags |= STARTF_USESTDHANDLES;

  PROCESS_INFORMATION pi;
  ZeroMemory(&pi, sizeof(pi));

  const char *cwd = req.cwd.empty() ? nullptr : req.cwd.c_str();
  if (!CreateProcessA(NULL, cmdline.data(), NULL, NULL, TRUE, CREATE_NO_WINDOW, NULL, cwd, &si, &pi)) {
    CloseHandle(hWrite);
    CloseHandle(hRead);
    res.exit_code = -1;
    res.output = "Failed to spawn command: " + req.command;
    return res;
  }
  CloseHandle(hWrite);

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

  posix_spawn_file_actions_t actions;
  posix_spawn_file_actions_init(&actions);
  posix_spawn_file_actions_addopen(&actions, STDIN_FILENO, "/dev/null", O_RDONLY, 0);
  posix_spawn_file_actions_adddup2(&actions, fds[1], STDOUT_FILENO);
  posix_spawn_file_actions_adddup2(&actions, fds[1], STDERR_FILENO);

  if (!req.cwd.empty()) {
#if defined(__GLIBC__) || defined(__APPLE__)
    posix_spawn_file_actions_addchdir_np(&actions, req.cwd.c_str());
#endif
  }

  pid_t pid = -1;
  int spawned = posix_spawnp(&pid, argv[0], &actions, nullptr, argv.data(), environ);
  posix_spawn_file_actions_destroy(&actions);
  close(fds[1]); // Close write end in parent process

  if (spawned != 0) {
    close(fds[0]);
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
    pollfd pfd = {fds[0], POLLIN, 0};
    int ready = poll(&pfd, 1, wait_ms);
    if (ready < 0 && errno != EINTR) break;
    if (ready <= 0) continue;

    ssize_t n = read(fds[0], buf, sizeof(buf));
    if (n > 0) {
      res.output.append(buf, (size_t)n);
    } else if (n < 0 && errno == EINTR) {
      continue;
    } else {
      break; // EOF
    }
  }
  close(fds[0]);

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

TaskHost::TaskHost()
{
  queue = RefCnt<Queue>::Make();
}

TaskHost::~TaskHost() = default;

U64 TaskHost::Generation(const std::string &plugin) const
{
  auto it = generations.find(plugin);
  return it == generations.end() ? 0 : it->second;
}

bool TaskHost::Permitted(const UmkaRunner &runner) const
{
  return runner.HasPermission("tasks") || runner.HasPermission("process");
}

bool TaskHost::Permitted(const LuaRunner &runner) const
{
  return runner.HasPermission("tasks") || runner.HasPermission("process");
}

int TaskHost::Submit(const RefCnt<UmkaRunner> &runner, void *window, TaskRequest request)
{
  if (!runner || !Permitted(*runner)) {
    Doctor::LogWarning("tasks: plugin '%s' does not have 'tasks' permission", runner ? runner->plugin_name.c_str() : "unknown");
    return 0;
  }
  if (request.command.empty()) return 0;

  int id = next_task_id++;
  request.task_id = id;

  if (request.cwd.empty() && cwd_of) {
    request.cwd = cwd_of(window);
  }

  Pending pending;
  pending.runner = runner;
  pending.plugin = runner->plugin_name;
  pending.generation = Generation(runner->plugin_name);
  pending.window = window;
  pending.request = std::move(request);

  Start(std::move(pending));
  return id;
}

int TaskHost::Submit(const RefCnt<LuaRunner> &runner, void *window, TaskRequest request, int lua_cb_ref)
{
  if (!runner || !Permitted(*runner)) {
    Doctor::LogWarning("tasks: Lua plugin '%s' does not have 'tasks' permission", runner ? runner->plugin_name.c_str() : "unknown");
    return 0;
  }
  if (request.command.empty()) return 0;

  int id = next_task_id++;
  request.task_id = id;

  if (request.cwd.empty() && cwd_of) {
    request.cwd = cwd_of(window);
  }

  Pending pending;
  pending.lua_runner = runner;
  pending.plugin = runner->plugin_name;
  pending.generation = Generation(runner->plugin_name);
  pending.window = window;
  pending.request = std::move(request);
  pending.lua_cb_ref = lua_cb_ref;

  Start(std::move(pending));
  return id;
}

void TaskHost::Start(Pending pending)
{
  int task_id = pending.request.task_id;
  {
    std::lock_guard<std::mutex> lock(tasks_mutex);
    active_tasks[task_id] = true;
  }

  auto work = [this, pending]() mutable {
    TaskResult result = ExecuteTaskInternal(pending.request, tasks_mutex, active_pids);
    Finish(std::move(pending), std::move(result));
  };

  if (pool) {
    pool->Enqueue(work);
  } else {
    work();
  }
}

void TaskHost::Finish(Pending pending, TaskResult result)
{
  {
    std::lock_guard<std::mutex> lock(tasks_mutex);
    active_tasks.erase(pending.request.task_id);
    active_pids.erase(pending.request.task_id);
  }
  std::lock_guard<std::mutex> lock(queue_mutex);
  queue->answered.push_back({std::move(pending), std::move(result)});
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
  generations[plugin]++;
}

void TaskHost::ForgetWindow(void *window)
{
  std::lock_guard<std::mutex> lock(queue_mutex);
  for (auto it = queue->answered.begin(); it != queue->answered.end();) {
    if (it->from.window == window) {
      it = queue->answered.erase(it);
    } else {
      ++it;
    }
  }
}

void TaskHost::Pump(void *window, const Deliver &deliver, const DeliverLua &deliver_lua)
{
  if (delivering) return;
  delivering = true;

  std::vector<Answered> mine;
  {
    std::lock_guard<std::mutex> lock(queue_mutex);
    for (auto it = queue->answered.begin(); it != queue->answered.end();) {
      if (it->from.window == window) {
        mine.push_back(std::move(*it));
        it = queue->answered.erase(it);
      } else {
        ++it;
      }
    }
  }

  for (Answered &ans : mine) {
    if (ans.from.generation != Generation(ans.from.plugin)) {
      Doctor::LogWarning("Task answer for plugin '%s' dropped: plugin was reloaded or is gone", ans.from.plugin.c_str());
      continue;
    }
    if (RefCnt<UmkaRunner> u = ans.from.runner.Lock()) {
      if (deliver) deliver(u, ans.result);
      continue;
    }
    if (RefCnt<LuaRunner> l = ans.from.lua_runner.Lock()) {
      if (deliver_lua) deliver_lua(l, ans.result, ans.from.lua_cb_ref);
      continue;
    }
  }

  delivering = false;
}
