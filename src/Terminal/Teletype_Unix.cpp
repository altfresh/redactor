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

extern char **environ;

struct TeletypeImpl
{
  int master_fd;
  int slave_fd;

  TeletypeImpl(const std::vector<std::string> &args__, I16 w, I16 h)
  {
    if (w < 0) w = 0;
    if (h < 0) h = 0;

    struct winsize ws = {(U16)h, (U16)w, 0, 0};
    if (openpty(&master_fd, &slave_fd, nullptr, nullptr, &ws) < 0) {
      Doctor::Fatal("TeletypeImpl[Unix]: Failed to open PTY");
    }
    Doctor::LogInfo("TeletypeImpl[Unix]: OpenPTY ok");

    std::vector<std::string> args = args__;

    if (args.empty()) {
      const char *shell = getenv("SHELL");
      args.push_back(shell ? shell : "/bin/sh");
    }

    char **args_ = (char**)malloc(sizeof(char*) * (args.size() + 1));
    size_t i = 0;
    for (const auto &arg : args) {
      char *s = strdup(arg.c_str());
      args_[i++] = s;
    }
    args_[i] = nullptr;

    int p = fork();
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

      execve(args_[0], args_, environ);
      Doctor::Fatal("TeletypeImpl[Unix] execve failed");
    }

    // Cleanup child arg memory in parent
    for (size_t j = 0; j < i; j++) free(args_[j]);
    free(args_);
  }

  auto Resize(I16 w, I16 h) -> void
  {
    struct winsize ws = {(U16)std::max(h, I16(0)), (U16)std::max(w, I16(0)), 0, 0};
    if (ioctl(master_fd, TIOCSWINSZ, &ws) < 0) {
      Doctor::Fatal("TeletypeImpl[Unix]: Failed to resize PTY");
    }
  }

  auto Read(UZ n, U8 *b) -> std::pair<bool, UZ>
  {
    struct pollfd fds[1] = {{ master_fd, POLLIN, 0 }};
    if (poll(fds, 1, 0) != 1) return {true, 0};

    ssize_t size = read(master_fd, b, n);
    if (size == -1) return {false, 0};
    return {true, static_cast<UZ>(size)};
  }

  auto Write(UZ n, U8 *b) -> std::pair<bool, UZ>
  {
    ssize_t size = write(master_fd, b, n);
    if (size == -1) return {false, 0};
    return {true, static_cast<UZ>(size)};
  }
};

