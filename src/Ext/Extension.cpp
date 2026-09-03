#include "Extension.hpp"
#include "Basics/FS.hpp"
#include "Doctor/Doctor.hpp"
#include "Redactor/CommandRegistry.hpp"
#include "toml.h"
#include <cstring>

std::optional<PluginManifest> ExtHost::ParseManifest(const std::string &toml_content)
{
  char error_buf[256];
  toml_table_t *toml = toml_parse((char*)toml_content.c_str(), error_buf, sizeof(error_buf));
  if (!toml) return std::nullopt;

  toml_table_t *ext_tab = toml_table_table(toml, "extension");
  if (!ext_tab) ext_tab = toml_table_table(toml, "plugin");
  if (!ext_tab) {
    toml_free(toml);
    return std::nullopt;
  }

  toml_value_t name = toml_table_string(ext_tab, "name");
  if (!name.ok) {
    toml_free(toml);
    return std::nullopt;
  }

  PluginManifest manifest;
  manifest.name = name.u.s;
  free(name.u.s);

  toml_value_t ver = toml_table_string(ext_tab, "version");
  if (ver.ok) { manifest.version = ver.u.s; free(ver.u.s); }

  toml_value_t desc = toml_table_string(ext_tab, "description");
  if (desc.ok) { manifest.description = desc.u.s; free(desc.u.s); }

  toml_value_t author = toml_table_string(ext_tab, "author");
  if (author.ok) { manifest.author = author.u.s; free(author.u.s); }

  toml_value_t main_s = toml_table_string(ext_tab, "main");
  if (main_s.ok) { manifest.main_script = main_s.u.s; free(main_s.u.s); }

  // Parse [[commands]]
  toml_array_t *cmds = toml_table_array(toml, "commands");
  if (cmds) {
    int count = toml_array_len(cmds);
    for (int i = 0; i < count; i++) {
      toml_table_t *c_tab = toml_array_table(cmds, i);
      if (c_tab) {
        toml_value_t c_id = toml_table_string(c_tab, "id");
        toml_value_t c_title = toml_table_string(c_tab, "title");
        toml_value_t c_cat = toml_table_string(c_tab, "category");
        toml_value_t c_sc = toml_table_string(c_tab, "shortcut");
        toml_value_t c_entry = toml_table_string(c_tab, "entry");

        if (c_id.ok && c_title.ok) {
          PluginCommand pc;
          pc.id = c_id.u.s;
          pc.title = c_title.u.s;
          if (c_cat.ok) pc.category = c_cat.u.s;
          if (c_sc.ok) pc.shortcut = c_sc.u.s;
          if (c_entry.ok) pc.script_entry = c_entry.u.s;
          manifest.commands.push_back(std::move(pc));
        }
        if (c_id.ok) free(c_id.u.s);
        if (c_title.ok) free(c_title.u.s);
        if (c_cat.ok) free(c_cat.u.s);
        if (c_sc.ok) free(c_sc.u.s);
        if (c_entry.ok) free(c_entry.u.s);
      }
    }
  }

  toml_free(toml);
  return manifest;
}

void ExtHost::LoadDirectory(std::string_view path)
{
  LoadDirectoryWithRegistry(path, nullptr);
}

void ExtHost::LoadDirectoryWithRegistry(std::string_view path, CommandRegistry *reg)
{
  Doctor::LogInfo("Loading extensions from: %.*s", (int)path.size(), path.data());

  if (!FS::IsDir(path)) {
    Doctor::LogWarning("Not a directory: %.*s", (int)path.size(), path.data());
    return;
  }

  std::vector<FS::Entry> entries = FS::ListDir(path);
  if (entries.empty()) {
    Doctor::LogInfo("The extensions directory (%.*s) is empty.", (int)path.size(), path.data());
    return;
  }

  for (auto &entry : entries) {
    if (!entry.is_dir) continue;

    std::string toml_path = entry.path + "/extension.toml";
    auto toml_file = FS::ReadRawFileString(toml_path);
    if (!toml_file.has_value()) {
      toml_path = entry.path + "/plugin.toml";
      toml_file = FS::ReadRawFileString(toml_path);
    }
    if (!toml_file.has_value()) continue;

    auto manifest = ParseManifest(*toml_file);
    if (!manifest.has_value()) {
      Doctor::LogError("Failed to parse manifest in %s", entry.path.c_str());
      continue;
    }

    Ext ext{
      .name = manifest->name,
      .path = entry.path,
      .is_enabled = true,
      .manifest = *manifest
    };

    if (reg) {
      for (const auto &cmd : manifest->commands) {
        std::string cid = cmd.id;
        reg->Register({
          .id = cmd.id,
          .title = cmd.title,
          .category = cmd.category,
          .default_shortcut = cmd.shortcut,
          .execute = [this, cid](CommandContext &) {
            return this->ExecuteCommand(cid);
          }
        });
      }
    }

    extensions.push_back(std::move(ext));
  }
}

bool ExtHost::ExecuteCommand(const std::string &command_id)
{
  auto it = script_bindings.find(command_id);
  if (it != script_bindings.end() && it->second) {
    return it->second();
  }
  Doctor::LogInfo("Executed plugin command: %s", command_id.c_str());
  return true;
}

void ExtHost::RegisterScriptFunction(const std::string &command_id, std::function<bool()> fn)
{
  script_bindings[command_id] = std::move(fn);
}

void ExtHost::Destroy()
{
  extensions.clear();
  script_bindings.clear();
}