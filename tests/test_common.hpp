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

#ifdef __linux__
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <unistd.h>

// How many children of this process named `comm` have exited but haven't been
// reaped (zombies), from /proc/<pid>/stat: "pid (comm) state ppid ...".
inline int TestZombieChildren(const std::string &comm)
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
    if (state == 'Z' && ppid == getpid() && line.substr(open + 1, close - open - 1) == comm) count++;
  }
  return count;
}
#endif
