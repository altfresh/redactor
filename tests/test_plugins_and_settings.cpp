#include "test_common.hpp"
#include "Ext/Extension.hpp"
#include "Ext/WasmRunner.hpp"
#include "Ext/UmkaRunner.hpp"
#include "Redactor/Config.hpp"
#include "Redactor/CommandRegistry.hpp"
#include <cassert>
#include <string>
#include <vector>

void test_plugin_manifest_parsing()
{
  std::string toml_data =
    "[plugin]\n"
    "name = \"vim-motions\"\n"
    "version = \"2.1.0\"\n"
    "description = \"Modal editing emulation for Redactor\"\n"
    "author = \"Community\"\n"
    "main = \"main.umka\"\n\n"
    "[[commands]]\n"
    "id = \"vim.normalMode\"\n"
    "title = \"Enter Normal Mode\"\n"
    "category = \"Vim\"\n"
    "shortcut = \"Escape\"\n\n"
    "[[commands]]\n"
    "id = \"vim.insertMode\"\n"
    "title = \"Enter Insert Mode\"\n"
    "category = \"Vim\"\n"
    "shortcut = \"i\"\n";

  auto manifest = ExtHost::ParseManifest(toml_data);
  assert(manifest.has_value());
  assert(manifest->name == "vim-motions");
  assert(manifest->version == "2.1.0");
  assert(manifest->description == "Modal editing emulation for Redactor");
  assert(manifest->author == "Community");
  assert(manifest->main_script == "main.umka");

  assert(manifest->commands.size() == 2);
  assert(manifest->commands[0].id == "vim.normalMode");
  assert(manifest->commands[0].title == "Enter Normal Mode");
  assert(manifest->commands[0].category == "Vim");
  assert(manifest->commands[0].shortcut == "Escape");

  assert(manifest->commands[1].id == "vim.insertMode");
  assert(manifest->commands[1].title == "Enter Insert Mode");
}
REGISTER_TEST(test_plugin_manifest_parsing);

void test_extension_host_command_registration()
{
  CommandRegistry registry;

  std::string toml_data =
    "[extension]\n"
    "name = \"formatter-pro\"\n"
    "version = \"1.0.0\"\n\n"
    "[[commands]]\n"
    "id = \"formatter.formatPro\"\n"
    "title = \"Format with Pro Formatter\"\n"
    "category = \"Format\"\n"
    "shortcut = \"Ctrl+Shift+P\"\n";

  auto manifest = ExtHost::ParseManifest(toml_data);
  assert(manifest.has_value());

  for (const auto &cmd : manifest->commands) {
    registry.Register({
      .id = cmd.id,
      .title = cmd.title,
      .category = cmd.category,
      .default_shortcut = cmd.shortcut,
      .execute = [](CommandContext &) {
        return true;
      }
    });
  }

  const Command *registered = registry.Get("formatter.formatPro");
  assert(registered != nullptr);
  assert(registered->title == "Format with Pro Formatter");
  assert(registered->category == "Format");
  assert(registered->default_shortcut == "Ctrl+Shift+P");

  CommandContext dummy_ctx{ *(RedactorWindow*)nullptr };
  assert(registry.Execute("formatter.formatPro", dummy_ctx));
}
REGISTER_TEST(test_extension_host_command_registration);

void test_settings_schema_serialization_and_defaults()
{
  Config cfg;
  cfg.theme = "dark";
  cfg.ui_scale = 1.25f;
  cfg.font_ui = "font.ui";
  cfg.font_code = "font.code";
  cfg.editor.word_wrap = true;
  cfg.editor.auto_close_pairs = false;
  cfg.editor.minimap = false;
  cfg.editor.tab_size = 4;
  cfg.keybindings["editor.action.find"] = "Ctrl+Shift+F";

  std::string temp_toml = "/tmp/test_redactor_config.toml";
  bool saved = cfg.Save(temp_toml);
  assert(saved);

  auto loaded = Config::Load(temp_toml);
  assert(std::holds_alternative<Config>(loaded));

  const Config &reloaded = std::get<Config>(loaded);
  assert(reloaded.theme == "dark");
  assert(reloaded.editor.word_wrap == true);
  assert(reloaded.editor.auto_close_pairs == false);
  assert(reloaded.editor.minimap == false);
  assert(reloaded.editor.tab_size == 4);
  assert(reloaded.keybindings.contains("editor.action.find"));
  assert(reloaded.keybindings.at("editor.action.find") == "Ctrl+Shift+F");
}
REGISTER_TEST(test_settings_schema_serialization_and_defaults);

void test_keymap_presets_and_validation()
{
  Config cfg;

  // 1. Standard preset
  cfg.ApplyKeymapPreset("standard");
  assert(cfg.keymap_preset == "standard");
  assert(cfg.keybindings["workbench.action.quickOpen"] == "Ctrl+P");
  assert(cfg.keybindings["editor.action.selectAllOccurrences"] == "Ctrl+Shift+L");

  // 2. Vim preset
  cfg.ApplyKeymapPreset("vim");
  assert(cfg.keymap_preset == "vim");
  assert(cfg.keybindings["workbench.action.saveFile"] == ":w");
  assert(cfg.keybindings["workbench.action.closeActiveEditor"] == ":q");
  assert(cfg.keybindings["editor.action.find"] == "/");

  // 3. Emacs preset
  cfg.ApplyKeymapPreset("emacs");
  assert(cfg.keymap_preset == "emacs");
  assert(cfg.keybindings["workbench.action.quickOpen"] == "Ctrl+X Ctrl+F");
  assert(cfg.keybindings["workbench.action.saveFile"] == "Ctrl+X Ctrl+S");

  // 4. Sublime preset
  cfg.ApplyKeymapPreset("sublime");
  assert(cfg.keymap_preset == "sublime");
  assert(cfg.keybindings["workbench.action.toggleSidebar"] == "Ctrl+K Ctrl+B");
  assert(cfg.keybindings["editor.action.selectAllOccurrences"] == "Alt+F3");

  // 5. Config Validation
  std::string err;
  cfg.ui_scale = 1.0f;
  cfg.editor.tab_size = 4;
  cfg.llm.temperature = 0.5f;
  cfg.llm.max_tokens = 256;
  assert(cfg.Validate(err));

  // Invalid tab_size
  cfg.editor.tab_size = 100;
  assert(!cfg.Validate(err));
  assert(!err.empty());
}
REGISTER_TEST(test_keymap_presets_and_validation);

void test_plugin_script_execution()
{
  ExtHost host;
  bool executed = false;

  host.RegisterScriptFunction("myplugin.customAction", [&executed]() {
    executed = true;
    return true;
  });

  assert(host.ExecuteCommand("myplugin.customAction"));
  assert(executed);
}
REGISTER_TEST(test_plugin_script_execution);

void test_wasm_runner_lifecycle()
{
  WasmRunner runner;

  // Loading invalid data should return false
  assert(!runner.LoadPlugin("/tmp/nonexistent_plugin.wasm", "bad_plugin"));
  assert(runner.plugins.empty());

  // CallFunction on non-existent plugin should return false
  assert(!runner.CallFunction("no_such_plugin", "no_func"));

  // Destroy on empty runner should not crash
  runner.Destroy();
  assert(runner.plugins.empty());
}
REGISTER_TEST(test_wasm_runner_lifecycle);

void test_umka_runner_script_execution()
{
  UmkaRunner runner;

  bool log_called = false;
  bool save_called = false;

  runner.RegisterAPI("log", [&log_called]() {
    log_called = true;
    return true;
  });
  runner.RegisterAPI("save", [&save_called]() {
    save_called = true;
    return true;
  });

  std::string script = R"(
fn greet() {
  log()
}

fn do_save() {
  log()
  save()
}
)";

  assert(runner.LoadScript(script));

  // Call greet — should invoke log
  assert(runner.CallFunction("greet"));
  assert(log_called);
  assert(!save_called);

  // Call do_save — should invoke log and save
  log_called = false;
  assert(runner.CallFunction("do_save"));
  assert(log_called);
  assert(save_called);

  // Call non-existent function should return false
  assert(!runner.CallFunction("nonexistent"));
}
REGISTER_TEST(test_umka_runner_script_execution);

void test_keybinding_override_persistence()
{
  Config cfg;
  cfg.font_ui = "font.ui";
  cfg.font_code = "font.code";
  cfg.SetTheme("dark");
  cfg.keybindings["editor.action.find"] = "Ctrl+F";
  cfg.keybindings["editor.action.save"] = "Ctrl+Shift+S";

  std::string temp_path = "/tmp/test_keybinding_override.toml";
  bool saved = cfg.Save(temp_path);
  assert(saved);

  auto loaded = Config::Load(temp_path);
  assert(std::holds_alternative<Config>(loaded));

  const Config &reloaded = std::get<Config>(loaded);
  assert(reloaded.keybindings.contains("editor.action.find"));
  assert(reloaded.keybindings.at("editor.action.find") == "Ctrl+F");
  assert(reloaded.keybindings.contains("editor.action.save"));
  assert(reloaded.keybindings.at("editor.action.save") == "Ctrl+Shift+S");
}
REGISTER_TEST(test_keybinding_override_persistence);

