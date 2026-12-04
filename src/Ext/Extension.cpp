#include "Extension.hpp"
#include "UmkaRunner.hpp"
#include "UmkaHostApi.hpp"
#include "LuaRunner.hpp"
#include "LuaHostApi.hpp"
#include "Basics/FS.hpp"
#include "Basics/Text.hpp"
#include "Doctor/Doctor.hpp"
#include "Services/CommandRegistry.hpp"
#include "TextEngine/Editor.hpp"
#include "Basics/TomlValue.hpp"
#include "Treesitter.hpp"
#include <cstring>
#include <filesystem>

static void RegisterWasmPanelStates(ExtHost &host, const PluginManifest &manifest);

std::optional<PluginManifest> ExtHost::ParseManifest(const std::string &toml_content)
{
  char error_buf[256];
  TomlDoc doc(toml_parse((char*)toml_content.c_str(), error_buf, sizeof(error_buf)));
  toml_table_t *toml = doc.table;
  if (!toml) return std::nullopt;

  toml_table_t *ext_tab = toml_table_table(toml, "extension");
  if (!ext_tab) ext_tab = toml_table_table(toml, "plugin");
  if (!ext_tab) return std::nullopt;

  std::optional<std::string> name = TomlString(ext_tab, "name");
  if (!name) return std::nullopt;

  PluginManifest manifest;
  manifest.name = *name;
  manifest.version = TomlString(ext_tab, "version").value_or(manifest.version);
  manifest.description = TomlString(ext_tab, "description").value_or(manifest.description);
  manifest.author = TomlString(ext_tab, "author").value_or(manifest.author);
  manifest.main_script = TomlString(ext_tab, "main").value_or(manifest.main_script);
  manifest.enabled = TomlBool(ext_tab, "enabled").value_or(manifest.enabled);

  if (toml_array_t *perms = toml_table_array(ext_tab, "permissions")) {
    int count = toml_array_len(perms);
    for (int i = 0; i < count; i++) {
      std::optional<std::string> perm = TomlString(perms, i);
      if (!perm) continue;
      if (std::optional<Capability> cap = ParseCapability(*perm)) manifest.capabilities.Add(*cap);
      else Doctor::LogWarning("plugin '%s': unknown permission '%s' ignored", manifest.name.c_str(), perm->c_str());
    }
  }

  // Parse [[commands]]
  toml_array_t *cmds = toml_table_array(toml, "commands");
  if (cmds) {
    int count = toml_array_len(cmds);
    for (int i = 0; i < count; i++) {
      toml_table_t *c_tab = toml_array_table(cmds, i);
      if (c_tab) {
        std::optional<std::string> c_id = TomlString(c_tab, "id");
        std::optional<std::string> c_title = TomlString(c_tab, "title");

        if (c_id && c_title) {
          PluginCommand pc;
          pc.id = *c_id;
          pc.title = *c_title;
          pc.category = TomlString(c_tab, "category").value_or(pc.category);
          // Manifests name the category in the title too ("Sort Lines: Sort
          // Selection", see docs/UMKA_PLUGIN_API.md); the command palette puts
          // the category before the title itself.
          std::string prefix = pc.category + ": ";
          if (!pc.category.empty() && pc.title.starts_with(prefix) && pc.title.size() > prefix.size()) {
            pc.title = pc.title.substr(prefix.size());
          }
          pc.shortcut = TomlString(c_tab, "shortcut").value_or(pc.shortcut);
          pc.script_entry = TomlString(c_tab, "entry").value_or(pc.script_entry);
          manifest.commands.push_back(std::move(pc));
        }
      }
    }
  }

  // Parse [[panels]]
  toml_array_t *panels = toml_table_array(toml, "panels");
  if (panels) {
    int count = toml_array_len(panels);
    for (int i = 0; i < count; i++) {
      toml_table_t *p_tab = toml_array_table(panels, i);
      if (!p_tab) continue;
      std::optional<std::string> p_id = TomlString(p_tab, "id");
      std::optional<std::string> p_title = TomlString(p_tab, "title");
      std::optional<std::string> p_render = TomlString(p_tab, "render");
      if (p_id && p_title && p_render) {
        manifest.panels.push_back(PluginPanel{*p_id, *p_title, *p_render, TomlString(p_tab, "icon").value_or("")});
      }
    }
  }

  // Parse [[configuration]] and [[settings]]
  for (const char *section : {"configuration", "settings"}) {
    toml_array_t *configs = toml_table_array(toml, section);
    if (!configs) continue;
    int count = toml_array_len(configs);
    for (int i = 0; i < count; i++) {
      toml_table_t *cfg_tab = toml_array_table(configs, i);
      if (!cfg_tab) continue;
      std::optional<std::string> cfg_name = TomlString(cfg_tab, "name");
      if (!cfg_name) cfg_name = TomlString(cfg_tab, "id");
      if (!cfg_name) cfg_name = TomlString(cfg_tab, "key");
      if (!cfg_name) continue;

      PluginConfigItem item;
      item.name = *cfg_name;
      item.title = TomlString(cfg_tab, "title").value_or(item.name);
      item.type = TomlString(cfg_tab, "type").value_or("string");
      item.description = TomlString(cfg_tab, "description").value_or("");

      if (auto s = TomlString(cfg_tab, "default")) {
        item.default_value = *s;
      } else {
        toml_value_t b = toml_table_bool(cfg_tab, "default");
        if (b.ok) {
          item.default_value = b.u.b ? "true" : "false";
        } else {
          toml_value_t iv = toml_table_int(cfg_tab, "default");
          if (iv.ok) {
            item.default_value = std::to_string(iv.u.i);
          } else {
            toml_value_t dv = toml_table_double(cfg_tab, "default");
            if (dv.ok) {
              item.default_value = std::to_string(dv.u.d);
            }
          }
        }
      }
      manifest.configuration.push_back(std::move(item));
    }
  }

  return manifest;
}

static std::string DetectEditorLanguage(Editor *ed)
{
  if (!ed || ed->file_target.filename.empty()) return "";
  std::string ext = std::filesystem::path(ed->file_target.filename).extension().string();
  if (ext.empty()) return "";
  for (const auto &info : TreeSitter::Languages()) {
    for (std::string_view e : info.extensions) {
      if (ext == e) return std::string(info.name);
    }
  }
  if (ext == ".lua") return "lua";
  if (ext == ".um") return "umka";
  if (ext.size() > 1 && ext[0] == '.') return ext.substr(1);
  return ext;
}

static void WireActiveEditor(Editor *ed)
{
  if (!ed) {
    ScriptHost::SetActiveEditor(nullptr, {}, {}, {});
    return;
  }
  ScriptHost::SetActiveEditor(&ed->buffer,
      [ed] { return ed->cursor_a; },
      [ed] { return ed->cursor_b; },
      [ed](std::vector<ScriptHost::BufferEdit> edits) {
        std::vector<LspTextEdit> lsp_edits;
        lsp_edits.reserve(edits.size());
        for (auto &e : edits) {
          lsp_edits.push_back({e.from.line, e.from.column, e.to.line, e.to.column, e.new_text});
        }
        ed->ApplyTextEdits(std::move(lsp_edits));
      },
      [ed] { return ed->file_target.filename; },
      [ed] { return DetectEditorLanguage(ed); },
      [ed] { return ed->is_dirty; },
      [ed] { return ed->Save(); },
      [ed](BufferCurs a, BufferCurs b) {
        ed->cursor_b = a;
        ed->cursor_a = b;
      });
}

static void WireActiveWindow(ExtHost &host, RedactorWindow *w)
{
  ScriptHost::SetActiveWindow(w,
      host.show_plugin_modal,
      host.close_plugin_modal,
      host.open_file_fn,
      host.new_buffer_fn,
      host.get_zoom_fn,
      host.set_zoom_fn,
      host.get_project_root_fn,
      host.get_open_files_fn,
      host.find_files_fn,
      host.get_window_width_fn,
      host.get_window_height_fn,
      host.is_window_focused_fn,
      host.show_plugin_quick_pick,
      host.show_wasm_plugin_modal);
  LuaHostApi::SetShowModalFn(host.show_lua_plugin_modal);
  LuaHostApi::SetShowQuickPickFn(host.show_lua_plugin_quick_pick);
}

ExtHost::CallScope::CallScope(ExtHost &host, RedactorWindow *window)
  : umka(ScriptHost::SwapCallState({})), lua(LuaHostApi::SwapCallState({}))
{
  ScriptHost::SetGithubHost(&host.github);
  ScriptHost::SetGitHost(&host.git);
  ScriptHost::SetTaskHost(&host.tasks);
  ScriptHost::SetOpenTableFn(host.open_table_fn);
  ScriptHost::SetPanelTextAccessors(
    [&host](const std::string &panel, const std::string &id) { return host.GetPanelInputText(panel, id); },
    [&host](const std::string &panel, const std::string &id, const std::string &text) {
      host.SetPanelInputText(panel, id, text);
      return true;
    });
  if (!window) return;
  WireActiveEditor(host.get_active_editor ? host.get_active_editor(window) : nullptr);
  WireActiveWindow(host, window);
}

ExtHost::CallScope::~CallScope()
{
  ScriptHost::SwapCallState(std::move(this->umka));
  LuaHostApi::SwapCallState(std::move(this->lua));
}

// ---- Plugin runtimes ----
//
// Every plugin comes up through ExtHost::ActivatePlugin, at load and at each reload. What
// differs between the languages a main script can be in is only its row in this table.

namespace {

// Calls one entry function of a started script. False (logged) when the call fails.
using EntryCaller = std::function<bool(const std::string &entry_fn)>;

struct PluginRuntime
{
  // In messages: "Failed to load <label> plugin 'x'".
  std::string_view label;
  // The main script's extension, with the dot. It picks the runtime.
  std::string_view extension;
  // Starts the script at `script_path` and makes it the plugin's live version: its runner
  // and panels are registered with `host`. Returns how to call the script's entry
  // functions, or an empty caller (with `error` set if the runtime didn't log why) when it
  // didn't come up. A version that was running before is then left running.
  EntryCaller (*start)(ExtHost &host, const PluginManifest &manifest, const std::string &script_path,
      bool reload, std::string &error);
};

EntryCaller StartWasm(ExtHost &host, const PluginManifest &manifest, const std::string &script_path,
    bool reload, std::string &)
{
  // WasmRunner logs why a module didn't load.
  bool ok = reload ? host.wasm_runner.ReloadPlugin(script_path, manifest.name, manifest.capabilities)
                   : host.wasm_runner.LoadPlugin(script_path, manifest.name, manifest.capabilities);
  if (!ok) return {};
  RegisterWasmPanelStates(host, manifest);
  // Found by plugin name at each call, so a reloaded module is the one called.
  ExtHost *h = &host;
  std::string pname = manifest.name;
  return [h, pname](const std::string &entry_fn) {
    return h->wasm_runner.CallFunction(pname, entry_fn);
  };
}

EntryCaller StartUmka(ExtHost &host, const PluginManifest &manifest, const std::string &script_path,
    bool, std::string &error)
{
  std::optional<std::string> source = FS::ReadRawFileString(script_path);
  if (!source) {
    error = "can't read " + script_path;
    return {};
  }
  auto runner = RefCnt<UmkaRunner>::Make();
  runner->plugin_name = manifest.name;
  runner->capabilities = manifest.capabilities;
  if (!runner->Init(manifest.main_script, *source) ||
      !UmkaHostApi::RegisterAllHostModules(*runner) ||
      !runner->Compile()) {
    error = runner->last_error;
    return {};
  }
  host.RegisterPanels(manifest, runner);
  ScriptHost::RegisterUmkaRunner(manifest.name, runner);
  std::string pname = manifest.name;
  return [runner, pname](const std::string &entry_fn) {
    ScriptHost::SetActiveRunner(runner);
    bool ok = runner->CallEntry(entry_fn);
    ScriptHost::SetActiveRunner({});
    if (!ok) Doctor::LogError("Umka plugin '%s' entry '%s' failed: %s",
        pname.c_str(), entry_fn.c_str(), runner->last_error.c_str());
    return ok;
  };
}

EntryCaller StartLua(ExtHost &host, const PluginManifest &manifest, const std::string &script_path,
    bool, std::string &error)
{
  std::optional<std::string> source = FS::ReadRawFileString(script_path);
  if (!source) {
    error = "can't read " + script_path;
    return {};
  }
  auto runner = RefCnt<LuaRunner>::Make();
  runner->self_ref = runner;
  runner->plugin_name = manifest.name;
  runner->capabilities = manifest.capabilities;
  if (!runner->Init(manifest.name) ||
      !runner->RegisterHostModules() ||
      !runner->LoadScript(manifest.main_script, *source)) {
    error = runner->last_error;
    return {};
  }
  host.RegisterPanels(manifest, runner);
  ScriptHost::RegisterLuaRunner(manifest.name, runner);
  std::string pname = manifest.name;
  return [runner, pname](const std::string &entry_fn) {
    LuaHostApi::SetActiveRunner(runner);
    bool ok = runner->CallEntry(entry_fn);
    LuaHostApi::SetActiveRunner({});
    if (!ok) Doctor::LogError("Lua plugin '%s' entry '%s' failed: %s",
        pname.c_str(), entry_fn.c_str(), runner->last_error.c_str());
    return ok;
  };
}

EntryCaller StartJs(ExtHost &host, const PluginManifest &manifest, const std::string &script_path,
    bool, std::string &error)
{
  std::optional<std::string> source = FS::ReadRawFileString(script_path);
  if (!source) {
    error = "can't read " + script_path;
    return {};
  }
#if !REDACTOR_QUICKJS
  (void)host;
  (void)manifest;
  error = "JavaScript plugins aren't available in this build (built without QuickJS)";
  return {};
#else
  auto runner = RefCnt<QuickJsRunner>::Make();
  runner->plugin_name = manifest.name;
  runner->capabilities = manifest.capabilities;
  // The redactor.* host API goes in before the script runs, so its top level can use it.
  if (!runner->Init(manifest.name) || !runner->RegisterHostModules() ||
      !runner->LoadScript(manifest.main_script, *source)) {
    error = runner->last_error;
    return {};
  }
  // JavaScript plugins have no panels yet.
  host.js_runners[manifest.name] = runner;
  std::string pname = manifest.name;
  return [runner, pname](const std::string &entry_fn) {
    bool ok = runner->CallEntry(entry_fn);
    if (!ok) Doctor::LogError("JavaScript plugin '%s' entry '%s' failed: %s",
        pname.c_str(), entry_fn.c_str(), runner->last_error.c_str());
    return ok;
  };
#endif
}

const PluginRuntime kPluginRuntimes[] = {
  {"WASM", ".wasm", StartWasm},
  {"Umka", ".um", StartUmka},
  {"Lua", ".lua", StartLua},
  {"JavaScript", ".js", StartJs},
};

const PluginRuntime *FindPluginRuntime(std::string_view main_script)
{
  for (const PluginRuntime &runtime : kPluginRuntimes) {
    if (main_script.ends_with(runtime.extension)) return &runtime;
  }
  return nullptr;
}

} // namespace

std::string_view ExtHost::PluginRuntimeName(const PluginManifest &manifest)
{
  const PluginRuntime *runtime = FindPluginRuntime(manifest.main_script);
  return runtime ? runtime->label : std::string_view();
}

ExtHost::Activation ExtHost::ActivatePlugin(Ext &ext, bool reload)
{
  const PluginManifest &manifest = ext.manifest;
  const PluginRuntime *runtime = FindPluginRuntime(manifest.main_script);
  // A plugin without a script, or in a language with no runtime, has nothing to run.
  if (!runtime) return Activation::NO_RUNTIME;

  std::string script_path = JoinPath(ext.path, manifest.main_script);
  if (auto mod = FS::GetFileModTime(script_path)) ext.last_modified = *mod;

  std::string error;
  EntryCaller call = runtime->start(*this, manifest, script_path, reload, error);
  if (!call) {
    Doctor::LogError("Failed to %s %.*s plugin '%s'%s%s", reload ? "reload" : "load",
        (int)runtime->label.size(), runtime->label.data(), manifest.name.c_str(),
        error.empty() ? "" : ": ", error.c_str());
    // A plugin whose script didn't come up gets no commands: they would only be listed
    // and then do nothing. It stays in the list, greyed out as a disabled plugin is.
    // A failed reload leaves the version that was running as it was.
    if (!reload) {
      ext.load_failed = true;
      ext.is_enabled = false;
    }
    return Activation::FAILED;
  }

  for (const auto &item : manifest.configuration) {
    ScriptHost::SetManifestConfigDefault(manifest.name, item.name, item.default_value);
    ScriptHost::SetManifestConfigType(manifest.name, item.name, item.type);
  }
  for (const auto &cmd : manifest.commands) {
    std::string entry_fn = cmd.script_entry.empty() ? cmd.id : cmd.script_entry;
    script_bindings[cmd.id] = [call, entry_fn]() { return call(entry_fn); };
  }

  if (reload) ReloadSucceeded(ext);
  else if (command_registry) RegisterCommands(manifest, command_registry);
  return Activation::ACTIVE;
}

void ExtHost::LoadDirectory(std::string_view path)
{
  LoadDirectoryWithRegistry(path, nullptr);
}

void ExtHost::LoadDirectoryWithRegistry(std::string_view path, CommandRegistry *reg)
{
  Doctor::LogInfo("Loading extensions from: %.*s", (int)path.size(), path.data());
  command_registry = reg;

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

    std::string toml_path = JoinPath(entry.path, "extension.toml");
    auto toml_file = FS::ReadRawFileString(toml_path);
    if (!toml_file.has_value()) {
      toml_path = JoinPath(entry.path, "plugin.toml");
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
      .is_enabled = manifest->enabled,
      .manifest = std::move(*manifest),
      .last_modified = {},
    };
    if (auto choice = enabled_overrides.find(ext.name); choice != enabled_overrides.end()) {
      ext.is_enabled = choice->second;
    }
    // One that is off is only listed: no script runs and no commands are registered.
    if (ext.is_enabled) {
      ext.started = true;
      ActivatePlugin(ext, /*reload=*/false);
    }
    extensions.push_back(std::move(ext));
  }
}

void ExtHost::RegisterCommands(const PluginManifest &manifest, CommandRegistry *reg)
{
  for (const auto &cmd : manifest.commands) {
    std::string cid = cmd.id;
    std::string pname = manifest.name;
    reg->Register({
      .id = cmd.id,
      .title = cmd.title,
      .category = cmd.category,
      .default_shortcut = cmd.shortcut,
      .execute = [this, cid](CommandContext &ctx) {
        CallScope scope(*this, ctx.window);
        return this->ExecuteCommand(cid);
      },
      .is_enabled = [this, pname](const CommandContext &) {
        return this->IsPluginEnabled(pname);
      },
      // Ctrl+/ in the find box, or Ctrl+Shift+U in the terminal, must not
      // change the editor's text behind it. The palette still runs these.
      .when = [this](const CommandContext &ctx) {
        return !(this->field_has_keys && ctx.window && this->field_has_keys(ctx.window));
      },
    });
  }
}

// A plugin was reloaded and its new script came up. If its first load failed, its
// commands are registered now, as they would have been on a good start.
void ExtHost::ReloadSucceeded(Ext &ext)
{
  ReloadHosts(ext.name);
  if (!ext.load_failed) return;
  ext.load_failed = false;
  ext.is_enabled = true; // only a plugin that was on is started, so it was on
  if (command_registry) RegisterCommands(ext.manifest, command_registry);
  Doctor::LogInfo("Plugin '%s' loads now", ext.name.c_str());
}

bool ExtHost::IsPluginEnabled(const std::string &plugin_name) const
{
  for (const auto &ext : extensions) {
    if (ext.name == plugin_name) return ext.is_enabled;
  }
  return true;
}

bool ExtHost::SetPluginEnabled(const std::string &plugin_name, bool enabled)
{
  for (auto &ext : extensions) {
    if (ext.name != plugin_name) continue;
    if (!enabled) {
      ext.is_enabled = false;
      return false;
    }
    if (ext.load_failed) return false; // a reload that loads turns it on (ReloadSucceeded)
    ext.is_enabled = true;
    if (!ext.started) {
      ext.started = true;
      ActivatePlugin(ext, /*reload=*/false); // turns it off again if the script fails
    }
    if (ext.is_enabled) MarkPanelsStale(panels, ext.name);
    return ext.is_enabled;
  }
  return false;
}

ExtHost::ExtHost() = default;

bool ExtHost::HandlePanelInputEvent(const std::string &panel_key, SDL_Event &event)
{
  auto it = panels.find(panel_key);
  if (it == panels.end()) return false;
  return it->second.ui_state.HandleEvent(event);
}

bool ExtHost::HasPanelFocus(const std::string &panel_key) const
{
  auto it = panels.find(panel_key);
  if (it == panels.end()) return false;
  return it->second.ui_state.HasFocus();
}

std::string ExtHost::GetPanelInputText(const std::string &panel_key, const std::string &input_id) const
{
  auto it = panels.find(panel_key);
  if (it != panels.end()) return it->second.ui_state.GetText(input_id);
  for (const auto &[key, state] : panels) {
    if (state.plugin == panel_key) {
      std::string val = state.ui_state.GetText(input_id);
      if (!val.empty()) return val;
    }
  }
  return "";
}

void ExtHost::SetPanelInputText(const std::string &panel_key, const std::string &input_id, const std::string &text)
{
  auto it = panels.find(panel_key);
  if (it != panels.end()) {
    it->second.ui_state.SetText(input_id, text);
    return;
  }
  for (auto &[key, state] : panels) {
    if (state.plugin == panel_key) {
      state.ui_state.SetText(input_id, text);
    }
  }
}

// A WASM plugin's panels: the plugin's render export builds the tree (see
// the ui imports in WasmRunner.cpp). Clicks reach its on_panel_event export.
static void RegisterWasmPanelStates(ExtHost &host, const PluginManifest &manifest)
{
  for (const PluginPanel &decl : manifest.panels) {
    ExtHost::PanelState state;
    state.decl = decl;
    state.plugin = manifest.name;
    state.wasm = true;
    state.needs_render = true;
    host.panels[manifest.name + "/" + decl.id] = std::move(state);
  }
}

static void RegisterPanelStates(ExtHost &host, const PluginManifest &manifest,
    const RefCnt<UmkaRunner> &runner, const RefCnt<LuaRunner> &lua_runner)
{
  for (const PluginPanel &decl : manifest.panels) {
    ExtHost::PanelState state;
    state.decl = decl;
    state.plugin = manifest.name;
    state.runner = runner;
    state.lua_runner = lua_runner;
    state.needs_render = true;
    std::string key = manifest.name + "/" + decl.id;
    state.ui_state.on_submit = [key](const std::string &input_id) {
      // "submit:" so an input's Enter can't be taken for a button with the same id.
      ScriptHost::QueuePanelEvent(key, "submit:" + input_id);
    };
    host.panels[key] = std::move(state);
  }
}

void ExtHost::RegisterPanels(const PluginManifest &manifest, const RefCnt<LuaRunner> &runner)
{
  RegisterPanelStates(*this, manifest, {}, runner);
}

void ExtHost::RegisterPanels(const PluginManifest &manifest, const RefCnt<UmkaRunner> &runner)
{
  RegisterPanelStates(*this, manifest, runner, {});
}

void ExtHost::PumpPanels(RedactorWindow *window, const std::string &shown)
{
  PumpPanelEvents(window);
  RenderShownPanel(window, shown);
}

void ExtHost::RenderShownPanel(RedactorWindow *window, const std::string &shown)
{
  // Only the panel on screen is rendered. Coming on screen renders it again,
  // so a panel first shown before a folder was open catches up.
  std::string &was_shown = shown_panel[window];
  // So is switching to another file (a panel can show the active file's history).
  Editor *ed = this->get_active_editor ? this->get_active_editor(window) : nullptr;
  std::string active_file = ed ? ed->file_target.filename : std::string();
  std::string &was_file = shown_file[window];
  if (shown != was_shown || active_file != was_file) {
    auto it = panels.find(shown);
    if (it != panels.end()) it->second.needs_render = true;
    was_shown = shown;
    was_file = active_file;
  }

  for (auto &[key, state] : panels) {
    if (key != shown || !state.needs_render || (!state.wasm && !state.runner && !state.lua_runner) || !IsPluginEnabled(state.plugin)) continue;
    state.needs_render = false;

    CallScope scope(*this, window);
    if (state.runner) ScriptHost::SetActiveRunner(state.runner);
    else if (state.lua_runner) LuaHostApi::SetActiveRunner(state.lua_runner);
    ScriptHost::SetCurrentPanel(key);
    bool ok = state.wasm ? wasm_runner.CallFunction(state.plugin, state.decl.render_fn)
            : state.runner ? state.runner->CallEntryWithStrArgs(state.decl.render_fn, {state.decl.id})
                           : state.lua_runner->CallEntryWithStrArgs(state.decl.render_fn, {state.decl.id});
    DeclarativeWidget root;
    if (ok && ScriptHost::TakePanelRoot(root)) {
      // A panel's content takes the sidebar's width (its wrapped text with it),
      // unless the plugin gave the root a width of its own.
      if (root.style.width.type == UnitType::AUTO) {
        root.style.width.type = UnitType::PERCENT;
        root.style.width.value = 1.0f;
      }
      state.root = std::move(root);
      state.has_root = true;
    } else if (!ok && !state.wasm) {
      // A WASM plugin's failure is logged by the WASM runner.
      Doctor::LogError("Plugin '%s' panel '%s' render failed: %s", state.plugin.c_str(), state.decl.id.c_str(),
          (state.runner ? state.runner->last_error : state.lua_runner->last_error).c_str());
    }
  }
}

void ExtHost::PumpPanelEvents(RedactorWindow *window)
{
  // Clicks first: each may change what the panel shows.
  for (const ScriptHost::PanelEvent &event : ScriptHost::TakePanelEvents()) {
    auto it = panels.find(event.panel);
    if (it == panels.end() || !IsPluginEnabled(it->second.plugin)) continue;
    PanelState &state = it->second;
    state.needs_render = true;
    RefCnt<UmkaRunner> runner = state.runner;
    RefCnt<LuaRunner> lua_runner = state.lua_runner;
    if (!runner && !lua_runner && !state.wasm) continue;

    CallScope scope(*this, window);
    if (runner) ScriptHost::SetActiveRunner(runner); else if (lua_runner) LuaHostApi::SetActiveRunner(lua_runner);
    ScriptHost::SetCurrentPanel(event.panel);
    if (state.wasm) {
      // on_panel_event is optional: a plugin without it just doesn't react to clicks.
      if (wasm_runner.HasFunction(state.plugin, "on_panel_event")) {
        wasm_runner.CallWithStrings(state.plugin, "on_panel_event", {state.decl.id, event.id});
      } else if (wasm_without_panel_events.insert(state.plugin).second) {
        Doctor::LogInfo("WASM plugin '%s' has no on_panel_event export; its panel clicks are ignored",
                        state.plugin.c_str());
      }
    } else if (runner) {
      if (!runner->CallEntryWithStrArgs("onPanelEvent", {state.decl.id, event.id})) {
        Doctor::LogError("Plugin '%s' onPanelEvent failed: %s", runner->plugin_name.c_str(), runner->last_error.c_str());
      }
    } else if (!lua_runner->CallEntryWithStrArgs("onPanelEvent", {state.decl.id, event.id})) {
      Doctor::LogError("Lua plugin '%s' onPanelEvent failed: %s", lua_runner->plugin_name.c_str(), lua_runner->last_error.c_str());
    }
  }

  // A panel may show document text: re-render every panel after an edit,
  // a save or an editor switch.
  if (uint64_t events = ScriptHost::DocumentEventCount(); events != seen_document_events) {
    seen_document_events = events;
    for (auto &[key, state] : panels) state.needs_render = true;
  }
}

void ExtHost::PollForChanges()
{
  for (auto &ext : extensions) {
    if (ext.manifest.main_script.empty() || !ext.started) continue;

    std::string script_path = JoinPath(ext.path, ext.manifest.main_script);
    auto current_mod = FS::GetFileModTime(script_path);
    if (!current_mod) continue;

    if (*current_mod > ext.last_modified) {
      ext.last_modified = *current_mod;
      Doctor::LogInfo("Live reload: detected change in %s", script_path.c_str());
      ActivatePlugin(ext, /*reload=*/true);
    }
  }
}

bool ExtHost::ExecuteCommand(const std::string &command_id)
{
  for (const auto &ext : extensions) {
    for (const auto &cmd : ext.manifest.commands) {
      if (cmd.id == command_id) {
        if (!ext.is_enabled) {
          Doctor::LogInfo("Plugin '%s' is deactivated; command '%s' ignored", ext.name.c_str(), command_id.c_str());
          return false;
        }
        break;
      }
    }
  }

  auto it = script_bindings.find(command_id);
  if (it != script_bindings.end() && it->second) {
    bool ok = it->second();
    // A command may have changed what a panel shows (say, added a card)
    for (auto &[key, state] : panels) state.needs_render = true;
    return ok;
  }
  Doctor::LogInfo("Executed plugin command: %s", command_id.c_str());
  return true;
}

void ExtHost::RegisterScriptFunction(const std::string &command_id, std::function<bool()> fn)
{
  script_bindings[command_id] = std::move(fn);
}

void ExtHost::MarkPanelsStale(std::map<std::string, PanelState> &panels, const std::string &plugin)
{
  for (auto &[key, state] : panels) {
    if (state.plugin == plugin) state.needs_render = true;
  }
}

// Runs `call` (a plugin callback) with the context a command runs with on `window`:
// the active editor, the window's modal and file hooks, and the runner.
void ExtHost::CallUmkaOnWindow(RedactorWindow *window, const RefCnt<UmkaRunner> &runner, const std::function<void()> &call)
{
  CallScope scope(*this, window);
  ScriptHost::SetActiveRunner(runner);
  call();
  MarkPanelsStale(panels, runner->plugin_name);
}

// The same for a Lua plugin.
void ExtHost::CallLuaOnWindow(RedactorWindow *window, const RefCnt<LuaRunner> &runner, const std::function<void()> &call)
{
  CallScope scope(*this, window);
  LuaHostApi::SetActiveRunner(runner);
  call();
  MarkPanelsStale(panels, runner->plugin_name);
}

// A plugin was reloaded: answers its old script asked for are dropped by each host's
// generation check. Every host that keeps per-plugin generations goes here, so a new
// host can't be left out of a reload.
void ExtHost::ReloadHosts(const std::string &plugin)
{
  github.Reload(plugin);
  git.Reload(plugin);
  tasks.Reload(plugin);
}

void ExtHost::ForgetWindow(void *window)
{
  github.ForgetWindow(window);
  git.ForgetWindow(window);
  tasks.ForgetWindow(window);
}

void ExtHost::AnswerConsent(const std::string &plugin, Capability cap, bool granted)
{
  switch (cap) {
  case Capability::TASKS: tasks.Answer(plugin, granted); return;
  case Capability::GIT: git.Answer(plugin, granted); return;
  case Capability::GITHUB: github.Answer(plugin, granted); return;
  default: break;
  }
  if (consent.Answer(plugin, cap, granted)) {
    Doctor::At("Proc").Info("plugin '%s' %s permission to use %s", plugin.c_str(),
        granted ? "was given" : "was refused", CapabilityName(cap));
  }
}

// The same editor/window context a command runs with (see ExtHost::ExecuteCommand
// above), for the GitHub answers: a plugin's onGithubResult may open a buffer.
void ExtHost::PumpGithub(RedactorWindow *window)
{
  github.Pump(window,
    [&](const RefCnt<UmkaRunner> &runner, const GithubResult &result) {
      CallUmkaOnWindow(window, runner, [&] {
        if (!runner->CallEntryWithArgs("onGithubResult",
              {UmkaArg::Str(result.kind), UmkaArg::Int(result.req_id), UmkaArg::Str(result.payload)})) {
          Doctor::LogError("Plugin '%s' onGithubResult failed: %s", runner->plugin_name.c_str(), runner->last_error.c_str());
        }
      });
    },
    [&](const RefCnt<LuaRunner> &runner, const GithubResult &result) {
      CallLuaOnWindow(window, runner, [&] {
        if (!runner->CallGithubResult(result.kind, result.req_id, result.payload)) {
          Doctor::LogError("Lua plugin '%s' onGithubResult failed: %s", runner->plugin_name.c_str(), runner->last_error.c_str());
        }
      });
    });
}

void ExtHost::PumpGit(RedactorWindow *window)
{
  git.Pump(window,
    [&](const RefCnt<UmkaRunner> &runner, const GitResult &result) {
      CallUmkaOnWindow(window, runner, [&] {
        if (!runner->CallEntryWithArgs("onGitResult",
              {UmkaArg::Str(result.kind), UmkaArg::Int(result.req_id), UmkaArg::Str(result.payload)})) {
          Doctor::LogError("Plugin '%s' onGitResult failed: %s", runner->plugin_name.c_str(), runner->last_error.c_str());
        }
      });
    },
    [&](const RefCnt<LuaRunner> &runner, const GitResult &result) {
      CallLuaOnWindow(window, runner, [&] {
        if (!runner->CallGitResult(result.kind, result.req_id, result.payload)) {
          Doctor::LogError("Lua plugin '%s' onGitResult failed: %s", runner->plugin_name.c_str(), runner->last_error.c_str());
        }
      });
    });

  // onGitChanged (no arguments): the window's branch, ahead/behind or changed files moved on.
  git.PumpChanged(window,
    [&](const RefCnt<UmkaRunner> &runner) {
      if (!runner->HasEntry("onGitChanged")) return;
      CallUmkaOnWindow(window, runner, [&] {
        if (!runner->CallEntry("onGitChanged")) {
          Doctor::LogError("Plugin '%s' onGitChanged failed: %s", runner->plugin_name.c_str(), runner->last_error.c_str());
        }
      });
    },
    [&](const RefCnt<LuaRunner> &runner) {
      if (!runner->HasEntry("onGitChanged")) return;
      CallLuaOnWindow(window, runner, [&] {
        if (!runner->CallEntry("onGitChanged")) {
          Doctor::LogError("Lua plugin '%s' onGitChanged failed: %s", runner->plugin_name.c_str(), runner->last_error.c_str());
        }
      });
    });
}

void ExtHost::PumpTasks(RedactorWindow *window)
{
  tasks.Pump(window,
    [&](const RefCnt<UmkaRunner> &runner, const TaskResult &result) {
      CallUmkaOnWindow(window, runner, [&] {
        if (runner->HasEntry("onTaskResult")) {
          if (!runner->CallEntryWithArgs("onTaskResult",
                {UmkaArg::Int(result.task_id), UmkaArg::Int(result.exit_code), UmkaArg::Str(result.output)})) {
            Doctor::LogError("Plugin '%s' onTaskResult failed: %s", runner->plugin_name.c_str(), runner->last_error.c_str());
          }
        }
      });
    },
    [&](const RefCnt<LuaRunner> &runner, const TaskResult &result, int lua_cb_ref) {
      CallLuaOnWindow(window, runner, [&] {
        if (!runner->CallTaskResult(result.task_id, result.exit_code, result.output, lua_cb_ref)) {
          Doctor::LogError("Lua plugin '%s' CallTaskResult failed: %s", runner->plugin_name.c_str(), runner->last_error.c_str());
        }
      });
    });
}

void ExtHost::Destroy()
{
  wasm_runner.Destroy();
  extensions.clear();
  script_bindings.clear();
#if REDACTOR_QUICKJS
  js_runners.clear();
#endif
}

void ExtHost::DispatchPluginModalResult(RedactorWindow *window, WeakRef<UmkaRunner> runner,
    const std::string &on_result_fn, const std::string &id, const std::string &value)
{
  RefCnt<UmkaRunner> r = runner.Lock();
  if (!r) {
    Doctor::LogWarning("Plugin modal result '%s' dropped: plugin no longer loaded", on_result_fn.c_str());
    return;
  }

  CallScope scope(*this, window);
  ScriptHost::SetActiveRunner(runner);
  if (!r->CallEntryWithStrArgs(on_result_fn, {id, value})) {
    Doctor::LogError("Plugin modal result handler '%s' failed: %s", on_result_fn.c_str(), r->last_error.c_str());
  }
}

void ExtHost::DispatchWasmModalResult(RedactorWindow *window, const std::string &plugin,
    const std::string &on_result_fn, const std::string &id, const std::string &value)
{
  // Found by plugin name, as panels are: a plugin reloaded since the modal opened gets the result.
  CallScope scope(*this, window);
  wasm_runner.CallWithStrings(plugin, on_result_fn, {id, value});
}

void ExtHost::DispatchLuaPluginModalResult(RedactorWindow *window, WeakRef<LuaRunner> runner,
    const std::string &on_result_fn, const std::string &id, const std::string &value)
{
  RefCnt<LuaRunner> r = runner.Lock();
  if (!r) {
    Doctor::LogWarning("Lua plugin modal result '%s' dropped: plugin no longer loaded", on_result_fn.c_str());
    return;
  }

  CallScope scope(*this, window);
  LuaHostApi::SetActiveRunner(runner);
  if (!r->CallEntryWithStrArgs(on_result_fn, {id, value})) {
    Doctor::LogError("Lua plugin modal result handler '%s' failed: %s", on_result_fn.c_str(), r->last_error.c_str());
  }
}

void ExtHost::DispatchPluginQuickPickResult(RedactorWindow *window, WeakRef<UmkaRunner> runner,
    const std::string &on_result_fn, const ScriptHost::QuickPickItem *item)
{
  RefCnt<UmkaRunner> r = runner.Lock();
  if (!r) {
    Doctor::LogWarning("Plugin quick pick result '%s' dropped: plugin no longer loaded", on_result_fn.c_str());
    return;
  }

  CallScope scope(*this, window);
  ScriptHost::SetActiveRunner(runner);

  UmkaFuncContext ctx = {};
  if (umkaGetFunc(r->umka, nullptr, on_result_fn.c_str(), &ctx)) {
    std::vector<std::string> args;
    if (umkaGetParam(ctx.params, 1) != nullptr) {
      args = {item ? item->id : "", item ? item->label : ""};
    } else if (umkaGetParam(ctx.params, 0) != nullptr) {
      args = {item ? item->id : ""};
    }
    if (!r->CallEntryWithStrArgs(on_result_fn, args)) {
      Doctor::LogError("Plugin quick pick result handler '%s' failed: %s", on_result_fn.c_str(), r->last_error.c_str());
    }
  } else {
    Doctor::LogWarning("Plugin quick pick callback '%s' not found", on_result_fn.c_str());
  }
}

void ExtHost::DispatchLuaPluginQuickPickResult(RedactorWindow *window, WeakRef<LuaRunner> runner,
    const std::string &on_result_fn, const ScriptHost::QuickPickItem *item)
{
  RefCnt<LuaRunner> r = runner.Lock();
  if (!r) {
    Doctor::LogWarning("Lua plugin quick pick result '%s' dropped: plugin no longer loaded", on_result_fn.c_str());
    return;
  }

  CallScope scope(*this, window);
  LuaHostApi::SetActiveRunner(runner);

  std::vector<std::string> args;
  if (item) {
    args = {item->id, item->label};
  }

  if (!r->CallEntryWithStrArgs(on_result_fn, args)) {
    Doctor::LogError("Lua plugin quick pick result handler '%s' failed: %s", on_result_fn.c_str(), r->last_error.c_str());
  }

  if (on_result_fn.rfind("_redactor_quick_pick_cb_", 0) == 0) {
    r->ClearGlobal(on_result_fn);
  }
}

void ExtHost::DispatchDocumentEvent(ScriptHost::DocumentEventKind kind, const std::string &path)
{
  ScriptHost::DispatchDocumentEvent(kind, path);
}