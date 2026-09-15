#include "test_common.hpp"
#include "Ext/Extension.hpp"
#include "Ext/WasmRunner.hpp"
#include "Ext/UmkaRunner.hpp"
#include "Ext/UmkaHostApi.hpp"
#include "Redactor/Config.hpp"
#include "Redactor/CommandRegistry.hpp"
#include <cassert>
#include <string>
#include <vector>
#include <fstream>
#include <filesystem>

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

// UmkaRunner wraps the real, vendored Umka compiler/VM (vendored/umka) —
// these tests compile and run genuine Umka source (variables, control
// flow, string building), not a text-matching stub.

namespace {
int g_test_last_report = -1;
void TestReport(UmkaStackSlot *params, UmkaStackSlot *result)
{
  g_test_last_report = (int)umkaGetParam(params, 0)->intVal;
}
} // namespace

void test_umka_runner_compiles_and_runs_real_code()
{
  UmkaRunner runner;

  // Sums 1..10 via a real loop and reports the result through a bound
  // host function — a plain string-matching stub (the old implementation)
  // could not have produced the correct value 55 here.
  std::string script = R"(
import "report.um"

fn sum(n: int): int {
  total := 0
  for i := 1; i <= n; i++ {
    total += i
  }
  return total
}

fn compute*() {
  report::report(sum(10))
}
)";

  assert(runner.Init("main.um", script));
  assert(runner.AddModule("report.um", "fn report*(n: int)\n"));
  assert(runner.AddFunc("report", &TestReport));
  assert(runner.Compile());

  g_test_last_report = -1;
  assert(runner.CallEntry("compute"));
  assert(g_test_last_report == 55);
}

void test_umka_runner_reports_compile_errors()
{
  UmkaRunner runner;
  // Deliberately invalid: undeclared identifier.
  std::string script = "fn broken*() { doesNotExist() }\n";

  assert(runner.Init("main.um", script));
  assert(!runner.Compile());
  assert(!runner.last_error.empty());
}

void test_umka_runner_reports_missing_entry()
{
  UmkaRunner runner;
  std::string script = "fn actualEntry*() {}\n";

  assert(runner.Init("main.um", script));
  assert(runner.Compile());
  assert(!runner.CallEntry("doesNotExist"));
  assert(!runner.last_error.empty());
}

void test_umka_host_api_commands_module()
{
  UmkaRunner runner;
  std::string script = R"(
import "commands.um"

fn run*() {
  commands::logMessage("hello from a real Umka plugin")
  commands::notifyInfo("Test", "info message")
  commands::notifyWarning("Test", "warning message")
  commands::notifyError("Test", "error message")
}
)";

  assert(runner.Init("main.um", script));
  assert(UmkaHostApi::RegisterCommandsModule(runner));
  assert(runner.Compile());
  assert(runner.CallEntry("run"));
}

void test_umka_plugin_end_to_end_from_disk()
{
  // Exercises the real path a plugin author goes through: a plugin.toml +
  // .um file on disk, discovered by ExtHost::LoadDirectory, compiled by
  // the real Umka interpreter, and invoked through ExtHost::ExecuteCommand
  // — not just UmkaRunner in isolation.
  std::filesystem::path root = std::filesystem::temp_directory_path() / "redactor_test_umka_plugin";
  std::filesystem::path plugin_dir = root / "line-sorter";
  std::filesystem::remove_all(root);
  std::filesystem::create_directories(plugin_dir);

  {
    std::ofstream toml(plugin_dir / "plugin.toml");
    toml <<
      "[plugin]\n"
      "name = \"line-sorter\"\n"
      "version = \"1.0.0\"\n"
      "main = \"main.um\"\n\n"
      "[[commands]]\n"
      "id = \"linesorter.sayHello\"\n"
      "title = \"Say Hello\"\n"
      "entry = \"sayHello\"\n";
  }
  {
    std::ofstream script(plugin_dir / "main.um");
    script <<
      "import \"commands.um\"\n\n"
      "fn shout(s: str): str {\n"
      "  return s + \"!!!\"\n"
      "}\n\n"
      "fn sayHello*() {\n"
      "  commands::logMessage(shout(\"hello from disk\"))\n"
      "}\n";
  }

  ExtHost host;
  host.LoadDirectory(root.string());

  assert(host.extensions.size() == 1);
  assert(host.extensions[0].name == "line-sorter");
  assert(host.ExecuteCommand("linesorter.sayHello"));

  std::filesystem::remove_all(root);
}

void test_umka_plugin_hot_reload_picks_up_new_code()
{
  // Proves ExtHost::PollForChanges() (now wired into the app's main loop
  // in SDL_AppIterate) actually recompiles and rebinds a changed .um file
  // rather than just detecting the change. v1's entry trivially succeeds;
  // v2's entry deliberately panics (out-of-bounds array write) — a real
  // Umka runtime error, so ExecuteCommand's return value only flips to
  // false if the interpreter genuinely re-ran the new source.
  std::filesystem::path root = std::filesystem::temp_directory_path() / "redactor_test_umka_hot_reload";
  std::filesystem::path plugin_dir = root / "reload-me";
  std::filesystem::remove_all(root);
  std::filesystem::create_directories(plugin_dir);

  auto write_manifest = [&] {
    std::ofstream toml(plugin_dir / "plugin.toml");
    toml <<
      "[plugin]\n"
      "name = \"reload-me\"\n"
      "version = \"1.0.0\"\n"
      "main = \"main.um\"\n\n"
      "[[commands]]\n"
      "id = \"reloadMe.run\"\n"
      "title = \"Run\"\n"
      "entry = \"run\"\n";
  };
  auto write_script = [&](const char *body, int future_seconds) {
    std::filesystem::path script_path = plugin_dir / "main.um";
    { std::ofstream script(script_path); script << body; }
    // Force a later mtime regardless of filesystem timestamp resolution,
    // so PollForChanges (which compares mtimes) reliably sees the change
    // even if this test runs faster than the clock's granularity.
    std::filesystem::last_write_time(script_path,
      std::filesystem::file_time_type::clock::now() + std::chrono::seconds(future_seconds));
  };

  write_manifest();
  write_script("fn run*() {}\n", /*future_seconds=*/0);

  ExtHost host;
  host.LoadDirectory(root.string());
  assert(host.ExecuteCommand("reloadMe.run"));

  write_script(
    "fn run*() {\n"
    "  var arr: [3]int\n"
    "  i := 10\n"
    "  arr[i] = 1\n"
    "}\n",
    /*future_seconds=*/2);

  host.PollForChanges();
  assert(!host.ExecuteCommand("reloadMe.run"));

  std::filesystem::remove_all(root);
}

void test_umka_plugin_hot_reload_keeps_old_binding_on_bad_reload()
{
  // A reload that fails to compile must not break the still-working
  // previously-loaded command — ExtHost::PollForChanges only replaces
  // script_bindings on success (see Extension.cpp), so the old closure
  // (and the Umka instance it captured) should keep serving calls.
  std::filesystem::path root = std::filesystem::temp_directory_path() / "redactor_test_umka_hot_reload_bad";
  std::filesystem::path plugin_dir = root / "reload-me";
  std::filesystem::remove_all(root);
  std::filesystem::create_directories(plugin_dir);

  {
    std::ofstream toml(plugin_dir / "plugin.toml");
    toml <<
      "[plugin]\n"
      "name = \"reload-me\"\n"
      "version = \"1.0.0\"\n"
      "main = \"main.um\"\n\n"
      "[[commands]]\n"
      "id = \"reloadMe.run\"\n"
      "title = \"Run\"\n"
      "entry = \"run\"\n";
  }
  std::filesystem::path script_path = plugin_dir / "main.um";
  {
    std::ofstream script(script_path);
    script << "fn run*() {}\n";
  }

  ExtHost host;
  host.LoadDirectory(root.string());
  assert(host.ExecuteCommand("reloadMe.run"));

  {
    std::ofstream script(script_path);
    script << "fn run*() { thisIdentifierDoesNotExist() }\n";
  }
  std::filesystem::last_write_time(script_path,
    std::filesystem::file_time_type::clock::now() + std::chrono::seconds(2));

  host.PollForChanges();
  // Still bound to the old, working version.
  assert(host.ExecuteCommand("reloadMe.run"));

  std::filesystem::remove_all(root);
}

void test_umka_runner_call_before_compile_fails()
{
  UmkaRunner runner;
  assert(runner.Init("main.um", "fn f*() {}\n"));
  // Compile() was never called.
  assert(!runner.CallEntry("f"));
}
REGISTER_TEST(test_umka_runner_compiles_and_runs_real_code);
REGISTER_TEST(test_umka_runner_reports_compile_errors);
REGISTER_TEST(test_umka_runner_reports_missing_entry);
REGISTER_TEST(test_umka_host_api_commands_module);
REGISTER_TEST(test_umka_plugin_end_to_end_from_disk);
REGISTER_TEST(test_umka_plugin_hot_reload_picks_up_new_code);
REGISTER_TEST(test_umka_plugin_hot_reload_keeps_old_binding_on_bad_reload);
REGISTER_TEST(test_umka_runner_call_before_compile_fails);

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

