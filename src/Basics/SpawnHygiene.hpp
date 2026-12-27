#pragma once
// What every process the editor starts with posix_spawn must not inherit.
// The server's listening and client sockets (ixwebsocket opens them without
// close-on-exec), language-server pipes, open files: a child that inherits
// the listening socket could accept() the next client's connection, token
// and all. Terminals close fds themselves (Teletype_Unix.cpp); SDL's process
// API (language servers, debuggers, the agent) closes them too.
#if !defined(_WIN32) && !defined(__EMSCRIPTEN__)
#include <dirent.h>
#include <fcntl.h>
#include <spawn.h>
#include <stdlib.h>
#include <unistd.h>

// Adds to `fa` the closing of every fd above stderr in the child. Call it
// after the dup2 actions that put pipes on 0-2: actions run in order.
inline bool AddCloseInheritedFds(posix_spawn_file_actions_t *fa)
{
#if defined(__GLIBC__) && (__GLIBC__ > 2 || (__GLIBC__ == 2 && __GLIBC_MINOR__ >= 34))
  // One atomic action: no fd another thread opens in the meantime slips by.
  return posix_spawn_file_actions_addclosefrom_np(fa, STDERR_FILENO + 1) == 0;
#else
  // Every fd open now that would survive exec. One another thread opens
  // after this list is made can still leak: the same gap SDL leaves.
#if defined(__APPLE__)
  const char *fd_dir = "/dev/fd";
#else
  const char *fd_dir = "/proc/self/fd";
#endif
  DIR *dir = opendir(fd_dir);
  if (!dir) return false;
  int own = dirfd(dir);
  bool ok = true;
  while (struct dirent *entry = readdir(dir)) {
    int fd = atoi(entry->d_name);
    if (fd <= STDERR_FILENO || fd == own) continue;
    int flags = fcntl(fd, F_GETFD);
    if (flags < 0 || (flags & FD_CLOEXEC)) continue;
    if (posix_spawn_file_actions_addclose(fa, fd) != 0) { ok = false; break; }
  }
  closedir(dir);
  return ok;
#endif
}
#endif
