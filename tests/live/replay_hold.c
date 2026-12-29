/* Holds a program at main() until the replay says go, so that its tests only run after the
 * patches are in. Preloaded by replay.py, next to the live agent.
 *
 * It waits in main(), not in a library constructor: constructors of preloaded libraries run
 * last one first, so this one's would keep the agent from starting. At main() the program's
 * own globals are constructed too, as in any running program that is edited live.
 *
 *   REPLAY_HOLD_PROGRAM  the executable to hold; every other process is left alone
 *   REPLAY_HOLD_DIR      `held` is made there when main() is reached; it goes on when `go` exists
 *   REPLAY_HOLD_OUTPUT   the program's stdout and stderr go to this file
 */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

typedef int (*MainFn)(int, char **, char **);
typedef int (*StartFn)(MainFn, int, char **, void (*)(void), void (*)(void), void (*)(void), void *);

static MainFn real_main;

static int HeldMain(int argc, char **argv, char **envp)
{
  const char *program = getenv("REPLAY_HOLD_PROGRAM");
  const char *dir = getenv("REPLAY_HOLD_DIR");
  const char *output = getenv("REPLAY_HOLD_OUTPUT");
  char self[4096];
  ssize_t length = readlink("/proc/self/exe", self, sizeof self - 1);
  if (length > 0) self[length] = 0;
  if (length > 0 && program && dir && output && strcmp(self, program) == 0) {
    char held[4096], go[4096];
    snprintf(held, sizeof held, "%s/held", dir);
    snprintf(go, sizeof go, "%s/go", dir);
    int out = open(output, O_WRONLY | O_CREAT | O_TRUNC | O_APPEND, 0600);
    int marker = open(held, O_WRONLY | O_CREAT, 0600);
    if (out < 0 || marker < 0) _exit(126);
    dup2(out, 1);
    dup2(out, 2);
    close(out);
    close(marker);
    /* What the program starts, itself included, runs as it would without this. */
    unsetenv("REPLAY_HOLD_PROGRAM");
    unsetenv("REPLAY_HOLD_DIR");
    unsetenv("REPLAY_HOLD_OUTPUT");
    unsetenv("LD_PRELOAD");
    while (access(go, F_OK) != 0) usleep(10000);
  }
  return real_main(argc, argv, envp);
}

__attribute__((visibility("default"))) int __libc_start_main(MainFn main_fn, int argc, char **argv, void (*init)(void),
                                                             void (*fini)(void), void (*rtld_fini)(void), void *stack_end)
{
  StartFn start = (StartFn)dlsym(RTLD_NEXT, "__libc_start_main");
  real_main = main_fn;
  return start(HeldMain, argc, argv, init, fini, rtld_fini, stack_end);
}
