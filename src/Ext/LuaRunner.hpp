#pragma once
#include <string>
#include <vector>
#include "Basics/RefCnt.hpp"

struct lua_State;

// Thin RAII wrapper around the embedded Lua 5.4 interpreter (vendored/lua).
//
// Usage:
//   LuaRunner runner;
//   runner.Init("sort-lines");
//   runner.RegisterHostModules();
//   runner.LoadScript("main.lua", script_source);
//   runner.CallEntry("sortSelection");
struct LuaRunner {
  lua_State *L = nullptr;
  std::string plugin_name;
  std::string last_error;

  LuaRunner() = default;
  ~LuaRunner();
  LuaRunner(const LuaRunner &) = delete;
  LuaRunner &operator=(const LuaRunner &) = delete;

  bool Init(const std::string &name);
  bool LoadScript(const std::string &file_name, const std::string &source);
  bool CallEntry(const std::string &fn_name);
  bool CallEntryWithStrArgs(const std::string &fn_name, const std::vector<std::string> &args);
  bool IsAlive() const { return L != nullptr; }

  bool RegisterHostModules();
};
