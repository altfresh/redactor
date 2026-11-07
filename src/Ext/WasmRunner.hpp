#pragma once
#include "Capability.hpp"
#include "wasm3.h"
#include <string>
#include <vector>
#include "Basics/Box.hpp"
#include "Basics/Owned.hpp"
struct WasmPlugin {
  // The environment is declared first so the runtime, which uses it, is freed before it.
  Owned<IM3Environment, m3_FreeEnvironment> env;
  Owned<IM3Runtime, m3_FreeRuntime> runtime;
  IM3Module module = nullptr;
  std::string name;
  // What its manifest declared; the editor and ui imports refuse a call without it.
  CapabilitySet capabilities;
};

struct WasmRunner {
  std::vector<Box<WasmPlugin>> plugins;
  bool LoadPlugin(const std::string &wasm_path, const std::string &name, CapabilitySet capabilities);
  bool ReloadPlugin(const std::string &wasm_path, const std::string &name, CapabilitySet capabilities);
  bool CallFunction(const std::string &plugin_name, const std::string &func_name);
  // Whether the plugin exports `func_name`.
  bool HasFunction(const std::string &plugin_name, const std::string &func_name);
  // Calls an export that takes one (pointer, length) pair per string in `args`.
  // Each string is copied into the plugin's memory with its `redactor_alloc` export.
  bool CallWithStrings(const std::string &plugin_name, const std::string &func_name,
                       const std::vector<std::string> &args);
  void Destroy();
};
