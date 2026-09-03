#pragma once
#include <string>
#include <vector>
#include <string_view>
#include <optional>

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
};

struct CommandRegistry;

struct ExtHost
{
  std::vector<Ext> extensions;

  void Destroy();
  void LoadDirectory(std::string_view path);
  void LoadDirectoryWithRegistry(std::string_view path, CommandRegistry *reg);
  static std::optional<PluginManifest> ParseManifest(const std::string &toml_content);
};
