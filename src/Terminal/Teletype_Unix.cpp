#include "Terminal/Teletype.hpp"
#include "Doctor/Doctor.hpp"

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

extern char **environ;

struct TeletypeImpl
{
  int master_fd = -1;
  int slave_fd = -1;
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
    if (openpty(&master_fd, &slave_fd, nullptr, nullptr, &ws) < 0) {
      Doctor::Fatal("TeletypeImpl[Unix]: Failed to open PTY");
    }

    std::vector<std::string> args = saved_args;
    if (args.empty()) {
      const char *shell = getenv("SHELL");
      args.push_back(shell ? shell : "/bin/sh");
    }

    char **args_ = (char**)malloc(sizeof(char*) * (args.size() + 1));
    size_t i = 0;
    for (const auto &arg : args) {
      args_[i++] = strdup(arg.c_str());
    }
    args_[i] = nullptr;

    pid_t p = fork();
    if (p == 0) {  // child
      close(master_fd);
      setsid();
      if (ioctl(slave_fd, TIOCSCTTY, NULL) == -1) {
        Doctor::Fatal("TeletypeImpl[Unix] ioctl(TIOCSCTTY) failed");
      }

      dup2(slave_fd, 0);
      dup2(slave_fd, 1);
      dup2(slave_fd, 2);
      close(slave_fd);

      if (!saved_cwd.empty()) {
        chdir(saved_cwd.c_str());
      }

      execve(args_[0], args_, environ);
      Doctor::Fatal("TeletypeImpl[Unix] execve failed");
    }

    child_pid = p;
    close(slave_fd);
    slave_fd = -1;

    for (size_t j = 0; j < i; j++) free(args_[j]);
    free(args_);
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
    if (master_fd >= 0) {
      close(master_fd);
      master_fd = -1;
    }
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
    if (master_fd >= 0) {
      close(master_fd);
      master_fd = -1;
    }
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
    if (master_fd < 0) return;
    struct winsize ws = {(U16)std::max(h, I16(0)), (U16)std::max(w, I16(0)), 0, 0};
    ioctl(master_fd, TIOCSWINSZ, &ws);
  }

  auto Read(UZ n, U8 *b) -> std::pair<bool, UZ>
  {
    if (master_fd < 0) return {false, 0};
    struct pollfd fds[1] = {{ master_fd, POLLIN, 0 }};
    if (poll(fds, 1, 0) != 1) return {true, 0};

    ssize_t size = read(master_fd, b, n);
    if (size <= 0) {
      HasExited(nullptr);
      return {false, 0};
    }
    return {true, static_cast<UZ>(size)};
  }

  auto Write(UZ n, U8 *b) -> std::pair<bool, UZ>
  {
    if (master_fd < 0) return {false, 0};
    ssize_t size = write(master_fd, b, n);
    if (size == -1) {
      HasExited(nullptr);
      return {false, 0};
    }
    return {true, static_cast<UZ>(size)};
  }
};

