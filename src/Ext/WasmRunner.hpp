#pragma once
#include "wasm3.h"
#include <string>
#include <vector>
#include "Basics/Box.hpp"
struct WasmPlugin {
  IM3Environment env = nullptr;
  IM3Runtime runtime = nullptr;
  IM3Module module = nullptr;
  std::string name;
  ~WasmPlugin();
};

struct WasmRunner {
  std::vector<Box<WasmPlugin>> plugins;
  bool LoadPlugin(const std::string &wasm_path, const std::string &name);
  bool ReloadPlugin(const std::string &wasm_path, const std::string &name);
  bool CallFunction(const std::string &plugin_name, const std::string &func_name);
  void Destroy();
};
