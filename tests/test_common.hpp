#pragma once

#include <iostream>
#include <string>
#include <vector>
#include <functional>
#include <cassert>
#include <chrono>

struct TestCase
{
  std::string name;
  std::function<void()> func;
};

class TestRegistry
{
public:
  static TestRegistry &Instance()
  {
    static TestRegistry instance;
    return instance;
  }

  void Register(const std::string &name, std::function<void()> func)
  {
    tests.push_back({name, std::move(func)});
  }

  const std::vector<TestCase> &GetTests() const
  {
    return tests;
  }

private:
  std::vector<TestCase> tests;
};

struct TestRegistrar
{
  TestRegistrar(const std::string &name, std::function<void()> func)
  {
    TestRegistry::Instance().Register(name, std::move(func));
  }
};

#define REGISTER_TEST(func_name) \
  static TestRegistrar _registrar_##func_name(#func_name, func_name)

// Thrown by TestSkip. Not a std::exception, so a test's own
// `catch (const std::exception &)` doesn't swallow it.
struct TestSkipped
{
  std::string reason;
};

// Ends the current test as skipped (counted as such, not as a pass), e.g.
// when an optional tool like clangd isn't installed.
[[noreturn]] inline void TestSkip(const std::string &reason)
{
  throw TestSkipped{reason};
}

#include <filesystem>

// A fresh, empty directory `name` under the temp directory. The runner gives
// every test its own TMPDIR, so the name only has to be unique within a test.
inline std::filesystem::path TestTempDir(const std::string &name)
{
  std::filesystem::path dir = std::filesystem::temp_directory_path() / name;
  std::filesystem::remove_all(dir);
  std::filesystem::create_directories(dir);
  return dir;
}

#ifdef __linux__
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <unistd.h>

// How many children of this process named `comm` there are, from
// /proc/<pid>/stat: "pid (comm) state ppid ...". `zombies_only` counts just
// those that exited but haven't been reaped.
inline int TestChildren(const std::string &comm, bool zombies_only = false)
{
  int count = 0;
  std::error_code ec;
  for (const auto &entry : std::filesystem::directory_iterator("/proc", ec)) {
    std::ifstream stat(entry.path() / "stat");
    std::string line;
    if (!std::getline(stat, line)) continue;
    size_t open = line.find('(');
    size_t close = line.rfind(')');
    if (open == std::string::npos || close == std::string::npos || close + 2 >= line.size()) continue;
    char state = 0;
    int ppid = 0;
    if (std::sscanf(line.c_str() + close + 2, "%c %d", &state, &ppid) != 2) continue;
    if ((state == 'Z' || !zombies_only) && ppid == getpid() && line.substr(open + 1, close - open - 1) == comm) count++;
  }
  return count;
}

inline int TestZombieChildren(const std::string &comm)
{
  return TestChildren(comm, true);
}
#endif
