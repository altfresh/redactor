#include "Terminal/Teletype.hpp"
#include "Doctor/Doctor.hpp"
#include <pty.h>
#include <poll.h>
#include <unistd.h>

struct TeletypeImpl
{
  int master_fd;
  int slave_fd;

  TeletypeImpl(I16 w, I16 h)
  {
    if (w<0) w=0;
    if (h<0) h=0;

    struct winsize ws = {(U16)h, (U16)w, 0, 0};
    if (openpty(&master_fd, &slave_fd, nullptr, nullptr, &ws) < 0) {
      Doctor::Fatal("TeletypeImpl[Unix]: Failed to open PTY");
    }

    Doctor::LogInfo("TeletypeImpl[Unix]: OpenPTY ok");

    int p = fork();
    if (p == 0) {
      close(master_fd);

      setsid();
      if (ioctl(slave_fd, TIOCSCTTY, NULL) == -1) {
        Doctor::Fatal("TeletypeImpl[Unix] !ioctl(TIOCSCTTY)");
      }

      dup2(slave_fd, 0);
      dup2(slave_fd, 1);
      dup2(slave_fd, 2);
      close(slave_fd);

      const char *shell = getenv("SHELL") ? getenv("SHELL") : "/bin/sh";
      execle(shell, shell, NULL, environ);
    }
  }

  auto Resize(I16 w, I16 h) -> void
  {
    if (w<0) w=0;
    if (h<0) h=0;

    struct winsize ws = {(U16)h, (U16)w, 0, 0};
    if (ioctl(master_fd, TIOCSWINSZ, &ws) < 0) {
      Doctor::Fatal("TeletypeImpl[Unix]: Failed to resize PTY");
    }
  }

  auto Read(UZ n, U8 *b) -> std::pair<bool, UZ>
  {
    struct pollfd fds[1] {};
    fds[0].fd = master_fd;
    fds[0].events = POLLIN;

    if (poll(fds, 1, 0) != 1) {
      return {true, 0};
    }

    ssize_t size = read(master_fd, b, n);
    if (size == -1) {
      return {false, 0};
    }
    return {true, size};
  }

  auto Write(UZ n, U8 *b) -> std::pair<bool, UZ>
  {
    ssize_t size = write(master_fd, b, n);
    if (size == -1) {
      return {false, 0};
    }
    return {true, size};
  }
};