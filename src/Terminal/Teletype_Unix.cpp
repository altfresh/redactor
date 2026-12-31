#include "Terminal/Teletype.hpp"
#include "Doctor/Doctor.hpp"
#include "Basics/Owned.hpp"

#if defined(__APPLE__)
  #include <util.h>  // macOS/BSD
#elif defined(__linux__)
  #include <pty.h>   // Linux
#else
  #error "Unsupported platform"
#endif

#include <poll.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include <sys/wait.h>
#include <signal.h>
#include <dirent.h>
#include <cstdlib>
#include <cerrno>
#include <cstring>
#include <string_view>
#if defined(__linux__)
  #include <sys/syscall.h>
#endif

extern char **environ;

// The shell's environment: ours, with the variables that say what terminal
// it's in set to this one. Without them a shell started from Finder (no TERM)
// thinks it's on a dumb terminal, and one started from another terminal
// (TERM=foot, TERM_PROGRAM=iTerm.app) asks for that terminal's features.
static std::vector<std::string> ShellEnvironment()
{
  static const char *const OURS[] = {
    "TERM=xterm-256color",
    "COLORTERM=truecolor",
    "TERM_PROGRAM=Redactor",
  };
  auto replaced = [](const char *entry) {
    for (const char *name : {"TERM=", "COLORTERM=", "TERM_PROGRAM=", "TERM_PROGRAM_VERSION="}) {
      if (strncmp(entry, name, strlen(name)) == 0) return true;
    }
    return false;
  };
  std::vector<std::string> env;
  for (char **e = environ; e && *e; e++) {
    if (!replaced(*e)) env.push_back(*e);
  }
  for (const char *entry : OURS) env.push_back(entry);
  return env;
}

static void CloseInheritedFds()
{
#if defined(__linux__)
  #if defined(SYS_close_range)
  if (syscall(SYS_close_range, 3, ~0U, 0) == 0) {
    return;
  }
  #endif
  DIR *dir = opendir("/proc/self/fd");
  if (dir) {
    int dfd = dirfd(dir);
    struct dirent *ent;
    while ((ent = readdir(dir)) != nullptr) {
      char *end = nullptr;
      long fd = strtol(ent->d_name, &end, 10);
      if (end && *end == '\0' && fd > 2 && fd != dfd) {
        close((int)fd);
      }
    }
    closedir(dir);
    return;
  }
  int max_fd = (int)sysconf(_SC_OPEN_MAX);
  if (max_fd < 0 || max_fd > 4096) max_fd = 1024;
  for (int fd = 3; fd < max_fd; ++fd) {
    close(fd);
  }
#elif defined(__APPLE__)
  DIR *dir = opendir("/dev/fd");
  if (dir) {
    int dfd = dirfd(dir);
    struct dirent *ent;
    while ((ent = readdir(dir)) != nullptr) {
      char *end = nullptr;
      long fd = strtol(ent->d_name, &end, 10);
      if (end && *end == '\0' && fd > 2 && fd != dfd) {
        close((int)fd);
      }
    }
    closedir(dir);
    return;
  }
  int max_fd = getdtablesize();
  if (max_fd < 0 || max_fd > 4096) max_fd = 1024;
  for (int fd = 3; fd < max_fd; ++fd) {
    close(fd);
  }
#else
  int max_fd = 1024;
  for (int fd = 3; fd < max_fd; ++fd) {
    close(fd);
  }
#endif
}

// Ends a forked child that can't become the shell. Not exit(): that would run
// the editor's own exit handlers, in a copy of it that has only this thread.
[[noreturn]] static void _ChildFail(const char *what)
{
  std::string_view parts[] = {"Can't start the terminal: ", what, ": ", strerror(errno), "\r\n"};
  for (std::string_view part : parts) {
    if (write(STDERR_FILENO, part.data(), part.size()) < 0) break;
  }
  _exit(127);
}

struct TeletypeImpl
{
  Owned<int, close, -1> master_fd;
  Owned<int, close, -1> slave_fd;
  pid_t child_pid = -1;
  std::vector<std::string> saved_args;
  std::string saved_cwd;
  I16 saved_w = 80;
  I16 saved_h = 25;
  bool process_exited = false;
  int exit_code = 0;

  void Spawn()
  {
    process_exited = false;
    exit_code = 0;
    struct winsize ws = {(U16)std::max((int)saved_h, 0), (U16)std::max((int)saved_w, 0), 0, 0};
    if (openpty(master_fd.Out(), slave_fd.Out(), nullptr, nullptr, &ws) < 0) {
      Doctor::Fatal("TeletypeImpl[Unix]: Failed to open PTY");
    }

    std::vector<std::string> args = saved_args;
    if (args.empty()) {
      const char *shell = getenv("SHELL");
      args.push_back(shell ? shell : "/bin/sh");
    }

    // execve's argv, pointing into `args`, which outlives the fork.
    std::vector<char *> argv;
    for (std::string &arg : args) {
      argv.push_back(arg.data());
    }
    argv.push_back(nullptr);

    // Built before the fork too: the child mustn't allocate.
    std::vector<std::string> env = ShellEnvironment();
    std::vector<char *> envp;
    for (std::string &entry : env) {
      envp.push_back(entry.data());
    }
    envp.push_back(nullptr);

    pid_t p = fork();
    if (p == 0) {  // child
      close(master_fd.get());
      setsid();
      if (ioctl(slave_fd.get(), TIOCSCTTY, NULL) == -1) {
        _ChildFail("ioctl(TIOCSCTTY)");
      }

      dup2(slave_fd.get(), 0);
      dup2(slave_fd.get(), 1);
      dup2(slave_fd.get(), 2);
      close(slave_fd.get());

      // Close all inherited file descriptors above stderr (#247).
      CloseInheritedFds();

      if (!saved_cwd.empty()) {
        chdir(saved_cwd.c_str());
      }

      execve(argv[0], argv.data(), envp.data());
      _ChildFail(argv[0]);
    }

    child_pid = p;
    slave_fd.Reset();
  }

  TeletypeImpl(const std::vector<std::string> &args__, const std::string &cwd, I16 w, I16 h)
    : saved_args(args__), saved_cwd(cwd), saved_w(w), saved_h(h)
  {
    Spawn();
  }

  // Polls for the child to exit for up to tries * 2ms.
  auto Reap(int tries) -> bool
  {
    int status = 0;
    for (int i = 0; i < tries; i++) {
      if (waitpid(child_pid, &status, WNOHANG) == child_pid) {
        child_pid = -1;
        return true;
      }
      usleep(2000);
    }
    return false;
  }

  ~TeletypeImpl()
  {
    // Close the master before waiting: on macOS a child with output nobody
    // has read yet blocks in exit until it drains, even after SIGKILL, so
    // waiting with the master open could hang forever (#155).
    master_fd.Reset();
    if (child_pid > 0) {
      kill(-child_pid, SIGHUP);
      kill(-child_pid, SIGTERM);
      if (!Reap(10)) {
        kill(-child_pid, SIGKILL);
        kill(child_pid, SIGKILL);
        // Bounded: leaving a zombie behind beats hanging the editor.
        Reap(250);
      }
    }
  }

  auto Restart() -> void
  {
    master_fd.Reset();
    if (child_pid > 0) {
      kill(child_pid, SIGHUP);
      waitpid(child_pid, nullptr, WNOHANG);
      child_pid = -1;
    }
    Spawn();
  }

  auto HasExited(int *out_exit_code) -> bool
  {
    if (process_exited) {
      if (out_exit_code) *out_exit_code = exit_code;
      return true;
    }
    if (child_pid > 0) {
      int status = 0;
      pid_t res = waitpid(child_pid, &status, WNOHANG);
      if (res > 0) {
        process_exited = true;
        child_pid = -1;  // reaped: the pid may be reused, so never signal it again
        if (WIFEXITED(status)) {
          exit_code = WEXITSTATUS(status);
        } else if (WIFSIGNALED(status)) {
          exit_code = 128 + WTERMSIG(status);
        }
        if (out_exit_code) *out_exit_code = exit_code;
        return true;
      }
    }
    return false;
  }

  auto Resize(I16 w, I16 h) -> void
  {
    saved_w = w;
    saved_h = h;
    if (master_fd.get() < 0) return;
    struct winsize ws = {(U16)std::max(h, I16(0)), (U16)std::max(w, I16(0)), 0, 0};
    ioctl(master_fd.get(), TIOCSWINSZ, &ws);
  }

  auto Read(UZ n, U8 *b) -> std::pair<bool, UZ>
  {
    if (master_fd.get() < 0) return {false, 0};
    struct pollfd fds[1] = {{ master_fd.get(), POLLIN, 0 }};
    if (poll(fds, 1, 0) != 1) return {true, 0};

    ssize_t size = read(master_fd.get(), b, n);
    if (size <= 0) {
      HasExited(nullptr);
      return {false, 0};
    }
    return {true, static_cast<UZ>(size)};
  }

  auto Write(UZ n, U8 *b) -> std::pair<bool, UZ>
  {
    if (master_fd.get() < 0) return {false, 0};
    ssize_t size = write(master_fd.get(), b, n);
    if (size == -1) {
      HasExited(nullptr);
      return {false, 0};
    }
    return {true, static_cast<UZ>(size)};
  }
};

