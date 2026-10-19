#pragma once

// Android before API 34 lacks parts of spawn.h. Bionic declares
// posix_spawn_file_actions_* and posix_spawnp only from API 28, and
// posix_spawn_file_actions_addchdir_np only from API 34. minSdk is 24, so on
// those releases the calls below are renamed to a fork-and-exec version with
// the same results. Include this after <spawn.h>, in the files that spawn
// processes. It does nothing off Android.

#if defined(__ANDROID__) && __ANDROID_API__ < 34

#include <spawn.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <fcntl.h>
#include <unistd.h>
#include <cerrno>
#include <string>
#include <vector>

struct redactor_spawn_actions_t
{
  enum class Kind { OPEN, DUP2, CLOSE, CHDIR };
  struct Action
  {
    Kind kind;
    int fd;
    int newfd;
    int flags;
    mode_t mode;
    std::string path;
  };
  std::vector<Action> actions;
};

inline int redactor_spawn_file_actions_init(redactor_spawn_actions_t *actions)
{
  actions->actions.clear();
  return 0;
}

inline int redactor_spawn_file_actions_destroy(redactor_spawn_actions_t *actions)
{
  actions->actions.clear();
  return 0;
}

inline int redactor_spawn_file_actions_addopen(redactor_spawn_actions_t *actions, int fd, const char *path, int flags, mode_t mode)
{
  actions->actions.push_back({redactor_spawn_actions_t::Kind::OPEN, fd, -1, flags, mode, path});
  return 0;
}

inline int redactor_spawn_file_actions_adddup2(redactor_spawn_actions_t *actions, int fd, int newfd)
{
  actions->actions.push_back({redactor_spawn_actions_t::Kind::DUP2, fd, newfd, 0, 0, {}});
  return 0;
}

inline int redactor_spawn_file_actions_addclose(redactor_spawn_actions_t *actions, int fd)
{
  actions->actions.push_back({redactor_spawn_actions_t::Kind::CLOSE, fd, -1, 0, 0, {}});
  return 0;
}

inline int redactor_spawn_file_actions_addchdir_np(redactor_spawn_actions_t *actions, const char *path)
{
  actions->actions.push_back({redactor_spawn_actions_t::Kind::CHDIR, -1, -1, 0, 0, path});
  return 0;
}

// Like posix_spawnp. A failure to start the program (for example, a missing
// binary) is reported as an error number, not as a child that exited 127. A
// close-on-exec pipe carries the child's errno back until exec succeeds.
inline int redactor_spawnp(pid_t *pid, const char *file, const redactor_spawn_actions_t *actions, const void *, char *const argv[], char *const envp[])
{
  int err_pipe[2];
  if (pipe2(err_pipe, O_CLOEXEC) != 0) {
    return errno;
  }

  pid_t child = fork();
  if (child < 0) {
    int err = errno;
    close(err_pipe[0]);
    close(err_pipe[1]);
    return err;
  }

  if (child == 0) {
    int fail = 0;
    if (actions) {
      for (const auto &act : actions->actions) {
        switch (act.kind) {
          case redactor_spawn_actions_t::Kind::OPEN: {
            int fd = open(act.path.c_str(), act.flags, act.mode);
            if (fd < 0) {
              fail = errno;
              break;
            }
            if (fd != act.fd) {
              if (dup2(fd, act.fd) < 0) fail = errno;
              close(fd);
            }
            break;
          }
          case redactor_spawn_actions_t::Kind::DUP2:
            if (dup2(act.fd, act.newfd) < 0) fail = errno;
            break;
          case redactor_spawn_actions_t::Kind::CLOSE:
            close(act.fd);
            break;
          case redactor_spawn_actions_t::Kind::CHDIR:
            if (chdir(act.path.c_str()) != 0) fail = errno;
            break;
        }
        if (fail) break;
      }
    }
    if (!fail) {
      environ = const_cast<char **>(envp);
      execvp(file, argv);
      fail = errno;
    }
    (void)!write(err_pipe[1], &fail, sizeof(fail));
    _exit(127);
  }

  close(err_pipe[1]);
  int child_err = 0;
  ssize_t n;
  do {
    n = read(err_pipe[0], &child_err, sizeof(child_err));
  } while (n < 0 && errno == EINTR);
  close(err_pipe[0]);

  if (n == (ssize_t)sizeof(child_err)) {
    int status = 0;
    while (waitpid(child, &status, 0) < 0 && errno == EINTR) {}
    return child_err;
  }

  *pid = child;
  return 0;
}

#define posix_spawn_file_actions_t redactor_spawn_actions_t
#define posix_spawn_file_actions_init redactor_spawn_file_actions_init
#define posix_spawn_file_actions_destroy redactor_spawn_file_actions_destroy
#define posix_spawn_file_actions_addopen redactor_spawn_file_actions_addopen
#define posix_spawn_file_actions_adddup2 redactor_spawn_file_actions_adddup2
#define posix_spawn_file_actions_addclose redactor_spawn_file_actions_addclose
#define posix_spawn_file_actions_addchdir_np redactor_spawn_file_actions_addchdir_np
#define posix_spawnp redactor_spawnp

#endif
