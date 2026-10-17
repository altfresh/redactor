#pragma once

// Shell helpers for tests that set up real git repositories.

#include "test_common.hpp"

#include <cstdlib>
#include <filesystem>
#include <string>

// Runs `cmd` through the shell with its output discarded; returns its status.
inline int TestRun(const std::string &cmd)
{
#ifdef _WIN32
  const char *discard_output = " >nul 2>&1";
#else
  const char *discard_output = " >/dev/null 2>&1";
#endif
  return std::system((cmd + discard_output).c_str());
}

// `git <args>` in `repo`; returns git's exit status.
inline int TestGitStatus(const std::filesystem::path &repo, const std::string &args)
{
  return TestRun("git -C \"" + repo.string() + "\" " + args);
}

// `git <args>` in `repo`, which must succeed.
inline void TestGit(const std::filesystem::path &repo, const std::string &args)
{
  int rc = TestGitStatus(repo, args);
  assert(rc == 0);
}

// A fresh repository on branch main at TestTempDir(name), with a committer
// identity and signing off, so commits work whatever the machine's git
// config says.
inline std::filesystem::path TestGitInit(const std::string &name)
{
  std::filesystem::path repo = TestTempDir(name);
  TestGit(repo, "init -q -b main");
  TestGit(repo, "config user.email test@example.com");
  TestGit(repo, "config user.name Test");
  TestGit(repo, "config commit.gpgsign false");
  return repo;
}
