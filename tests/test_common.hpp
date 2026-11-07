#pragma once

#include <iostream>
#include <string>
#include <vector>
#include <functional>
#include <cassert>
#include <chrono>
#include "Ext/Capability.hpp"
#include "Ext/SqliteHostApi.hpp"
#include "Ext/TaskHost.hpp"

// A plugin's capabilities from the names its manifest would list (aliases work; unknown names
// are dropped, as ParseManifest does), and the other way round.
inline CapabilitySet CapsOf(const std::vector<std::string> &names)
{
  CapabilitySet caps;
  for (const std::string &name : names) {
    if (std::optional<Capability> cap = ParseCapability(name)) caps.Add(*cap);
  }
  return caps;
}

// Plugins may open SQLite databases: the user's "Allow" is given as soon as it is asked for.
// For tests that aren't about consent. The gate lives for the whole run.
inline void AllowSqlite()
{
  static ConsentGate gate;
  gate.ask = [](void *, const std::string &plugin, Capability cap) { gate.Answer(plugin, cap, true); };
  SqliteHostApi::consent = &gate;
}

// The same for tasks: `host` is told "Allow" as soon as the prompt would show.
inline void AllowTasks(TaskHost &host, ConsentGate &gate)
{
  gate.ask = [&host](void *, const std::string &plugin, Capability) { host.Answer(plugin, true); };
  host.consent = &gate;
}

inline std::vector<std::string> CapNames(CapabilitySet caps)
{
  std::vector<std::string> names;
  for (int i = 0; i < (int)Capability::COUNT; i++) {
    if (caps.Has((Capability)i)) names.push_back(CapabilityName((Capability)i));
  }
  return names;
}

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
