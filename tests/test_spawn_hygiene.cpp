// What processes the editor starts must not inherit: its open files and
// sockets (the server's listening socket among them). Each test leaves a file
// open at fd 250 without close-on-exec, as ixwebsocket leaves its sockets,
// and checks that the child doesn't have it.
#include "test_common.hpp"
#if !defined(_WIN32) && !defined(__EMSCRIPTEN__)
#include "Basics/SpawnHygiene.hpp"
#include "Services/GitService.hpp"
#include <cassert>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <set>
#include <sstream>
#include <string>
#include <sys/wait.h>

extern char **environ;

static const int kLeakFd = 250;

// A file left open at kLeakFd, as a socket without close-on-exec would be.
struct LeakedFd
{
  int fd = -1;
  LeakedFd()
  {
    int tmp = open("/dev/null", O_RDONLY);  // no O_CLOEXEC on purpose
    assert(tmp >= 0);
    fd = fcntl(tmp, F_DUPFD, kLeakFd);
    close(tmp);
    assert(fd == kLeakFd);
    assert((fcntl(fd, F_GETFD) & FD_CLOEXEC) == 0);
  }
  ~LeakedFd() { close(fd); }
};

static std::set<int> ParseFds(const std::string &listing)
{
  std::set<int> fds;
  std::istringstream in(listing);
  std::string word;
  while (in >> word) {
    if (!word.empty() && word.find_first_not_of("0123456789") == std::string::npos) fds.insert(std::stoi(word));
  }
  return fds;
}

// The fds of a `sh` started with posix_spawn, with or without the helper.
static std::set<int> ChildFds(bool close_inherited)
{
  int pipe_fds[2];
  assert(pipe2(pipe_fds, O_CLOEXEC) == 0);
  posix_spawn_file_actions_t fa;
  posix_spawn_file_actions_init(&fa);
  posix_spawn_file_actions_adddup2(&fa, pipe_fds[1], STDOUT_FILENO);
  if (close_inherited) assert(AddCloseInheritedFds(&fa));
  const char *argv[] = {"sh", "-c", "ls /proc/$$/fd", nullptr};
  pid_t pid;
  assert(posix_spawnp(&pid, "sh", &fa, nullptr, (char *const *)argv, environ) == 0);
  posix_spawn_file_actions_destroy(&fa);
  close(pipe_fds[1]);
  std::string out;
  char buf[512];
  ssize_t n;
  while ((n = read(pipe_fds[0], buf, sizeof(buf))) > 0) out.append(buf, (size_t)n);
  close(pipe_fds[0]);
  int status;
  waitpid(pid, &status, 0);
  return ParseFds(out);
}

void test_spawn_closes_inherited_fds()
{
  LeakedFd leak;
  // Without the helper the child has it: the test can see a leak.
  assert(ChildFds(false).count(kLeakFd) == 1);
  // With it, only stdin, stdout and stderr are left.
  std::set<int> fds = ChildFds(true);
  assert(fds == (std::set<int>{0, 1, 2}));
}
REGISTER_TEST(test_spawn_closes_inherited_fds);

// A repository's hook runs inside git, which the editor starts: it gets none
// of the editor's fds.
void test_git_hook_gets_no_editor_fds()
{
  namespace fs = std::filesystem;
  fs::path repo = fs::temp_directory_path() / "redactor_spawn_hygiene_repo";
  fs::path report = fs::temp_directory_path() / "redactor_spawn_hygiene_report";
  fs::remove_all(repo);
  fs::remove(report);
  fs::create_directories(repo);
  std::string q = "'" + repo.string() + "'";
  assert(std::system(("git -C " + q + " init -q && git -C " + q + " config user.email t@t && git -C " + q +
                      " config user.name t && git -C " + q + " config commit.gpgsign false").c_str()) == 0);
  std::ofstream(repo / "a.txt") << "a\n";
  fs::path hook = repo / ".git" / "hooks" / "pre-commit";
  std::ofstream(hook) << "#!/bin/sh\nls /proc/$$/fd > '" << report.string() << "'\n";
  fs::permissions(hook, fs::perms::owner_all);
  assert(std::system(("git -C " + q + " add a.txt").c_str()) == 0);

  {
    LeakedFd leak;
    assert(GitService::Local::Commit(repo.string(), "first"));
  }
  std::ifstream in(report);
  std::string listing((std::istreambuf_iterator<char>(in)), {});
  std::set<int> fds = ParseFds(listing);
  assert(!fds.empty());
  assert(fds.count(kLeakFd) == 0);

  fs::remove_all(repo);
  fs::remove(report);
}
REGISTER_TEST(test_git_hook_gets_no_editor_fds);
#endif
