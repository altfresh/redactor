#pragma once
#include <string>
#include <vector>
#include <string_view>
#include <optional>
#include <unordered_map>
#include <functional>
#include <filesystem>
#include "WasmRunner.hpp"

struct PluginCommand
{
  std::string id;
  std::string title;
  std::string category = "Plugin";
  std::string shortcut = "";
  std::string script_entry = "";
};

struct PluginManifest
{
  std::string name;
  std::string version = "1.0.0";
  std::string description = "";
  std::string author = "";
  std::string main_script = "";
  std::vector<PluginCommand> commands;
};

struct Ext
{
  std::string name;
  std::string path;
  bool is_enabled = true;
  PluginManifest manifest;
  std::filesystem::file_time_type last_modified;
};

struct CommandRegistry;

struct ExtHost
{
  std::vector<Ext> extensions;
  std::unordered_map<std::string, std::function<bool()>> script_bindings;
  WasmRunner wasm_runner;

  void Destroy();
  void LoadDirectory(std::string_view path);
  void LoadDirectoryWithRegistry(std::string_view path, CommandRegistry *reg);
  void PollForChanges();
  bool ExecuteCommand(const std::string &command_id);
  void RegisterScriptFunction(const std::string &command_id, std::function<bool()> fn);
  static std::optional<PluginManifest> ParseManifest(const std::string &toml_content);
};
