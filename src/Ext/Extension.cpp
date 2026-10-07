#include "Extension.hpp"
#include "UmkaRunner.hpp"
#include "UmkaHostApi.hpp"
#include "Basics/FS.hpp"
#include "Doctor/Doctor.hpp"
#include "Redactor/CommandRegistry.hpp"
#include "TextEngine/Editor.hpp"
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
          // Manifests name the category in the title too ("Sort Lines: Sort
          // Selection", see docs/UMKA_PLUGIN_API.md); the command palette puts
          // the category before the title itself.
          std::string prefix = pc.category + ": ";
          if (!pc.category.empty() && pc.title.starts_with(prefix) && pc.title.size() > prefix.size()) {
            pc.title = pc.title.substr(prefix.size());
          }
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

    std::string script_path = "";
    std::filesystem::file_time_type script_mod_time{};
    
    if (reg) {
      for (const auto &cmd : manifest->commands) {
        std::string cid = cmd.id;
        reg->Register({
          .id = cmd.id,
          .title = cmd.title,
          .category = cmd.category,
          .default_shortcut = cmd.shortcut,
          .execute = [this, cid](CommandContext &ctx) {
            Editor *ed = this->get_active_editor ? this->get_active_editor(ctx.window) : nullptr;
            if (ed) {
              UmkaHostApi::SetActiveEditor(&ed->buffer,
                  [ed] { return ed->cursor_a; },
                  [ed] { return ed->cursor_b; },
                  [ed](std::vector<UmkaHostApi::BufferEdit> edits) {
                    std::vector<LspTextEdit> lsp_edits;
                    lsp_edits.reserve(edits.size());
                    for (auto &e : edits) {
                      lsp_edits.push_back({e.from.line, e.from.column, e.to.line, e.to.column, e.new_text});
                    }
                    ed->ApplyTextEdits(std::move(lsp_edits));
                  });
            } else {
              UmkaHostApi::SetActiveEditor(nullptr, {}, {}, {});
            }
            UmkaHostApi::SetActiveWindow(ctx.window, this->show_plugin_modal, this->close_plugin_modal, this->open_file_fn, this->new_buffer_fn);
            bool ok = this->ExecuteCommand(cid);
            UmkaHostApi::SetActiveWindow(nullptr, {}, {}, {}, {});
            UmkaHostApi::SetActiveEditor(nullptr, {}, {}, {});
            return ok;
          }
        });
      }
    }

    // Wire WASM plugins
    if (manifest->main_script.size() >= 5 &&
        manifest->main_script.substr(manifest->main_script.size() - 5) == ".wasm") {
      script_path = entry.path + "/" + manifest->main_script;
      if (auto mod = FS::GetFileModTime(script_path)) {
        script_mod_time = *mod;
      }
      if (wasm_runner.LoadPlugin(script_path, manifest->name)) {
        for (const auto &cmd : manifest->commands) {
          std::string pname = manifest->name;
          std::string entry_fn = cmd.script_entry.empty() ? cmd.id : cmd.script_entry;
          this->script_bindings[cmd.id] = [this, pname, entry_fn]() {
            return this->wasm_runner.CallFunction(pname, entry_fn);
          };
        }
      }
    }

    // Wire Umka scripts
    if (manifest->main_script.size() >= 3 &&
        manifest->main_script.substr(manifest->main_script.size() - 3) == ".um") {
      script_path = entry.path + "/" + manifest->main_script;
      if (auto mod = FS::GetFileModTime(script_path)) {
        script_mod_time = *mod;
      }
      auto script_content = FS::ReadRawFileString(script_path);
      if (script_content) {
        auto runner = std::make_shared<UmkaRunner>();
        if (runner->Init(manifest->main_script, *script_content) &&
            UmkaHostApi::RegisterCommandsModule(*runner) &&
            UmkaHostApi::RegisterEditorModule(*runner) &&
            UmkaHostApi::RegisterUiModule(*runner) &&
            runner->Compile()) {
          for (const auto &cmd : manifest->commands) {
            std::string entry_fn = cmd.script_entry.empty() ? cmd.id : cmd.script_entry;
            std::string pname = manifest->name;
            this->script_bindings[cmd.id] = [runner, entry_fn, pname]() {
              UmkaHostApi::SetActiveRunner(runner);
              bool ok = runner->CallEntry(entry_fn);
              UmkaHostApi::SetActiveRunner({});
              if (!ok) Doctor::LogError("Umka plugin '%s' entry '%s' failed: %s",
                  pname.c_str(), entry_fn.c_str(), runner->last_error.c_str());
              return ok;
            };
          }
        } else {
          Doctor::LogError("Failed to load Umka plugin '%s': %s",
              manifest->name.c_str(), runner->last_error.c_str());
        }
      }
    }

    Ext ext{
      .name = manifest->name,
      .path = entry.path,
      .is_enabled = true,
      .manifest = *manifest,
      .last_modified = script_mod_time
    };
    extensions.push_back(std::move(ext));
  }
}

void ExtHost::PollForChanges()
{
  for (auto &ext : extensions) {
    if (ext.manifest.main_script.empty()) continue;
    
    std::string script_path = ext.path + "/" + ext.manifest.main_script;
    auto current_mod = FS::GetFileModTime(script_path);
    if (!current_mod) continue;
    
    if (*current_mod > ext.last_modified) {
      ext.last_modified = *current_mod;
      Doctor::LogInfo("Live reload: detected change in %s", script_path.c_str());
      
      if (ext.manifest.main_script.size() >= 5 &&
          ext.manifest.main_script.substr(ext.manifest.main_script.size() - 5) == ".wasm") {
        if (!wasm_runner.ReloadPlugin(script_path, ext.manifest.name)) {
          Doctor::LogError("Failed to reload WASM plugin: %s", ext.manifest.name.c_str());
        }
      }
      
      if (ext.manifest.main_script.size() >= 3 &&
          ext.manifest.main_script.substr(ext.manifest.main_script.size() - 3) == ".um") {
        auto script_content = FS::ReadRawFileString(script_path);
        if (script_content) {
          auto runner = std::make_shared<UmkaRunner>();
          if (runner->Init(ext.manifest.main_script, *script_content) &&
              UmkaHostApi::RegisterCommandsModule(*runner) &&
              UmkaHostApi::RegisterEditorModule(*runner) &&
              UmkaHostApi::RegisterUiModule(*runner) &&
              runner->Compile()) {
            for (const auto &cmd : ext.manifest.commands) {
              std::string entry_fn = cmd.script_entry.empty() ? cmd.id : cmd.script_entry;
              std::string pname = ext.manifest.name;
              this->script_bindings[cmd.id] = [runner, entry_fn, pname]() {
                UmkaHostApi::SetActiveRunner(runner);
                bool ok = runner->CallEntry(entry_fn);
                UmkaHostApi::SetActiveRunner({});
                if (!ok) Doctor::LogError("Umka plugin '%s' entry '%s' failed: %s",
                    pname.c_str(), entry_fn.c_str(), runner->last_error.c_str());
                return ok;
              };
            }
          } else {
             Doctor::LogError("Failed to reload Umka plugin '%s': %s",
                 ext.manifest.name.c_str(), runner->last_error.c_str());
          }
        }
      }
    }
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
  wasm_runner.Destroy();
  extensions.clear();
  script_bindings.clear();
}

void ExtHost::DispatchPluginModalResult(RedactorWindow *window, std::weak_ptr<UmkaRunner> runner,
    const std::string &on_result_fn, const std::string &id, const std::string &value)
{
  auto r = runner.lock();
  if (!r) {
    Doctor::LogWarning("Plugin modal result '%s' dropped: plugin no longer loaded", on_result_fn.c_str());
    return;
  }

  Editor *ed = this->get_active_editor ? this->get_active_editor(window) : nullptr;
  if (ed) {
    UmkaHostApi::SetActiveEditor(&ed->buffer,
        [ed] { return ed->cursor_a; },
        [ed] { return ed->cursor_b; },
        [ed](std::vector<UmkaHostApi::BufferEdit> edits) {
          std::vector<LspTextEdit> lsp_edits;
          lsp_edits.reserve(edits.size());
          for (auto &e : edits) {
            lsp_edits.push_back({e.from.line, e.from.column, e.to.line, e.to.column, e.new_text});
          }
          ed->ApplyTextEdits(std::move(lsp_edits));
        });
  } else {
    UmkaHostApi::SetActiveEditor(nullptr, {}, {}, {});
  }
  UmkaHostApi::SetActiveWindow(window, this->show_plugin_modal, this->close_plugin_modal, this->open_file_fn, this->new_buffer_fn);
  UmkaHostApi::SetActiveRunner(runner);

  if (!r->CallEntryWithStrArgs(on_result_fn, {id, value})) {
    Doctor::LogError("Plugin modal result handler '%s' failed: %s", on_result_fn.c_str(), r->last_error.c_str());
  }

  UmkaHostApi::SetActiveRunner({});
  UmkaHostApi::SetActiveWindow(nullptr, {}, {}, {}, {});
  UmkaHostApi::SetActiveEditor(nullptr, {}, {}, {});
}