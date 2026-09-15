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
struct RedactorWindow;
struct Editor;

struct ExtHost
{
  std::vector<Ext> extensions;
  std::unordered_map<std::string, std::function<bool()>> script_bindings;
  WasmRunner wasm_runner;

  // Resolves the active editor for a command invocation, so plugin
  // commands' editor.* host API calls (see UmkaHostApi) see the right
  // buffer. Set by RedactorApp at startup — left null in contexts (e.g.
  // unit tests) that never construct a real RedactorWindow, in which
  // case editor.* calls just see no active buffer. Not called directly
  // from Extension.cpp so this file — which unit_tests does link —
  // doesn't need RedactorWindow's full (SDL-heavy, test-target-excluded)
  // definition.
  std::function<Editor*(RedactorWindow*)> get_active_editor;

  void Destroy();
  void LoadDirectory(std::string_view path);
  void LoadDirectoryWithRegistry(std::string_view path, CommandRegistry *reg);
  void PollForChanges();
  bool ExecuteCommand(const std::string &command_id);
  void RegisterScriptFunction(const std::string &command_id, std::function<bool()> fn);
  static std::optional<PluginManifest> ParseManifest(const std::string &toml_content);
};
