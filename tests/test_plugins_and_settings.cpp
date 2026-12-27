#include "test_common.hpp"
#include "benchmark_runner.hpp"
#include "Redactor/Keymap.hpp"
#include <algorithm>
#include <chrono>
#include <map>
#include <set>
#include <sstream>
#include <thread>
#if !defined(_WIN32)
#include <fcntl.h>
#include <unistd.h>
#endif
#include "Ext/Extension.hpp"
#include "Ext/WasmRunner.hpp"
#include "Ext/UmkaRunner.hpp"
#include "Ext/UmkaHostApi.hpp"
#include "Ext/LuaRunner.hpp"
#include "Ext/LuaHostApi.hpp"
#if REDACTOR_QUICKJS
#include "Ext/QuickJsRunner.hpp"
#endif
#include "Ext/Notify.hpp"
extern "C" {
#include "lua.h"
}
#include "Redactor/Config.hpp"
#include "Basics/FS.hpp"
#include "Basics/Paths.hpp"
#include "cJSON.h"
#include "Services/CommandRegistry.hpp"
#include "TextEngine/Buffer.hpp"
#include "TextEngine/Editor.hpp"
#include "Ext/ExtensionRegistry.hpp"
#include "Ext/HighlightScopes.hpp"
#include "Gfx/ResourcePack.hpp"
#include "Services/LspService.hpp"
#include "UI/DeclarativeUi.hpp"
#include "UI/Theme.hpp"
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

  CommandContext dummy_ctx{};
  assert(registry.Execute("formatter.formatPro", dummy_ctx));
}
REGISTER_TEST(test_extension_host_command_registration);

// The bundled plugins' commands, named once in the palette: their manifests
// put the category in the title too, as the plugin docs show.
void test_bundled_plugin_commands_registered()
{
  ExtHost host;
  CommandRegistry registry;
  host.enabled_overrides["vim-tutorial"] = true; // off by default
  host.LoadDirectoryWithRegistry("extensions", &registry);

  const Command *sort = registry.Get("sortLines.sortSelection");
  assert(sort != nullptr);
  assert(sort->title == "Sort Selection" && sort->category == "Sort Lines");
  assert(sort->GetDisplayLabel() == "Sort Lines: Sort Selection");

  const Command *comment = registry.Get("commentToggle.toggle");
  assert(comment != nullptr && comment->default_shortcut == "Ctrl+/");
  assert(comment->GetDisplayLabel() == "Comment Toggle: Toggle Line Comment (Ctrl+/)");

  assert(registry.Get("vimTutorial.start") != nullptr);
  assert(registry.Get("caseTransform.upper") != nullptr);
  assert(registry.Get("caseTransform.lower") != nullptr);

  // A title that's only the category, or names another, stays as it is.
  auto manifest = ExtHost::ParseManifest(
    "[plugin]\nname = \"x\"\n"
    "[[commands]]\nid = \"a\"\ntitle = \"Tools: \"\ncategory = \"Tools\"\n"
    "[[commands]]\nid = \"b\"\ntitle = \"Other: Run\"\ncategory = \"Tools\"\n");
  assert(manifest.has_value() && manifest->commands.size() == 2);
  assert(manifest->commands[0].title == "Tools: ");
  assert(manifest->commands[1].title == "Other: Run");
}
REGISTER_TEST(test_bundled_plugin_commands_registered);

// A manifest that leaves keys out gets the defaults (version 1.0.0, category Plugin);
// a command without an id or title is skipped; no [extension] or name: no manifest.
void test_plugin_manifest_defaults()
{
  auto manifest = ExtHost::ParseManifest(
    "[extension]\nname = \"Minimal\"\n\n"
    "[[commands]]\nid = \"a\"\ntitle = \"Run\"\n"
    "[[commands]]\nid = \"b\"\n");
  assert(manifest);
  assert(manifest->name == "Minimal" && manifest->version == "1.0.0");
  assert(manifest->description.empty() && manifest->main_script.empty());
  assert(manifest->commands.size() == 1);
  assert(manifest->commands[0].category == "Plugin" && manifest->commands[0].shortcut.empty());

  assert(!ExtHost::ParseManifest("[other]\nname = \"x\"\n"));
  assert(!ExtHost::ParseManifest("[extension]\nversion = \"2\"\n"));
  assert(!ExtHost::ParseManifest("not toml ["));
}
REGISTER_TEST(test_plugin_manifest_defaults);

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
  cfg.editor.tab_size = 8;
  cfg.keybindings["editor.action.find"] = "Ctrl+Shift+F";

  std::string temp_toml = (TestTempDir("cfg_ser") / "test_redactor_config.toml").string();
  bool saved = cfg.Save(temp_toml);
  assert(saved);

  auto loaded = Config::Load(temp_toml);
  assert(std::holds_alternative<Config>(loaded));

  const Config &reloaded = std::get<Config>(loaded);
  assert(reloaded.theme == "dark");
  assert(reloaded.editor.word_wrap == true);
  assert(reloaded.editor.auto_close_pairs == false);
  assert(reloaded.editor.minimap == false);
  assert(reloaded.editor.tab_size == 8);
  assert(reloaded.keybindings.contains("editor.action.find"));
  assert(reloaded.keybindings.at("editor.action.find") == "Ctrl+Shift+F");
}
REGISTER_TEST(test_settings_schema_serialization_and_defaults);

void test_keymap_preset_round_trip()
{
  Config cfg;
  cfg.ApplyKeymapPreset("vim");
  const auto vim_bindings = cfg.keybindings;

  std::string temp_toml = (TestTempDir("cfg_keymap") / "keymap_preset.toml").string();
  assert(cfg.Save(temp_toml));

  auto loaded = Config::Load(temp_toml);
  assert(std::holds_alternative<Config>(loaded));
  const Config &reloaded = std::get<Config>(loaded);
  assert(reloaded.keymap_preset == "vim");
  assert(reloaded.keybindings == vim_bindings);

  // The standard preset is the default, so it isn't written and loads back as the default.
  Config standard;
  standard.ApplyKeymapPreset("standard");
  assert(standard.Save(temp_toml));
  auto loaded_standard = Config::Load(temp_toml);
  assert(std::holds_alternative<Config>(loaded_standard));
  assert(std::get<Config>(loaded_standard).keymap_preset == "standard");
}
REGISTER_TEST(test_keymap_preset_round_trip);

void test_keymap_presets_and_validation()
{
  Config cfg;

  // 1. Standard preset: the commands' defaults
  cfg.keybindings["workbench.action.saveFile"] = "Ctrl+Alt+S";
  cfg.ApplyKeymapPreset("standard");
  assert(cfg.keymap_preset == "standard");
  assert(cfg.keybindings.empty());

  // 2. Vim preset: its Ctrl+W window commands (":w" and "/" would take
  // characters away from typing)
  cfg.ApplyKeymapPreset("vim");
  assert(cfg.keymap_preset == "vim");
  assert(cfg.keybindings["workbench.action.splitEditorRight"] == "Ctrl+W V");
  assert(cfg.keybindings["workbench.action.closeTab"] == "Ctrl+W Q");

  // 3. Emacs preset
  cfg.ApplyKeymapPreset("emacs");
  assert(cfg.keymap_preset == "emacs");
  assert(cfg.keybindings["workbench.action.toggleFuzzySwitcher"] == "Ctrl+X Ctrl+F");
  assert(cfg.keybindings["workbench.action.saveFile"] == "Ctrl+X Ctrl+S");

  // 4. Sublime preset
  cfg.ApplyKeymapPreset("sublime");
  assert(cfg.keymap_preset == "sublime");
  assert(cfg.keybindings["workbench.action.toggleSidebar"] == "Ctrl+K Ctrl+B");

  // Every preset's shortcuts are shortcuts (an empty one unbinds).
  for (const char *preset : {"vim", "emacs", "sublime"}) {
    cfg.ApplyKeymapPreset(preset);
    for (const auto &[command, shortcut] : cfg.keybindings) {
      if (shortcut.empty()) continue;
      size_t sequences = 1 + std::count(shortcut.begin(), shortcut.end(), ',');
      assert(ParseKeyBindings(shortcut).size() == sequences);
    }
  }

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
  assert(!runner.LoadPlugin((TestTempDir("wasm_bad") / "nonexistent_plugin.wasm").string(), "bad_plugin", {}));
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
void TestReport(UmkaStackSlot *params, UmkaStackSlot */*result*/)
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

namespace {
std::string ReadAllText(const std::filesystem::path &path)
{
  std::ifstream in(path, std::ios::binary);
  return std::string(std::istreambuf_iterator<char>(in), {});
}

std::vector<std::string> g_test_log;

void TestReportStr(UmkaStackSlot *params, UmkaStackSlot */*result*/)
{
  const char *s = (const char *)umkaGetParam(params, 0)->ptrVal;
  g_test_log.push_back(s ? s : "");
}

void TestReportInt(UmkaStackSlot *params, UmkaStackSlot */*result*/)
{
  g_test_log.push_back(std::to_string(umkaGetParam(params, 0)->intVal));
}

void TestReportBool(UmkaStackSlot *params, UmkaStackSlot */*result*/)
{
  g_test_log.push_back(umkaGetParam(params, 0)->intVal ? "true" : "false");
}

void TestReportReal(UmkaStackSlot *params, UmkaStackSlot */*result*/)
{
  g_test_log.push_back(std::to_string(umkaGetParam(params, 0)->realVal));
}

bool RegisterTestReportModule(UmkaRunner &runner)
{
  bool ok = runner.AddModule("report.um",
    "fn reportStr*(s: str)\n"
    "fn reportInt*(n: int)\n"
    "fn reportBool*(b: bool)\n"
    "fn reportReal*(r: real)\n");
  ok = runner.AddFunc("reportStr", &TestReportStr) && ok;
  ok = runner.AddFunc("reportInt", &TestReportInt) && ok;
  ok = runner.AddFunc("reportBool", &TestReportBool) && ok;
  ok = runner.AddFunc("reportReal", &TestReportReal) && ok;
  return ok;
}

// Wires ScriptHost::SetActiveEditor's callback-based context to a plain
// Buffer for tests, without needing a full Editor (LspService,
// ResourcePack, etc.). apply_edits mimics Editor's real
// _EdPerformEdit — Buffer::Remove then Buffer::Insert, moving the
// cursor to the edit's end — closely enough to exercise the same
// contract real plugin scripts rely on (e.g. reading the cursor right
// after a mutation sees the new position).
struct TestEditorFixture {
  Buffer *buf;
  BufferCurs cursor_a;
  BufferCurs cursor_b;
  std::string file_path = "";
  std::string language = "";
  bool is_dirty = false;
  bool saved = false;
};

void SetActiveTestEditor(TestEditorFixture &fx)
{
  ScriptHost::SetActiveEditor(fx.buf,
    [&fx] { return fx.cursor_a; },
    [&fx] { return fx.cursor_b; },
    [&fx](std::vector<ScriptHost::BufferEdit> edits) {
      for (auto &e : edits) {
        BufferCurs cur = Buffer::CursorsEqual(e.from, e.to) ? e.from : fx.buf->Remove({e.from, e.to});
        if (!e.new_text.empty()) cur = fx.buf->Insert(cur, e.new_text);
        fx.cursor_a = fx.cursor_b = cur;
      }
    },
    [&fx] { return fx.file_path; },
    [&fx] { return fx.language; },
    [&fx] { return fx.is_dirty; },
    [&fx] { fx.saved = true; fx.is_dirty = false; return true; },
    [&fx](BufferCurs a, BufferCurs b) {
      fx.cursor_b = a;
      fx.cursor_a = b;
    });
}
} // namespace

void test_umka_editor_module_reads_buffer()
{
  Buffer buf;
  buf.Insert({0, 0}, "hello world\nsecond line\nthird");
  TestEditorFixture fx{&buf, {0, 5}, {0, 5}}; // cursor on line 0, col 5, no selection
  SetActiveTestEditor(fx);

  UmkaRunner runner;
  std::string script = R"(
import (
  "editor.um"
  "report.um"
)

fn run*() {
  report::reportStr(editor::getText())
  report::reportInt(editor::getLineCount())
  report::reportStr(editor::getLine(1))
  report::reportInt(editor::getCursorLine())
  report::reportInt(editor::getCursorCol())
  report::reportBool(editor::hasSelection())
}
)";

  assert(runner.Init("main.um", script));
  assert(UmkaHostApi::RegisterEditorModule(runner));
  assert(RegisterTestReportModule(runner));
  assert(runner.Compile());

  g_test_log.clear();
  assert(runner.CallEntry("run"));
  ScriptHost::SetActiveEditor(nullptr, {}, {}, {}); // don't leak state into other tests

  assert(g_test_log.size() == 6);
  assert(g_test_log[0] == "hello world\nsecond line\nthird");
  assert(g_test_log[1] == "3");
  assert(g_test_log[2] == "second line");
  assert(g_test_log[3] == "0");
  assert(g_test_log[4] == "5");
  assert(g_test_log[5] == "false");
}

void test_umka_editor_module_reads_selection()
{
  Buffer buf;
  buf.Insert({0, 0}, "hello world");
  // Selection from col 6 to col 11 ("world"), anchor after the moving end
  // to also prove getSelectionText() normalizes ordering.
  TestEditorFixture fx{&buf, BufferCurs{0, 11}, BufferCurs{0, 6}};
  SetActiveTestEditor(fx);

  UmkaRunner runner;
  std::string script = R"(
import (
  "editor.um"
  "report.um"
)

fn run*() {
  report::reportBool(editor::hasSelection())
  report::reportStr(editor::getSelectionText())
}
)";

  assert(runner.Init("main.um", script));
  assert(UmkaHostApi::RegisterEditorModule(runner));
  assert(RegisterTestReportModule(runner));
  assert(runner.Compile());

  g_test_log.clear();
  assert(runner.CallEntry("run"));
  ScriptHost::SetActiveEditor(nullptr, {}, {}, {});

  assert(g_test_log.size() == 2);
  assert(g_test_log[0] == "true");
  assert(g_test_log[1] == "world");
}

// The bundled sort-lines plugin, as the command runs it.
void test_sort_lines_plugin_sorts_selection()
{
  Buffer buf;
  buf.Insert({0, 0}, "int x;\ncherry\napple\nbanana\n");
  TestEditorFixture fx{&buf, {3, 6}, {1, 0}}; // "cherry" .. "banana", dragged down
  SetActiveTestEditor(fx);

  auto script = FS::ReadRawFileString("extensions/sort-lines/main.um");
  assert(script.has_value());
  UmkaRunner runner;
  assert(runner.Init("main.um", *script));
  assert(UmkaHostApi::RegisterCommandsModule(runner));
  assert(UmkaHostApi::RegisterEditorModule(runner));
  assert(runner.Compile());
  assert(runner.CallEntry("sortSelection"));
  ScriptHost::SetActiveEditor(nullptr, {}, {}, {});

  std::string text = buf.GetRange(buf.GetWholeRange());
  assert(text == "int x;\napple\nbanana\ncherry\n");
}
REGISTER_TEST(test_sort_lines_plugin_sorts_selection);

void test_umka_editor_module_degrades_with_no_active_buffer()
{
  ScriptHost::SetActiveEditor(nullptr, {}, {}, {}); // explicit: no editor focused

  UmkaRunner runner;
  std::string script = R"(
import (
  "editor.um"
  "report.um"
)

fn run*() {
  report::reportStr(editor::getText())
  report::reportInt(editor::getLineCount())
  report::reportStr(editor::getLine(0))
  report::reportBool(editor::hasSelection())
  report::reportStr(editor::getSelectionText())
  report::reportBool(editor::insertText(0, 0, "x"))
  report::reportBool(editor::remove(0, 0, 0, 1))
  report::reportBool(editor::replaceSelection("y"))
}
)";

  assert(runner.Init("main.um", script));
  assert(UmkaHostApi::RegisterEditorModule(runner));
  assert(RegisterTestReportModule(runner));
  assert(runner.Compile());

  g_test_log.clear();
  assert(runner.CallEntry("run"));

  assert(g_test_log.size() == 8);
  assert(g_test_log[0] == "");
  assert(g_test_log[1] == "0");
  assert(g_test_log[2] == "");
  assert(g_test_log[3] == "false");
  assert(g_test_log[4] == "");
  assert(g_test_log[5] == "false"); // insertText: no-op, no active editor
  assert(g_test_log[6] == "false"); // remove: no-op
  assert(g_test_log[7] == "false"); // replaceSelection: no-op
}

void test_umka_editor_module_inserts_and_removes_text()
{
  Buffer buf;
  buf.Insert({0, 0}, "hello world");
  TestEditorFixture fx{&buf, {0, 0}, {0, 0}};
  SetActiveTestEditor(fx);

  UmkaRunner runner;
  std::string script = R"(
import (
  "editor.um"
  "report.um"
)

fn run*() {
  report::reportBool(editor::insertText(0, 5, ","))
  report::reportStr(editor::getText())
  report::reportBool(editor::remove(0, 0, 0, 6))
  report::reportStr(editor::getText())
}
)";

  assert(runner.Init("main.um", script));
  assert(UmkaHostApi::RegisterEditorModule(runner));
  assert(RegisterTestReportModule(runner));
  assert(runner.Compile());

  g_test_log.clear();
  assert(runner.CallEntry("run"));
  ScriptHost::SetActiveEditor(nullptr, {}, {}, {});

  assert(g_test_log.size() == 4);
  assert(g_test_log[0] == "true");
  assert(g_test_log[1] == "hello, world");
  assert(g_test_log[2] == "true");
  assert(g_test_log[3] == " world"); // removed "hello," (cols 0..6), leaving the space before "world"
}

void test_umka_editor_module_insert_then_read_cursor_sees_live_position()
{
  // Proves cursor/selection reads are live (re-fetched from the real
  // editor state each call), not a stale snapshot taken once per
  // command: after insertText moves the cursor, getCursorLine/Col must
  // reflect that new position within the same script invocation.
  Buffer buf;
  buf.Insert({0, 0}, "");
  TestEditorFixture fx{&buf, {0, 0}, {0, 0}};
  SetActiveTestEditor(fx);

  UmkaRunner runner;
  std::string script = R"(
import (
  "editor.um"
  "report.um"
)

fn run*() {
  editor::insertText(0, 0, "hello")
  report::reportInt(editor::getCursorLine())
  report::reportInt(editor::getCursorCol())
}
)";

  assert(runner.Init("main.um", script));
  assert(UmkaHostApi::RegisterEditorModule(runner));
  assert(RegisterTestReportModule(runner));
  assert(runner.Compile());

  g_test_log.clear();
  assert(runner.CallEntry("run"));
  ScriptHost::SetActiveEditor(nullptr, {}, {}, {});

  assert(g_test_log.size() == 2);
  assert(g_test_log[0] == "0");
  assert(g_test_log[1] == "5"); // cursor moved to just after "hello"
}

void test_umka_editor_module_replaces_selection()
{
  Buffer buf;
  buf.Insert({0, 0}, "hello world");
  // Selection covering "world" (cols 6..11).
  TestEditorFixture fx{&buf, {0, 6}, {0, 11}};
  SetActiveTestEditor(fx);

  UmkaRunner runner;
  std::string script = R"(
import (
  "editor.um"
  "report.um"
)

fn run*() {
  report::reportBool(editor::replaceSelection("umka"))
  report::reportStr(editor::getText())
}
)";

  assert(runner.Init("main.um", script));
  assert(UmkaHostApi::RegisterEditorModule(runner));
  assert(RegisterTestReportModule(runner));
  assert(runner.Compile());

  g_test_log.clear();
  assert(runner.CallEntry("run"));
  ScriptHost::SetActiveEditor(nullptr, {}, {}, {});

  assert(g_test_log.size() == 2);
  assert(g_test_log[0] == "true");
  assert(g_test_log[1] == "hello umka");
}

void test_umka_editor_module_replace_selection_noop_without_selection()
{
  Buffer buf;
  buf.Insert({0, 0}, "hello world");
  TestEditorFixture fx{&buf, {0, 3}, {0, 3}}; // no selection (cursor_a == cursor_b)
  SetActiveTestEditor(fx);

  UmkaRunner runner;
  std::string script = R"(
import (
  "editor.um"
  "report.um"
)

fn run*() {
  report::reportBool(editor::replaceSelection("umka"))
  report::reportStr(editor::getText())
}
)";

  assert(runner.Init("main.um", script));
  assert(UmkaHostApi::RegisterEditorModule(runner));
  assert(RegisterTestReportModule(runner));
  assert(runner.Compile());

  g_test_log.clear();
  assert(runner.CallEntry("run"));
  ScriptHost::SetActiveEditor(nullptr, {}, {}, {});

  assert(g_test_log.size() == 2);
  assert(g_test_log[0] == "false");
  assert(g_test_log[1] == "hello world"); // unchanged
}

void test_umka_runner_call_entry_with_str_args()
{
  UmkaRunner runner;
  std::string script = R"(
import "report.um"

fn onResult*(id: str, value: str) {
  report::reportStr(id)
  report::reportStr(value)
}
)";
  assert(runner.Init("main.um", script));
  assert(runner.AddModule("report.um", "fn reportStr*(s: str)\n"));
  assert(runner.AddFunc("reportStr", &TestReportStr));
  assert(runner.Compile());

  g_test_log.clear();
  assert(runner.CallEntryWithStrArgs("onResult", {"btn_ok", "hello"}));
  assert(g_test_log.size() == 2);
  assert(g_test_log[0] == "btn_ok");
  assert(g_test_log[1] == "hello");
}

void test_umka_runner_call_entry_with_str_args_rejects_arity_mismatch()
{
  UmkaRunner runner;
  assert(runner.Init("main.um", "fn onResult*(id: str, value: str) {}\n"));
  assert(runner.Compile());

  assert(!runner.CallEntryWithStrArgs("onResult", {"only_one"}));
  assert(!runner.last_error.empty());

  assert(!runner.CallEntryWithStrArgs("onResult", {"a", "b", "c"}));
  assert(!runner.last_error.empty());
}

void test_umka_ui_module_builds_and_shows_widget_tree()
{
  UmkaRunner runner;
  std::string script = R"(
import "ui.um"

fn run*() {
  modal := ui::newModal("confirm")
  ui::addChild(modal, ui::newText("Are you sure?"))
  btn := ui::newButton("yes", "Yes")
  ui::addChild(modal, btn)
  ui::addChild(modal, ui::newMarkdown("# Notes\n\nSee **this**."))
  ui::showModal(modal, "onConfirmResult")
}
)";
  assert(runner.Init("main.um", script));
  assert(UmkaHostApi::RegisterUiModule(runner));
  assert(runner.Compile());

  bool shown = false;
  DeclarativeWidget captured_widget;
  std::string captured_on_result;

  // Never dereferenced by UmkaHostApi (only forwarded opaquely to the
  // callback below, which also doesn't touch it) — a real RedactorWindow
  // isn't needed to exercise this.
  RedactorWindow *fake_window = reinterpret_cast<RedactorWindow *>(0x1);

  ScriptHost::SetActiveWindow(fake_window,
    [&](RedactorWindow *, DeclarativeWidget w, WeakRef<UmkaRunner>, std::string on_result) {
      shown = true;
      captured_widget = std::move(w);
      captured_on_result = std::move(on_result);
    },
    [](RedactorWindow *) {},
    {}, {});

  assert(runner.CallEntry("run"));
  ScriptHost::SetActiveWindow(nullptr, {}, {}, {}, {});

  assert(shown);
  assert(captured_on_result == "onConfirmResult");
  assert(captured_widget.kind == WidgetKind::MODAL);
  assert(captured_widget.id == "confirm");
  assert(captured_widget.children.size() == 3);
  assert(captured_widget.children[0].kind == WidgetKind::TEXT);
  assert(captured_widget.children[0].text == "Are you sure?");
  assert(captured_widget.children[1].kind == WidgetKind::BUTTON);
  assert(captured_widget.children[1].id == "yes");
  assert(captured_widget.children[1].text == "Yes");
  assert(captured_widget.children[2].kind == WidgetKind::MARKDOWN);
  assert(captured_widget.children[2].text == "# Notes\n\nSee **this**.");
}

void test_umka_ui_module_degrades_with_no_active_window()
{
  ScriptHost::SetActiveWindow(nullptr, {}, {}, {}, {}); // explicit: no window focused

  UmkaRunner runner;
  std::string script = R"(
import (
  "ui.um"
  "report.um"
)

fn run*() {
  m := ui::newModal("m")
  report::reportBool(ui::showModal(m, "onResult"))
}
)";
  assert(runner.Init("main.um", script));
  assert(UmkaHostApi::RegisterUiModule(runner));
  assert(RegisterTestReportModule(runner));
  assert(runner.Compile());

  g_test_log.clear();
  assert(runner.CallEntry("run"));

  assert(g_test_log.size() == 1);
  assert(g_test_log[0] == "false");
}

void test_umka_ui_module_zoom_functions()
{
  UmkaRunner runner;
  std::string script = R"(
import (
  "ui.um"
  "report.um"
)

fn testZoom*() {
  report::reportBool(ui::setZoom("terminal", 1.5))
  report::reportReal(ui::getZoom("terminal"))
  report::reportBool(ui::zoomIn("filetree"))
  report::reportReal(ui::getZoom("filetree"))
  report::reportBool(ui::zoomOut("editor"))
  report::reportReal(ui::getZoom("editor"))
  report::reportBool(ui::zoomReset("terminal"))
  report::reportReal(ui::getZoom("terminal"))
}
)";
  g_test_log.clear();
  assert(runner.Init("main.um", script));
  assert(UmkaHostApi::RegisterUiModule(runner));
  assert(RegisterTestReportModule(runner));
  assert(runner.Compile());

  std::unordered_map<std::string, double> zooms = {
    {"terminal", 1.0},
    {"filetree", 1.2},
    {"editor", 1.0}
  };

  RedactorWindow *fake_window = reinterpret_cast<RedactorWindow *>(0x1);
  ScriptHost::SetActiveWindow(fake_window,
    {}, {}, {}, {},
    [&](RedactorWindow *, std::string target) -> double {
      return zooms[target];
    },
    [&](RedactorWindow *, std::string target, double factor) -> bool {
      zooms[target] = factor;
      return true;
    });

  assert(runner.CallEntry("testZoom"));
  ScriptHost::SetActiveWindow(nullptr, {}, {}, {}, {});

  assert(g_test_log.size() == 8);
  assert(g_test_log[0] == "true");
  assert(std::abs(std::stod(g_test_log[1]) - 1.5) < 0.001);
  assert(g_test_log[2] == "true");
  assert(std::abs(std::stod(g_test_log[3]) - 1.3) < 0.001);
  assert(g_test_log[4] == "true");
  assert(std::abs(std::stod(g_test_log[5]) - 0.9) < 0.001);
  assert(g_test_log[6] == "true");
  assert(std::abs(std::stod(g_test_log[7]) - 1.0) < 0.001);
}

void test_umka_ui_module_zoom_degrades_with_no_active_window()
{
  ScriptHost::SetActiveWindow(nullptr, {}, {}, {}, {});

  UmkaRunner runner;
  std::string script = R"(
import (
  "ui.um"
  "report.um"
)

fn testZoomNoWindow*() {
  report::reportReal(ui::getZoom("terminal"))
  report::reportBool(ui::setZoom("terminal", 1.5))
  report::reportBool(ui::zoomIn("terminal"))
  report::reportBool(ui::zoomOut("terminal"))
  report::reportBool(ui::zoomReset("terminal"))
}
)";
  g_test_log.clear();
  assert(runner.Init("main.um", script));
  assert(UmkaHostApi::RegisterUiModule(runner));
  assert(RegisterTestReportModule(runner));
  assert(runner.Compile());

  assert(runner.CallEntry("testZoomNoWindow"));
  assert(g_test_log.size() == 5);
  assert(std::abs(std::stod(g_test_log[0]) - 1.0) < 0.001);
  assert(g_test_log[1] == "false");
  assert(g_test_log[2] == "false");
  assert(g_test_log[3] == "false");
  assert(g_test_log[4] == "false");
}

void test_ext_host_dispatch_plugin_modal_result()
{
  auto runner = RefCnt<UmkaRunner>::Make();
  std::string script = R"(
import "report.um"

fn onConfirm*(id: str, value: str) {
  report::reportStr(id)
  report::reportStr(value)
}
)";
  assert(runner->Init("main.um", script));
  assert(runner->AddModule("report.um", "fn reportStr*(s: str)\n"));
  assert(runner->AddFunc("reportStr", &TestReportStr));
  assert(runner->Compile());

  ExtHost host;
  g_test_log.clear();
  host.DispatchPluginModalResult(nullptr, runner, "onConfirm", "yes_btn", "Yes");

  assert(g_test_log.size() == 2);
  assert(g_test_log[0] == "yes_btn");
  assert(g_test_log[1] == "Yes");
}

void test_ext_host_dispatch_plugin_modal_result_expired_runner_is_noop()
{
  WeakRef<UmkaRunner> expired;
  {
    auto runner = RefCnt<UmkaRunner>::Make();
    assert(runner->Init("main.um", "fn f*() {}\n"));
    expired = runner;
  } // runner destroyed here — expired.Lock() now returns an empty RefCnt

  ExtHost host;
  // Must not crash; there's nothing to assert beyond that.
  host.DispatchPluginModalResult(nullptr, expired, "onConfirm", "id", "value");
}

void test_shipped_example_plugins_load_and_run()
{
  // Regression test for the example plugins actually shipped in
  // extensions/ (not a copy — this loads the real files), so a future
  // API change that silently breaks them gets caught here instead of by
  // a community member opening the repo.
  std::filesystem::path extensions_dir = std::filesystem::path(__FILE__).parent_path().parent_path() / "extensions";
  assert(std::filesystem::exists(extensions_dir / "sort-lines" / "main.um"));
  assert(std::filesystem::exists(extensions_dir / "comment-toggle" / "main.um"));
  assert(std::filesystem::exists(extensions_dir / "sort-lines-lua" / "main.lua"));
  assert(std::filesystem::exists(extensions_dir / "comment-toggle-lua" / "main.lua"));

  ExtHost host;
  // Off by default: turned on as a user would.
  for (const char *name : {"sort-lines-lua", "comment-toggle-lua", "zoom"}) host.enabled_overrides[name] = true;
  host.LoadDirectory(extensions_dir.string());

  // sort-lines: select all three lines, sort ascending.
  Buffer sort_buf;
  sort_buf.Insert({0, 0}, "banana\napple\ncherry");
  TestEditorFixture sort_fx{&sort_buf, {0, 0}, sort_buf.GetEndCursor()};
  SetActiveTestEditor(sort_fx);
  assert(host.ExecuteCommand("sortLines.sortSelection"));
  ScriptHost::SetActiveEditor(nullptr, {}, {}, {});
  assert(sort_buf.GetRange(sort_buf.GetWholeRange()) == "apple\nbanana\ncherry");

  // comment-toggle: cursor on the only line, no selection needed.
  Buffer comment_buf;
  comment_buf.Insert({0, 0}, "hello world");
  TestEditorFixture comment_fx{&comment_buf, {0, 0}, {0, 0}};
  SetActiveTestEditor(comment_fx);
  assert(host.ExecuteCommand("commentToggle.toggle"));
  ScriptHost::SetActiveEditor(nullptr, {}, {}, {});
  assert(comment_buf.GetRange(comment_buf.GetWholeRange()) == "// hello world");

  // The Lua ports, with the same inputs.
  Buffer lua_sort_buf;
  lua_sort_buf.Insert({0, 0}, "banana\napple\ncherry");
  TestEditorFixture lua_sort_fx{&lua_sort_buf, {0, 0}, lua_sort_buf.GetEndCursor()};
  SetActiveTestEditor(lua_sort_fx);
  assert(host.ExecuteCommand("sortLinesLua.sortSelection"));
  ScriptHost::SetActiveEditor(nullptr, {}, {}, {});
  assert(lua_sort_buf.GetRange(lua_sort_buf.GetWholeRange()) == "apple\nbanana\ncherry");

  Buffer lua_comment_buf;
  lua_comment_buf.Insert({0, 0}, "  hello world");
  TestEditorFixture lua_comment_fx{&lua_comment_buf, {0, 0}, {0, 0}};
  SetActiveTestEditor(lua_comment_fx);
  assert(host.ExecuteCommand("commentToggleLua.toggle"));
  assert(lua_comment_buf.GetRange(lua_comment_buf.GetWholeRange()) == "  // hello world");
  assert(host.ExecuteCommand("commentToggleLua.toggle"));
  ScriptHost::SetActiveEditor(nullptr, {}, {}, {});
  assert(lua_comment_buf.GetRange(lua_comment_buf.GetWholeRange()) == "  hello world");

  // hello-world: notifyInfo is a headless-safe no-op without a toast sink, so it runs with no editor set.
  assert(host.ExecuteCommand("helloWorld.sayHello"));

  // zoom plugin: check independent zoom commands execute and affect zoom values
  assert(std::filesystem::exists(extensions_dir / "zoom" / "main.um"));
  std::unordered_map<std::string, double> zoom_state = {
    {"filetree", 1.0},
    {"terminal", 1.0},
    {"editor", 1.0}
  };
  host.get_zoom_fn = [&](RedactorWindow *, std::string target) -> double {
    auto it = zoom_state.find(target);
    return it != zoom_state.end() ? it->second : 1.0;
  };
  host.set_zoom_fn = [&](RedactorWindow *, std::string target, double factor) -> bool {
    zoom_state[target] = factor;
    return true;
  };
  RedactorWindow *fake_win = reinterpret_cast<RedactorWindow *>(0x1);
  ScriptHost::SetActiveWindow(fake_win, {}, {}, {}, {}, host.get_zoom_fn, host.set_zoom_fn);

  assert(host.ExecuteCommand("zoom.fileTreeIn"));
  assert(std::abs(zoom_state["filetree"] - 1.1) < 0.001);

  assert(host.ExecuteCommand("zoom.terminalIn"));
  assert(std::abs(zoom_state["terminal"] - 1.1) < 0.001);

  assert(host.ExecuteCommand("zoom.fileTreeReset"));
  assert(std::abs(zoom_state["filetree"] - 1.0) < 0.001);

  ScriptHost::SetActiveWindow(nullptr, {}, {}, {}, {});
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
      "import (\n"
      "  \"commands.um\"\n"
      "  \"editor.um\"\n"
      ")\n\n"
      "fn shout(s: str): str {\n"
      "  return s + \"!!!\"\n"
      "}\n\n"
      "fn sayHello*() {\n"
      "  commands::logMessage(shout(\"hello from disk\"))\n"
      // No get_active_editor callback is wired in this test, so this
      // proves the whole load path (LoadDirectory -> real compile of a
      // script that imports editor.um -> ExecuteCommand) degrades to an
      // empty buffer rather than crashing when nothing sets one.
      "  commands::logMessage(\"buffer text was: [\" + editor::getText() + \"]\")\n"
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

void test_lua_runner_compiles_and_runs_real_code()
{
  LuaRunner runner;
  assert(runner.Init("test-sum"));
  assert(runner.RegisterHostModules());
  std::string script = R"(
    function compute()
      local total = 0
      for i = 1, 10 do
        total = total + i
      end
      return total
    end
  )";
  assert(runner.LoadScript("main.lua", script));
  assert(runner.CallEntry("compute"));
}

void test_lua_runner_reports_syntax_and_missing_entry()
{
  LuaRunner runner;
  assert(runner.Init("test-err"));
  // Invalid Lua syntax
  assert(!runner.LoadScript("broken.lua", "function broken( end"));
  assert(!runner.last_error.empty());

  LuaRunner runner2;
  assert(runner2.Init("test-missing"));
  assert(runner2.LoadScript("ok.lua", "function valid() end"));
  assert(!runner2.CallEntry("nonExistent"));
  assert(!runner2.last_error.empty());
}

void test_lua_sandbox_hides_the_system()
{
  LuaRunner runner;
  assert(runner.Init("sandbox"));
  assert(runner.RegisterHostModules());
  assert(runner.LoadScript("check.lua", R"(
    function checks()
      assert(io == nil and debug == nil, "io/debug are closed")
      assert(dofile == nil and loadfile == nil, "no file loading")
      assert(os.execute == nil and os.remove == nil and os.getenv == nil and os.exit == nil)
      assert(type(os.time()) == "number" and type(os.clock()) == "number")
      assert(package.loadlib == nil and package.path == "" and package.cpath == "")
      assert(not pcall(require, "io"), "require finds no libraries")
      assert(not pcall(require, "no.such.module"))
      assert(require("redactor.editor") ~= nil, "host modules still load")
      assert(load("return 1 + 1")() == 2)
      assert(load(string.dump(function() end), "bytecode", "b") == nil, "bytecode is refused")
      assert(string.upper("abc") == "ABC" and table.concat({"a", "b"}) == "ab" and math.max(1, 2) == 2)
    end
  )"));
  assert(runner.CallEntry("checks"));
}

void test_lua_runaway_script_is_stopped()
{
  LuaRunner runner;
  assert(runner.Init("runaway"));
  runner.max_script_ms = 50;
  assert(runner.LoadScript("spin.lua", R"(
    function spin() while true do end end
    function quick() return 1 end
  )"));
  assert(!runner.CallEntry("spin"));
  assert(runner.last_error.find("ran for more than") != std::string::npos);
  // The clock restarts with every call, and the state is still usable.
  assert(runner.CallEntry("quick"));

  // Also while the script loads.
  LuaRunner top_level;
  assert(top_level.Init("runaway-load"));
  top_level.max_script_ms = 50;
  assert(!top_level.LoadScript("loop.lua", "while true do end"));
  assert(top_level.last_error.find("ran for more than") != std::string::npos);
}

void test_lua_editor_module_reads_and_edits()
{
  Buffer buffer;
  buffer.lines.clear();
  buffer.lines.push_back({.data = "hello world"});
  buffer.lines.push_back({.data = "second line"});

  BufferCurs cur_a{0, 6};
  BufferCurs cur_b{0, 11}; // "world" selected

  std::vector<ScriptHost::BufferEdit> applied;
  ScriptHost::SetActiveEditor(&buffer,
      [&] { return cur_a; },
      [&] { return cur_b; },
      [&](std::vector<ScriptHost::BufferEdit> edits) {
        applied = edits;
      });

  LuaRunner runner;
  assert(runner.Init("editor-test"));
  assert(runner.RegisterHostModules());

  std::string script = R"(
    local editor = require("redactor.editor")
    local commands = require("redactor.commands")

    function testEditor()
      commands.logMessage("testing editor module")
      assert(editor.getLineCount() == 2)
      assert(editor.getLine(0) == "hello world")
      assert(editor.hasSelection() == true)
      assert(editor.getSelectionText() == "world")
      assert(editor.getCursorLine() == 0)
      assert(editor.getCursorCol() == 6)

      editor.replaceSelection("Redactor")
      editor.insertText(1, 0, "inserted: ")
    end
  )";

  assert(runner.LoadScript("main.lua", script));
  assert(runner.CallEntry("testEditor"));

  ScriptHost::SetActiveEditor(nullptr, {}, {}, {});
  assert(applied.size() > 0);
}

#if REDACTOR_QUICKJS
void test_quickjs_editor_module_reads_and_edits()
{
  Buffer buf;
  buf.Insert({0, 0}, "hello world\nsecond line");
  TestEditorFixture fx{&buf, {0, 6}, {0, 11}}; // "world" selected
  fx.file_path = "notes.txt";
  fx.language = "plaintext";
  fx.is_dirty = true;
  SetActiveTestEditor(fx);

  QuickJsRunner runner;
  assert(runner.Init("quickjs-editor"));
  assert(runner.RegisterHostModules());
  assert(runner.LoadScript("main.js", R"(
    var e = redactor.editor;
    var out = [];
    out.push(e.getLineCount());
    out.push(e.getLine(0));
    out.push(e.getLine(9));
    out.push(e.hasSelection());
    out.push(e.getSelectionText());
    out.push(e.getCursorLine());
    out.push(e.getCursorCol());
    out.push(e.replaceSelection("Redactor"));
    out.push(e.getText());
    out.push(e.getCursorCol());
    out.push(e.insertText(1, 0, "inserted: "));
    out.push(e.getLine(1));
    out.push(e.getCursorLine());
    out.push(e.getCursorCol());
    out.push(e.remove(1, 0, 1, 10));
    out.push(e.getLine(1));
    out.push(e.setSelection(0, 0, 0, 5));
    out.push(e.getSelectionText());
    out.push(e.setCursor(1, 3));
    out.push(e.hasSelection());
    out.push(e.isDirty());
    out.push(e.save());
    out.push(e.isDirty());
    out.push(e.getFilePath());
    out.push(e.getLanguage());
    result = out.join("|");
  )"));
  ScriptHost::SetActiveEditor(nullptr, {}, {}, {});

  assert(runner.GetGlobalString("result") ==
    "2|hello world||true|world|0|6|true|hello Redactor\nsecond line|14|true|"
    "inserted: second line|1|10|true|second line|true|hello|true|false|true|true|false|notes.txt|plaintext");
  assert(fx.saved);
}

void test_quickjs_host_api_degrades_and_checks_arguments()
{
  QuickJsRunner unready;
  assert(!unready.RegisterHostModules());

  // No focused editor: reads give empty/zero/false, edits are no-ops.
  ScriptHost::SetActiveEditor(nullptr, {}, {}, {});
  QuickJsRunner runner;
  assert(runner.Init("quickjs-degrade"));
  assert(runner.RegisterHostModules());
  assert(runner.LoadScript("main.js", R"(
    var e = redactor.editor;
    var checks = [
      e.getLineCount() === 0, e.getText() === "", e.getLine(0) === "",
      e.getCursorLine() === 0, e.getCursorCol() === 0, !e.hasSelection(),
      e.getSelectionText() === "", !e.insertText(0, 0, "x"), !e.remove(0, 0, 0, 1),
      !e.replaceSelection("x"), !e.save(), !e.isDirty(), e.getFilePath() === "",
      e.getLanguage() === "", !e.setCursor(0, 0)
    ];
    result = checks.every(c => c) ? "ok" : "bad " + checks.indexOf(false);
  )"));
  assert(runner.GetGlobalString("result") == "ok");

  // Host calls with a missing or non-integer argument throw instead of guessing.
  assert(runner.LoadScript("args.js", R"(
    var threw = [];
    function attempt(f) { try { f(); threw.push("no"); } catch (err) { threw.push("yes"); } }
    attempt(() => redactor.editor.getLine("x"));
    attempt(() => redactor.editor.getLine());
    attempt(() => redactor.editor.insertText(1.5, 0, "x"));
    attempt(() => redactor.editor.insertText(0, 0));
    attempt(() => redactor.commands.notifyInfo());
    result = threw.join(",");
  )"));
  assert(runner.GetGlobalString("result") == "yes,yes,yes,yes,no");

  // Notifications reach the toast hook; with no hook (headless) they only log.
  std::vector<std::string> notified;
  ExtNotify::GetHook() = [&notified](ExtNotify::Level level, const std::string &title, const std::string &message) {
    notified.push_back(std::to_string((int)level) + "|" + title + "|" + message);
  };
  assert(runner.LoadScript("commands.js", R"(
    redactor.commands.logMessage("hi");
    redactor.commands.logMessage();
    redactor.commands.notifyInfo("Saved", "all files");
    redactor.commands.notifyWarning("Slow", "still running");
    redactor.commands.notifyError("Failed", "boom");
  )"));
  ExtNotify::GetHook() = {};
  assert(notified.size() == 3);
  assert(notified[0] == "0|Saved|all files");
  assert(notified[1] == "1|Slow|still running");
  assert(notified[2] == "2|Failed|boom");
}
#endif

void test_lua_ui_module_widgets_and_zoom()
{
  LuaRunner runner;
  assert(runner.Init("ui-test"));
  assert(runner.RegisterHostModules());

  std::string script = R"(
    local ui = require("redactor.ui")

    function testUi()
      local m = ui.newModal("myModal")
      local row = ui.newRow()
      local t = ui.newText("Welcome to Redactor")
      local b = ui.newButton("btn1", "Click Me")
      ui.addChild(row, t)
      ui.addChild(row, b)
      ui.addChild(m, row)

      assert(ui.getZoom("global") == 1.0)
    end
  )";

  assert(runner.LoadScript("main.lua", script));
  assert(runner.CallEntry("testUi"));
}

void test_lua_plugin_end_to_end_from_disk()
{
  std::filesystem::path root = std::filesystem::temp_directory_path() / "redactor_test_lua_e2e";
  std::filesystem::remove_all(root);
  std::filesystem::create_directories(root / "my-lua-plugin");

  {
    std::ofstream toml(root / "my-lua-plugin" / "plugin.toml");
    toml << "[plugin]\n"
            "name = \"my-lua-plugin\"\n"
            "version = \"1.0.0\"\n"
            "main = \"main.lua\"\n\n"
            "[[commands]]\n"
            "id = \"myLua.reverse\"\n"
            "title = \"Reverse Selection\"\n"
            "category = \"Text\"\n"
            "entry = \"reverseSelection\"\n";
  }

  {
    std::ofstream script(root / "my-lua-plugin" / "main.lua");
    script << R"(
      local editor = require("redactor.editor")
      local commands = require("redactor.commands")

      function reverseSelection()
        if editor.hasSelection() then
          local text = editor.getSelectionText()
          local rev = string.reverse(text)
          editor.replaceSelection(rev)
          commands.notifyInfo("Reversed", rev)
        end
      end
    )";
  }

  Buffer buffer;
  buffer.lines.clear();
  buffer.lines.push_back({.data = "abcdef"});
  BufferCurs cur_a{0, 0};
  BufferCurs cur_b{0, 6}; // "abcdef" selected

  std::string replaced_text;
  ExtHost host;
  CommandRegistry registry;

  host.get_active_editor = nullptr;
  ScriptHost::SetActiveEditor(&buffer,
      [&] { return cur_a; },
      [&] { return cur_b; },
      [&](std::vector<ScriptHost::BufferEdit> edits) {
        if (!edits.empty()) replaced_text = edits[0].new_text;
      });

  host.LoadDirectoryWithRegistry(root.string(), &registry);

  std::string notified;
  ExtNotify::GetHook() = [&](ExtNotify::Level level, const std::string &title, const std::string &message) {
    if (level == ExtNotify::Level::INFO) notified = title + "|" + message;
  };
  assert(host.ExecuteCommand("myLua.reverse"));
  ExtNotify::GetHook() = {};
  assert(replaced_text == "fedcba");
  assert(notified == "Reversed|fedcba"); // Lua's notifyInfo reaches the hook too

  ScriptHost::SetActiveEditor(nullptr, {}, {}, {});
  std::filesystem::remove_all(root);
}

void test_lua_plugin_hot_reload()
{
  std::filesystem::path root = std::filesystem::temp_directory_path() / "redactor_test_lua_reload";
  std::filesystem::remove_all(root);
  std::filesystem::create_directories(root / "reload-lua");

  std::filesystem::path toml_path = root / "reload-lua" / "plugin.toml";
  std::filesystem::path script_path = root / "reload-lua" / "main.lua";

  {
    std::ofstream toml(toml_path);
    toml << "[plugin]\n"
            "name = \"reload-lua\"\n"
            "version = \"1.0.0\"\n"
            "main = \"main.lua\"\n\n"
            "[[commands]]\n"
            "id = \"reloadLua.run\"\n"
            "title = \"Run\"\n"
            "entry = \"run\"\n";
  }

  {
    std::ofstream script(script_path);
    script << R"(
      local editor = require("redactor.editor")
      function run()
        editor.replaceSelection("v1")
      end
    )";
  }

  Buffer buffer;
  buffer.lines.clear();
  buffer.lines.push_back({.data = "initial"});
  BufferCurs cur_a{0, 0};
  BufferCurs cur_b{0, 7};

  std::string result_text;
  ScriptHost::SetActiveEditor(&buffer,
      [&] { return cur_a; },
      [&] { return cur_b; },
      [&](std::vector<ScriptHost::BufferEdit> edits) {
        if (!edits.empty()) result_text = edits[0].new_text;
      });

  ExtHost host;
  host.LoadDirectory(root.string());
  assert(host.ExecuteCommand("reloadLua.run"));
  assert(result_text == "v1");

  // Update script on disk
  {
    std::ofstream script(script_path);
    script << R"(
      local editor = require("redactor.editor")
      function run()
        editor.replaceSelection("v2_reloaded")
      end
    )";
  }
  std::filesystem::last_write_time(script_path,
    std::filesystem::file_time_type::clock::now() + std::chrono::seconds(2));

  host.PollForChanges();
  assert(host.ExecuteCommand("reloadLua.run"));
  assert(result_text == "v2_reloaded");

  ScriptHost::SetActiveEditor(nullptr, {}, {}, {});
  std::filesystem::remove_all(root);
}

#if REDACTOR_QUICKJS
static void WriteJsPlugin(const std::filesystem::path &dir, const std::string &name,
    const std::string &toml_extra, const std::string &script)
{
  std::filesystem::create_directories(dir);
  {
    std::ofstream toml(dir / "plugin.toml");
    toml << "[plugin]\n"
            "name = \"" << name << "\"\n"
            "version = \"1.0.0\"\n"
            "main = \"main.js\"\n" << toml_extra << "\n"
            "[[commands]]\n"
            "id = \"" << name << ".mark\"\n"
            "title = \"Mark\"\n"
            "entry = \"setMarker\"\n";
  }
  std::ofstream js(dir / "main.js");
  js << script;
}

void test_js_plugin_end_to_end_from_disk()
{
  std::filesystem::path root = std::filesystem::temp_directory_path() / "redactor_test_js_e2e";
  std::filesystem::remove_all(root);

  WriteJsPlugin(root / "my-js-plugin", "my-js-plugin", "", R"(
    function setMarker() { globalThis.marker = "set"; }
  )");

  ExtHost host;
  CommandRegistry registry;
  host.LoadDirectoryWithRegistry(root.string(), &registry);

  assert(host.js_runners.count("my-js-plugin") == 1);
  assert(host.js_runners["my-js-plugin"]->GetGlobalString("marker").empty());
  assert(host.ExecuteCommand("my-js-plugin.mark"));
  assert(host.js_runners["my-js-plugin"]->GetGlobalString("marker") == "set");

  std::filesystem::remove_all(root);
}

// A JavaScript plugin's command edits the active editor through redactor.editor.
void test_js_plugin_command_edits_through_host_api()
{
  std::filesystem::path root = std::filesystem::temp_directory_path() / "redactor_test_js_host_api";
  std::filesystem::remove_all(root);

  WriteJsPlugin(root / "js-editor", "js-editor", "", R"(
    function setMarker() {
      const lines = redactor.editor.getLineCount();
      redactor.editor.insertText(0, 0, "lines=" + lines + " ");
    }
  )");

  ExtHost host;
  host.LoadDirectory(root.string());

  Buffer buf;
  buf.Insert({0, 0}, "one\ntwo");
  TestEditorFixture fx{&buf, {0, 0}, {0, 0}};
  SetActiveTestEditor(fx);
  assert(host.ExecuteCommand("js-editor.mark"));
  ScriptHost::SetActiveEditor(nullptr, {}, {}, {});
  assert(buf.GetRange(buf.GetWholeRange()) == "lines=2 one\ntwo");

  std::filesystem::remove_all(root);
}

void test_js_plugin_syntax_error_binds_nothing()
{
  std::filesystem::path root = std::filesystem::temp_directory_path() / "redactor_test_js_syntax";
  std::filesystem::remove_all(root);

  WriteJsPlugin(root / "bad-js", "bad-js", "", "function setMarker( {\n");

  ExtHost host;
  host.LoadDirectory(root.string());

  assert(host.js_runners.count("bad-js") == 0);
  assert(host.script_bindings.count("bad-js.mark") == 0);
  assert(host.extensions.size() == 1); // listed, but with nothing bound

  std::filesystem::remove_all(root);
}

void test_js_plugin_disabled_command_is_ignored()
{
  std::filesystem::path root = std::filesystem::temp_directory_path() / "redactor_test_js_disabled";
  std::filesystem::remove_all(root);

  WriteJsPlugin(root / "off-js", "off-js", "enabled = false\n", R"(
    function setMarker() { globalThis.marker = "ran"; }
  )");

  ExtHost host;
  host.LoadDirectory(root.string());

  // A plugin that is off is only listed: its script never starts.
  assert(host.js_runners.count("off-js") == 0);
  assert(!host.ExecuteCommand("off-js.mark"));

  std::filesystem::remove_all(root);
}

void test_js_plugin_hot_reload()
{
  std::filesystem::path root = std::filesystem::temp_directory_path() / "redactor_test_js_reload";
  std::filesystem::remove_all(root);

  std::filesystem::path dir = root / "reload-js";
  WriteJsPlugin(dir, "reload-js", "", R"(
    function setMarker() { globalThis.marker = "v1"; }
  )");
  std::filesystem::path script_path = dir / "main.js";

  ExtHost host;
  host.LoadDirectory(root.string());
  assert(host.ExecuteCommand("reload-js.mark"));
  assert(host.js_runners["reload-js"]->GetGlobalString("marker") == "v1");

  // Update script on disk
  {
    std::ofstream script(script_path);
    script << R"(
      function setMarker() { globalThis.marker = "v2_reloaded"; }
    )";
  }
  std::filesystem::last_write_time(script_path,
    std::filesystem::file_time_type::clock::now() + std::chrono::seconds(2));

  host.PollForChanges();
  assert(host.ExecuteCommand("reload-js.mark"));
  assert(host.js_runners["reload-js"]->GetGlobalString("marker") == "v2_reloaded");

  // A reload that does not compile keeps the working runner and its binding
  {
    std::ofstream script(script_path);
    script << "function setMarker( {\n";
  }
  std::filesystem::last_write_time(script_path,
    std::filesystem::file_time_type::clock::now() + std::chrono::seconds(4));

  host.PollForChanges();
  assert(host.ExecuteCommand("reload-js.mark"));
  assert(host.js_runners["reload-js"]->GetGlobalString("marker") == "v2_reloaded");

  std::filesystem::remove_all(root);
}
#endif

REGISTER_TEST(test_lua_runner_compiles_and_runs_real_code);
REGISTER_TEST(test_lua_runner_reports_syntax_and_missing_entry);
REGISTER_TEST(test_lua_sandbox_hides_the_system);
REGISTER_TEST(test_lua_runaway_script_is_stopped);
REGISTER_TEST(test_lua_editor_module_reads_and_edits);
#if REDACTOR_QUICKJS
REGISTER_TEST(test_quickjs_editor_module_reads_and_edits);
REGISTER_TEST(test_quickjs_host_api_degrades_and_checks_arguments);
#endif
REGISTER_TEST(test_lua_ui_module_widgets_and_zoom);
REGISTER_TEST(test_lua_plugin_end_to_end_from_disk);
REGISTER_TEST(test_lua_plugin_hot_reload);
#if REDACTOR_QUICKJS
REGISTER_TEST(test_js_plugin_end_to_end_from_disk);
REGISTER_TEST(test_js_plugin_command_edits_through_host_api);
REGISTER_TEST(test_js_plugin_syntax_error_binds_nothing);
REGISTER_TEST(test_js_plugin_disabled_command_is_ignored);
REGISTER_TEST(test_js_plugin_hot_reload);
#endif
REGISTER_TEST(test_umka_runner_compiles_and_runs_real_code);
REGISTER_TEST(test_umka_runner_reports_compile_errors);
REGISTER_TEST(test_umka_runner_reports_missing_entry);
REGISTER_TEST(test_umka_host_api_commands_module);
REGISTER_TEST(test_umka_editor_module_reads_buffer);
REGISTER_TEST(test_umka_editor_module_reads_selection);
REGISTER_TEST(test_umka_editor_module_degrades_with_no_active_buffer);
REGISTER_TEST(test_umka_editor_module_inserts_and_removes_text);
REGISTER_TEST(test_umka_editor_module_insert_then_read_cursor_sees_live_position);
REGISTER_TEST(test_umka_editor_module_replaces_selection);
REGISTER_TEST(test_umka_editor_module_replace_selection_noop_without_selection);
REGISTER_TEST(test_umka_runner_call_entry_with_str_args);
REGISTER_TEST(test_umka_runner_call_entry_with_str_args_rejects_arity_mismatch);
REGISTER_TEST(test_umka_ui_module_builds_and_shows_widget_tree);
REGISTER_TEST(test_umka_ui_module_degrades_with_no_active_window);
REGISTER_TEST(test_umka_ui_module_zoom_functions);
REGISTER_TEST(test_umka_ui_module_zoom_degrades_with_no_active_window);
REGISTER_TEST(test_ext_host_dispatch_plugin_modal_result);
REGISTER_TEST(test_ext_host_dispatch_plugin_modal_result_expired_runner_is_noop);
REGISTER_TEST(test_shipped_example_plugins_load_and_run);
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

  std::string temp_path = (TestTempDir("kb_override") / "test_keybinding_override.toml").string();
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


static auto _WriteConfig(const std::string &path, const std::string &toml) -> void
{
  std::ofstream out(path);
  out << "font_ui = \"font.ui\"\nfont_code = \"font.code\"\n" << toml;
}

void test_config_theme_applied_on_load()
{
  std::string path = (TestTempDir("cfg_theme") / "test_redactor_theme.toml").string();
  _WriteConfig(path, "theme = \"light\"\n");
  auto loaded = Config::Load(path);
  assert(std::holds_alternative<Config>(loaded));
  const Config &cfg = std::get<Config>(loaded);
  assert(cfg.colorscheme.at("editor.background") == 0xF5F5F5FF);
  assert(cfg.colorscheme.at("editor.scope.keyword") == 0x880088FF);
  assert(GetUiTheme() == UiTheme::LIGHT);

  // No [colors] at all is fine: the theme has every color.
  _WriteConfig(path, "theme = \"dark\"\n");
  loaded = Config::Load(path);
  assert(std::holds_alternative<Config>(loaded));
  assert(std::get<Config>(loaded).colorscheme.at("editor.background") == 0x222222FF);
  assert(GetUiTheme() == UiTheme::DARK);
}
REGISTER_TEST(test_config_theme_applied_on_load);

// Every string setting comes through Config::Load, and a wrong type is reported
// with the setting's name.
void test_config_loads_string_settings()
{
  std::string path = (TestTempDir("cfg_strings") / "test_redactor_strings.toml").string();
  {
    std::ofstream out(path);
    out << "theme = \"light\"\n"
           "font_ui = \"ui.ttf\"\nfont_code = \"code.ttf\"\n"
           "font_ui_bold = \"bold.ttf\"\nfont_ui_italic = \"italic.ttf\"\n"
           "font_fallback = [\"a.ttf\", \"b.ttf\"]\n"
           "terminal_cmd = [\"zsh\", \"-l\"]\nagent_enabled = true\nagent_cmd = [\"agent\"]\nclaude_acp_package = \"pkg@1\"\n"
           "agent_templates = [\"review\", \"write tests\"]\n"
           "[debug]\nenabled_contexts = [\"LSP\"]\n"
           "[lsp.ra]\ncommand = [\"rust-analyzer\"]\nextensions = [\".rs\"]\nroot_markers = [\"Cargo.toml\"]\n"
           "language_id = \"rust\"\n"
           "[llm]\nprovider = \"ollama\"\nendpoint = \"http://x\"\nmodel = \"m\"\napi_key = \"k\"\n"
           "[keybindings]\n\"ctrl+k\" = \"save\"\n"
           "[colors]\n\"editor.cursor\" = \"#FF000080\"\n";
  }
  auto loaded = Config::Load(path);
  assert(std::holds_alternative<Config>(loaded));
  const Config &cfg = std::get<Config>(loaded);
  assert(cfg.theme == "light" && cfg.font_ui == "ui.ttf" && cfg.font_code == "code.ttf");
  assert(cfg.font_ui_bold == "bold.ttf" && cfg.font_ui_italic == "italic.ttf");
  assert((cfg.font_fallback == std::vector<std::string>{"a.ttf", "b.ttf"}));
  assert((cfg.terminal_cmd == std::vector<std::string>{"zsh", "-l"}));
  assert(cfg.agent_enabled);
  assert((cfg.agent_cmd == std::vector<std::string>{"agent"}));
  assert(cfg.claude_acp_package == "pkg@1");
  assert((cfg.agent_templates == std::vector<std::string>{"review", "write tests"}));
  assert((cfg.enabled_contexts == std::vector<std::string>{"LSP"}));
  assert(cfg.lsp.size() == 1 && cfg.lsp[0].name == "ra" && cfg.lsp[0].language_id == "rust");
  assert(cfg.lsp[0].command.size() == 1 && cfg.lsp[0].command[0] == "rust-analyzer");
  assert(cfg.lsp[0].extensions[0] == ".rs" && cfg.lsp[0].root_markers[0] == "Cargo.toml");
  assert(cfg.llm.provider == "ollama" && cfg.llm.endpoint == "http://x");
  assert(cfg.llm.model == "m" && cfg.llm.api_key == "k");
  assert(cfg.keybindings.at("ctrl+k") == "save");
  assert(cfg.colorscheme.at("editor.cursor") == 0xFF000080);

  auto error_for = [&path](const char *toml) {
    std::ofstream(path) << toml;
    auto result = Config::Load(path);
    assert(std::holds_alternative<Config::Error>(result));
    return std::get<Config::Error>(result);
  };
  assert(error_for("font_ui = 1\nfont_code = \"c\"\n") == "invalid value for font_ui");
  assert(error_for("font_ui = \"u\"\nfont_code = \"c\"\nterminal_cmd = [1]\n") == "expected string in terminal_cmd");
  assert(error_for("font_ui = \"u\"\nfont_code = \"c\"\n[colors]\nx = \"nope\"\n") == "invalid color value: x=nope");
}
REGISTER_TEST(test_config_loads_string_settings);

// The user's redactor.toml goes over the shipped one: what it sets wins, what
// it leaves out stays the default. Saving writes only the changes, so later
// changes to the defaults still reach settings the user never touched.
void test_config_user_file_over_defaults()
{
  std::filesystem::path user_dir = TestTempDir("test_redactor_user");
  std::string defaults_path = (user_dir / "defaults.toml").string();
  std::string user_path = (user_dir / "sub" / "redactor.toml").string();
  {
    std::ofstream out(defaults_path);
    out << "ui_scale = 1.25\nfont_ui = \"ui.ttf\"\nfont_code = \"code.ttf\"\n"
           "terminal_cmd = [\"bash\"]\n"
           "[debug]\nenabled_contexts = [\"LSP\"]\n"
           "[keybindings]\n\"a\" = \"Ctrl+A\"\n"
           "[lsp.ra]\ncommand = [\"rust-analyzer\"]\nextensions = [\".rs\"]\n";
  }
  auto loaded = Config::Load(defaults_path);
  assert(std::holds_alternative<Config>(loaded));
  const Config defaults = std::get<Config>(loaded);

  // Nothing changed: the user's file has no settings, and reads back as the defaults.
  assert(defaults.Save(user_path, defaults));
  Config same = defaults;
  assert(!Config::LoadOver(same, user_path));
  assert(same.ui_scale == 1.25f && same.font_ui == "ui.ttf" && same.terminal_cmd == defaults.terminal_cmd);
  assert(same.lsp == defaults.lsp && same.keybindings == defaults.keybindings);

  Config changed = defaults;
  changed.vim_mode = true;
  changed.editor.tab_size = 8;
  changed.terminal_cmd.clear();
  changed.keybindings["b"] = "Ctrl+B";
  changed.lsp[0].enabled = false;
  assert(changed.Save(user_path, defaults));
  std::string saved = *FS::ReadRawFileString(user_path);
  assert(saved.find("vim_mode = true") != std::string::npos);
  assert(saved.find("tab_size = 8") != std::string::npos);
  assert(saved.find("terminal_cmd = []") != std::string::npos);
  assert(saved.find("agent_enabled") == std::string::npos);
  changed.agent_enabled = true;
  assert(changed.Save(user_path, defaults));
  assert(FS::ReadRawFileString(user_path)->find("agent_enabled = true") != std::string::npos);
  Config agent_on = defaults;
  assert(!defaults.agent_enabled && !Config::LoadOver(agent_on, user_path) && agent_on.agent_enabled);
  assert(saved.find("ui_scale") == std::string::npos);
  assert(saved.find("font_ui") == std::string::npos);
  assert(saved.find("enabled_contexts") == std::string::npos);
  assert(saved.find("\"a\"") == std::string::npos);

  // A default changes after the user saved: it still reaches them.
  Config newer = defaults;
  newer.ui_scale = 1.5f;
  assert(!Config::LoadOver(newer, user_path));
  assert(newer.ui_scale == 1.5f);
  assert(newer.vim_mode && newer.editor.tab_size == 8 && newer.terminal_cmd.empty());
  assert(newer.keybindings.at("a") == "Ctrl+A" && newer.keybindings.at("b") == "Ctrl+B");
  assert(newer.enabled_contexts == std::vector<std::string>{"LSP"});
  assert(newer.lsp.size() == 1 && !newer.lsp[0].enabled);
  assert((newer.lsp[0].command == std::vector<std::string>{"rust-analyzer"}));

  std::filesystem::remove_all(user_dir);
}
REGISTER_TEST(test_config_user_file_over_defaults);

void test_config_color_overrides_survive_theme_switch_and_save()
{
  std::string path = (TestTempDir("cfg_color_overrides") / "test_redactor_overrides.toml").string();
  // An override, see-through, and a color equal to the dark theme's own
  // (what configs saved before kept for every color): only the first is
  // an override.
  _WriteConfig(path,
    "theme = \"dark\"\n"
    "[colors]\n"
    "\"editor.cursor\" = \"#FF000080\"\n"
    "\"editor.background\" = \"#222222\"\n");
  auto loaded = Config::Load(path);
  assert(std::holds_alternative<Config>(loaded));
  Config cfg = std::get<Config>(loaded);
  assert(cfg.color_overrides.size() == 1);
  assert(cfg.colorscheme.at("editor.cursor") == 0xFF000080);

  cfg.SetTheme("light");
  assert(cfg.colorscheme.at("editor.cursor") == 0xFF000080);
  assert(cfg.colorscheme.at("editor.background") == 0xF5F5F5FF);

  assert(cfg.Save(path));
  auto reloaded = Config::Load(path);
  assert(std::holds_alternative<Config>(reloaded));
  const Config &again = std::get<Config>(reloaded);
  assert(again.theme == "light");
  assert(again.color_overrides.size() == 1);
  assert(again.colorscheme.at("editor.cursor") == 0xFF000080);
  assert(again.colorscheme.at("editor.background") == 0xF5F5F5FF);

  SetUiTheme(UiTheme::DARK);
}
REGISTER_TEST(test_config_color_overrides_survive_theme_switch_and_save);

void test_config_old_saved_theme_colors_are_not_overrides()
{
  // What switching to light saved before: the old palette, see-through
  // colors without their alpha, and the old themes' values that differ.
  std::string path = (TestTempDir("cfg_old_theme") / "test_redactor_old_theme.toml").string();
  _WriteConfig(path,
    "theme = \"light\"\n"
    "[colors]\n"
    "\"editor.symbol_highlight\" = \"#000000\"\n"
    "\"editor.symbol_highlight.write\" = \"#CC6600\"\n"
    "\"ui.text\" = \"#FFFFFF\"\n"
    "\"ui.background\" = \"#E0E0E0\"\n"
    "\"editor.background\" = \"#F5F5F5\"\n");
  auto loaded = Config::Load(path);
  assert(std::holds_alternative<Config>(loaded));
  const Config &cfg = std::get<Config>(loaded);
  assert(cfg.color_overrides.empty());
  assert(cfg.colorscheme.at("editor.symbol_highlight") == 0x0000001A);
  assert(cfg.colorscheme.at("ui.text") == 0x222222FF);

  SetUiTheme(UiTheme::DARK);
}
REGISTER_TEST(test_config_old_saved_theme_colors_are_not_overrides);

void test_ui_theme_colors()
{
  SetUiTheme(UiTheme::DARK);
  assert(Th(0x333333FF) == 0x333333FF);
  assert(Th(0x7AA2F7FF) == 0x7AA2F7FF);

  SetUiTheme(UiTheme::LIGHT);
  // Grays along the ramp: backgrounds light, text dark.
  assert(Th(0x222222FF) == 0xF5F5F5FF);
  assert(Th(0x333333FF) == 0xE6E6E6FF);
  assert(Th(0xCCCCCCFF) == 0x383838FF);
  // A light overlay becomes a dark one, keeping its alpha.
  assert(Th(0xFFFFFF22) == 0x1A1A1A22);
  // A shade stays black, lighter.
  assert(Th(0x00000066) == 0x00000022);
  // Accents get their darker counterpart, keeping alpha.
  assert(Th(0x7AA2F7FF) == 0x2F5FC4FF);
  assert(Th(0x7AA2F780) == 0x2F5FC480);
  // A dark tinted fill (a selected row) becomes a light tint of it.
  Rgba row = Th(0x334466FF);
  assert(((row >> 8) & 0xFF) > 0xE0 && ((row >> 24) & 0xFF) < ((row >> 8) & 0xFF));
  // Saturated mid fills stay.
  assert(Th(0x28A745FF) == 0x28A745FF);

  SetUiTheme(UiTheme::DARK);
}
REGISTER_TEST(test_ui_theme_colors);

void test_tab_size_default()
{
  assert(Config{}.editor.tab_size == 4);
}
REGISTER_TEST(test_tab_size_default);

// [[panels]] need an id, a title and a render function; a panel missing one is
// skipped, the way a command without an id is. `icon` is optional.
void test_plugin_manifest_panels()
{
  auto manifest = ExtHost::ParseManifest(
    "[plugin]\nname = \"kanban\"\npermissions = [\"storage\"]\n"
    "[[panels]]\nid = \"board\"\ntitle = \"Kanban\"\nrender = \"renderBoard\"\nicon = \"kanban\"\n"
    "[[panels]]\nid = \"nameless\"\nrender = \"renderNone\"\n"
    "[[panels]]\nid = \"plain\"\ntitle = \"Plain\"\nrender = \"renderPlain\"\n");
  assert(manifest);
  assert(manifest->capabilities == CapsOf({"storage"}));
  assert(manifest->panels.size() == 2);
  assert(manifest->panels[0].id == "board");
  assert(manifest->panels[0].title == "Kanban");
  assert(manifest->panels[0].render_fn == "renderBoard");
  assert(manifest->panels[0].icon == "kanban");
  assert(manifest->panels[1].id == "plain" && manifest->panels[1].icon.empty());

  assert(ExtHost::ParseManifest("[plugin]\nname = \"x\"\n")->panels.empty());
}
REGISTER_TEST(test_plugin_manifest_panels);

void test_umka_ui_module_input_text()
{
  std::unordered_map<std::string, std::string> mock_store;
  ScriptHost::SetPanelTextAccessors(
    [&mock_store](const std::string &panel, const std::string &id) -> std::string {
      auto it = mock_store.find(panel + "/" + id);
      return it != mock_store.end() ? it->second : "";
    },
    [&mock_store](const std::string &panel, const std::string &id, const std::string &text) -> bool {
      mock_store[panel + "/" + id] = text;
      return true;
    }
  );

  UmkaRunner runner;
  std::string script = R"(
import (
  "ui.um"
  "report.um"
)

fn testInputs*() {
  report::reportBool(ui::setInputText("commit_box", "feat: initial commit"))
  report::reportStr(ui::getInputText("commit_box"))
}
)";
  g_test_log.clear();
  assert(runner.Init("main.um", script));
  assert(UmkaHostApi::RegisterUiModule(runner));
  assert(RegisterTestReportModule(runner));
  assert(runner.Compile());

  ScriptHost::SetCurrentPanel("git/main");
  assert(runner.CallEntry("testInputs"));
  ScriptHost::SetCurrentPanel("");

  assert(g_test_log.size() == 2);
  assert(g_test_log[0] == "true");
  assert(g_test_log[1] == "feat: initial commit");
  assert(mock_store["git/main/commit_box"] == "feat: initial commit");
}
REGISTER_TEST(test_umka_ui_module_input_text);

void test_lua_ui_module_input_text()
{
  std::unordered_map<std::string, std::string> mock_store;
  ScriptHost::SetPanelTextAccessors(
    [&mock_store](const std::string &panel, const std::string &id) -> std::string {
      auto it = mock_store.find(panel + "/" + id);
      return it != mock_store.end() ? it->second : "";
    },
    [&mock_store](const std::string &panel, const std::string &id, const std::string &text) -> bool {
      mock_store[panel + "/" + id] = text;
      return true;
    }
  );

  LuaRunner runner;
  assert(runner.Init("ui-inputs"));
  assert(runner.RegisterHostModules());

  std::string script = R"(
    local ui = require("redactor.ui")
    function run()
      local ok = ui.setInputText("msg", "hello from lua")
      local val = ui.getInputText("msg")
      local alias_val = ui.getText("msg")
      assert(ok == true, "setInputText failed")
      assert(val == "hello from lua", "getInputText mismatch")
      assert(alias_val == "hello from lua", "getText alias mismatch")
    end
  )";

  assert(runner.LoadScript("main.lua", script));

  ScriptHost::SetCurrentPanel("lua_plugin/panel");
  assert(runner.CallEntry("run"));
  ScriptHost::SetCurrentPanel("");

  assert(mock_store["lua_plugin/panel/msg"] == "hello from lua");
}
REGISTER_TEST(test_lua_ui_module_input_text);

void test_plugin_manifest_enabled()
{
  auto manifest_default = ExtHost::ParseManifest("[plugin]\nname = \"def\"\n");
  assert(manifest_default && manifest_default->enabled == true);

  auto manifest_disabled = ExtHost::ParseManifest("[plugin]\nname = \"dis\"\nenabled = false\n");
  assert(manifest_disabled && manifest_disabled->enabled == false);

  auto manifest_enabled = ExtHost::ParseManifest("[plugin]\nname = \"en\"\nenabled = true\n");
  assert(manifest_enabled && manifest_enabled->enabled == true);
}
REGISTER_TEST(test_plugin_manifest_enabled);

void test_kanban_extension_disabled_by_default()
{
  std::string toml_path = "extensions/kanban/plugin.toml";
  auto content = FS::ReadRawFileString(toml_path);
  assert(content.has_value());
  auto manifest = ExtHost::ParseManifest(*content);
  assert(manifest.has_value());
  assert(manifest->name == "kanban");
  assert(manifest->enabled == false);

  ExtHost host;
  Ext ext{
    .name = manifest->name,
    .path = "extensions/kanban",
    .is_enabled = manifest->enabled,
    .manifest = *manifest,
    .last_modified = {},
  };
  host.extensions.push_back(std::move(ext));

  assert(!host.IsPluginEnabled("kanban"));
  assert(host.IsPluginEnabled("other_plugin"));

  bool executed = false;
  host.RegisterScriptFunction("kanban.addCard", [&executed]() {
    executed = true;
    return true;
  });
  assert(!host.ExecuteCommand("kanban.addCard"));
  assert(!executed);

  host.extensions[0].is_enabled = true;
  assert(host.IsPluginEnabled("kanban"));
  assert(host.ExecuteCommand("kanban.addCard"));
  assert(executed);
}
REGISTER_TEST(test_kanban_extension_disabled_by_default);

void test_plugin_command_registry_is_enabled()
{
  std::filesystem::path root = std::filesystem::temp_directory_path() / "redactor_test_disabled_plugin";
  std::filesystem::remove_all(root);
  std::filesystem::create_directories(root / "test-dis");

  std::ofstream(root / "test-dis" / "plugin.toml") <<
    "[plugin]\nname = \"test-dis\"\nenabled = false\nmain = \"main.um\"\n"
    "[[commands]]\nid = \"testdis.cmd\"\ntitle = \"Test Dis Cmd\"\n";
  std::ofstream(root / "test-dis" / "main.um") << "fn testdis_cmd*(): bool { return true; }\n";

  ExtHost host;
  CommandRegistry registry;
  host.LoadDirectoryWithRegistry(root.string(), &registry);

  assert(host.extensions.size() == 1);
  assert(host.extensions[0].is_enabled == false);
  assert(!host.IsPluginEnabled("test-dis"));

  CommandContext dummy_ctx{};
  auto matches = registry.FindMatching("", dummy_ctx);
  bool found = false;
  for (const auto *cmd : matches) {
    if (cmd->id == "testdis.cmd") found = true;
  }
  assert(!found);

  // Turning it on starts its script and registers its commands.
  assert(host.SetPluginEnabled("test-dis", true));
  matches = registry.FindMatching("", dummy_ctx);
  found = false;
  for (const auto *cmd : matches) {
    if (cmd->id == "testdis.cmd") found = true;
  }
  assert(found);

  std::filesystem::remove_all(root);
}
REGISTER_TEST(test_plugin_command_registry_is_enabled);


// A Lua plugin can have a sidebar panel: its render function builds the tree for
// panel.setRoot, clicks and an input's Enter reach its onPanelEvent, and ui.setInputText
// finds the panel's input from inside that call.
void test_lua_plugin_sidebar_panel()
{
  auto manifest = ExtHost::ParseManifest(
    "[plugin]\nname = \"p\"\nmain = \"main.lua\"\n"
    "[[panels]]\nid = \"x\"\ntitle = \"X\"\nrender = \"renderIt\"\n");
  assert(manifest.has_value() && manifest->panels.size() == 1);

  static const char *SCRIPT = R"(
    local ui = require("redactor.ui")
    local panel = require("redactor.panel")
    events = {}
    function renderIt(panelId)
      local root = ui.newColumn()
      ui.addChild(root, ui.newTextInput("msg", "placeholder", ""))
      ui.addChild(root, ui.newButton("go", "Go"))
      panel.setRoot(root)
    end
    function onPanelEvent(panelId, eventId)
      events[#events + 1] = panelId .. ":" .. eventId .. ":" .. ui.getInputText("msg")
      ui.setInputText("msg", "")
    end
  )";
  auto runner = RefCnt<LuaRunner>::Make();
  runner->plugin_name = "p";
  assert(runner->Init("p"));
  assert(runner->RegisterHostModules());
  assert(runner->LoadScript("main.lua", SCRIPT));

  ExtHost host;
  host.RegisterPanels(*manifest, runner);
  assert(host.panels.contains("p/x"));
  auto &state = host.panels["p/x"];
  assert(!state.runner && state.lua_runner);

  host.PumpPanels(nullptr, "p/x");
  assert(state.has_root);
  assert(state.root.children.size() == 2);

  // The user types, then clicks the button and presses Enter in the input.
  state.ui_state.SetText("msg", "hello");
  assert(state.root.children[1].on_click);
  state.root.children[1].on_click("go", "Go");
  state.ui_state.on_submit("msg");
  host.PumpPanels(nullptr, "p/x");

  lua_getglobal(runner->L, "events");
  assert(lua_rawlen(runner->L, -1) == 2);
  lua_rawgeti(runner->L, -1, 1);
  assert(std::string(lua_tostring(runner->L, -1)) == "x:go:hello");
  lua_pop(runner->L, 1);
  lua_rawgeti(runner->L, -1, 2);
  assert(std::string(lua_tostring(runner->L, -1)) == "x:submit:msg:");
  lua_pop(runner->L, 2);
  assert(state.ui_state.GetText("msg").empty());
}
REGISTER_TEST(test_lua_plugin_sidebar_panel);

void test_lua_declarative_ui_table_helpers()
{
  auto runner = RefCnt<LuaRunner>::Make();
  runner->self_ref = runner;
  assert(runner->Init("test-helpers"));
  assert(runner->RegisterHostModules());

  std::string script = R"(
    local ui = require("redactor.ui")
    function run()
      t1 = ui.text("Simple text")
      assert(t1.kind == "text")
      assert(t1.text == "Simple text")

      b1 = ui.button("btn1", "Delete", function() end)
      assert(b1.kind == "button")
      assert(b1.id == "btn1")
      assert(b1.label == "Delete")
      assert(type(b1.onClick) == "function")

      b2 = ui.button("Cancel", function() end)
      assert(b2.kind == "button")
      assert(b2.id == "Cancel")
      assert(b2.label == "Cancel")
      assert(type(b2.onClick) == "function")

      r1 = ui.row({ t1, b1 })
      assert(r1.kind == "row")
      assert(type(r1.children) == "table")
      assert(#r1.children == 2)

      c1 = ui.column({ t1, b1, b2 })
      assert(c1.kind == "column")
      assert(#c1.children == 3)

      inp = ui.textInput("search", "Type here...", "initial", function() end)
      assert(inp.kind == "textInput")
      assert(inp.id == "search")
      assert(inp.placeholder == "Type here...")
      assert(inp.value == "initial")
      assert(type(inp.onChange) == "function")

      g = ui.gap(10, 20)
      assert(g.kind == "gap")
      assert(g.width == 10)
      assert(g.height == 20)

      s = ui.spacer(2.5)
      assert(s.kind == "spacer")
      assert(s.flex == 2.5)

      m = ui.modal({ title = "My Modal", children = { t1, b1 } })
      assert(m.kind == "modal")
      assert(m.title == "My Modal")
      assert(#m.children == 2)
    end
  )";

  assert(runner->LoadScript("main.lua", script));
  assert(runner->CallEntry("run"));
}
REGISTER_TEST(test_lua_declarative_ui_table_helpers);

void test_lua_show_modal_declarative_tables_and_closures()
{
  auto runner = RefCnt<LuaRunner>::Make();
  runner->self_ref = runner;
  assert(runner->Init("test-modal-closures"));
  assert(runner->RegisterHostModules());

  std::string script = R"(
    local ui = require("redactor.ui")
    clicked = {}

    function openModal()
      ui.showModal({
        title = "Confirm Delete",
        children = {
          ui.text("Delete this file?"),
          ui.button("Delete", function()
            clicked[#clicked + 1] = "delete"
            ui.closeModal()
          end),
          ui.button("Cancel", function()
            clicked[#clicked + 1] = "cancel"
            ui.closeModal()
          end)
        }
      })
    end
  )";

  assert(runner->LoadScript("main.lua", script));

  bool shown = false;
  DeclarativeWidget captured_widget;
  bool modal_closed = false;

  RedactorWindow *fake_win = reinterpret_cast<RedactorWindow *>(0x1);
  ScriptHost::SetActiveWindow(fake_win,
    nullptr,
    [&](RedactorWindow *) {
      modal_closed = true;
    },
    {}, {});

  LuaHostApi::SetActiveRunner(runner);
  LuaHostApi::SetShowModalFn([&](RedactorWindow *, DeclarativeWidget w, WeakRef<LuaRunner>, std::string) {
    shown = true;
    captured_widget = std::move(w);
  });

  assert(runner->CallEntry("openModal"));

  assert(shown);
  assert(captured_widget.kind == WidgetKind::MODAL);
  // Title (text) + Gap + 3 children = 5 items in modal
  assert(captured_widget.children.size() == 5);
  assert(captured_widget.children[0].kind == WidgetKind::TEXT);
  assert(captured_widget.children[0].text == "Confirm Delete");
  assert(captured_widget.children[1].kind == WidgetKind::GAP);
  assert(captured_widget.children[2].kind == WidgetKind::TEXT);
  assert(captured_widget.children[2].text == "Delete this file?");
  assert(captured_widget.children[3].kind == WidgetKind::BUTTON);
  assert(captured_widget.children[3].text == "Delete");
  assert(captured_widget.children[3].on_click != nullptr);
  assert(captured_widget.children[4].kind == WidgetKind::BUTTON);
  assert(captured_widget.children[4].text == "Cancel");
  assert(captured_widget.children[4].on_click != nullptr);

  // Invoke "Delete" button click callback
  captured_widget.children[3].on_click("Delete", "Delete");

  assert(modal_closed);

  lua_getglobal(runner->L, "clicked");
  assert(lua_rawlen(runner->L, -1) == 1);
  lua_rawgeti(runner->L, -1, 1);
  assert(std::string(lua_tostring(runner->L, -1)) == "delete");
  lua_pop(runner->L, 2);

  // Reset modal_closed flag and invoke "Cancel" button click callback
  modal_closed = false;
  captured_widget.children[4].on_click("Cancel", "Cancel");
  assert(modal_closed);

  lua_getglobal(runner->L, "clicked");
  assert(lua_rawlen(runner->L, -1) == 2);
  lua_rawgeti(runner->L, -1, 2);
  assert(std::string(lua_tostring(runner->L, -1)) == "cancel");
  lua_pop(runner->L, 2);

  LuaHostApi::SetActiveRunner({});
  LuaHostApi::SetShowModalFn({});
  ScriptHost::SetActiveWindow(nullptr, {}, {}, {}, {});
}
REGISTER_TEST(test_lua_show_modal_declarative_tables_and_closures);

void test_lua_declarative_text_input_closure()
{
  auto runner = RefCnt<LuaRunner>::Make();
  runner->self_ref = runner;
  assert(runner->Init("test-input-closure"));
  assert(runner->RegisterHostModules());

  std::string script = R"(
    local ui = require("redactor.ui")
    last_change = {}

    function openModalWithInput()
      ui.showModal({
        title = "Rename",
        children = {
          ui.textInput("new_name", "Enter name...", "file.txt", function(id, text)
            last_change[1] = id
            last_change[2] = text
          end)
        }
      })
    end
  )";

  assert(runner->LoadScript("main.lua", script));

  DeclarativeWidget captured;
  RedactorWindow *fake_win = reinterpret_cast<RedactorWindow *>(0x1);
  ScriptHost::SetActiveWindow(fake_win, {}, {}, {}, {});
  LuaHostApi::SetActiveRunner(runner);
  LuaHostApi::SetShowModalFn([&](RedactorWindow *, DeclarativeWidget w, WeakRef<LuaRunner>, std::string) {
    captured = std::move(w);
  });

  assert(runner->CallEntry("openModalWithInput"));

  // Title + Gap + TextInput = 3 children
  assert(captured.children.size() == 3);
  auto &input_w = captured.children[2];
  assert(input_w.kind == WidgetKind::TEXT_INPUT);
  assert(input_w.id == "new_name");
  assert(input_w.placeholder == "Enter name...");
  assert(input_w.value == "file.txt");
  assert(input_w.on_change != nullptr);

  // Trigger on_change
  input_w.on_change("new_name", "new_file.txt");

  lua_getglobal(runner->L, "last_change");
  assert(lua_rawlen(runner->L, -1) == 2);
  lua_rawgeti(runner->L, -1, 1);
  assert(std::string(lua_tostring(runner->L, -1)) == "new_name");
  lua_pop(runner->L, 1);
  lua_rawgeti(runner->L, -1, 2);
  assert(std::string(lua_tostring(runner->L, -1)) == "new_file.txt");
  lua_pop(runner->L, 2);

  LuaHostApi::SetActiveRunner({});
  LuaHostApi::SetShowModalFn({});
  ScriptHost::SetActiveWindow(nullptr, {}, {}, {}, {});
}
REGISTER_TEST(test_lua_declarative_text_input_closure);

void test_lua_panel_set_root_declarative_table()
{
  auto runner = RefCnt<LuaRunner>::Make();
  runner->self_ref = runner;
  runner->plugin_name = "test_panel";
  assert(runner->Init("test_panel"));
  assert(runner->RegisterHostModules());

  std::string script = R"(
    local panel = require("redactor.panel")
    local ui = require("redactor.ui")
    clicks = 0

    function renderPanel()
      panel.setRoot({
        ui.text("Panel Header"),
        ui.button("btn_act", "Execute", function(id, label)
          clicks = clicks + 1
        end)
      })
    end
  )";

  assert(runner->LoadScript("main.lua", script));

  ScriptHost::SetCurrentPanel("test_panel/main");
  LuaHostApi::SetActiveRunner(runner);

  assert(runner->CallEntry("renderPanel"));

  DeclarativeWidget root;
  assert(ScriptHost::TakePanelRoot(root));
  assert(root.children.size() == 2);
  assert(root.children[0].kind == WidgetKind::TEXT);
  assert(root.children[0].text == "Panel Header");
  assert(root.children[1].kind == WidgetKind::BUTTON);
  assert(root.children[1].text == "Execute");
  assert(root.children[1].on_click != nullptr);

  root.children[1].on_click("btn_act", "Execute");

  lua_getglobal(runner->L, "clicks");
  assert(lua_tointeger(runner->L, -1) == 1);
  lua_pop(runner->L, 1);

  ScriptHost::SetCurrentPanel("");
  LuaHostApi::SetActiveRunner({});
}
REGISTER_TEST(test_lua_panel_set_root_declarative_table);

void test_lua_legacy_handle_modal_backward_compatibility()
{
  auto runner = RefCnt<LuaRunner>::Make();
  runner->self_ref = runner;
  assert(runner->Init("test-legacy-modal"));
  assert(runner->RegisterHostModules());

  std::string script = R"(
    local ui = require("redactor.ui")
    function runLegacyModal()
      local m = ui.newModal("myLegacyModal")
      local t = ui.newText("Hello Legacy")
      local b = ui.newButton("ok_btn", "OK")
      ui.addChild(m, t)
      ui.addChild(m, b)
      return ui.showModal(m, "onLegacyResult")
    end
  )";

  assert(runner->LoadScript("main.lua", script));

  bool shown = false;
  DeclarativeWidget captured;
  std::string captured_on_result;

  RedactorWindow *fake_win = reinterpret_cast<RedactorWindow *>(0x1);
  ScriptHost::SetActiveWindow(fake_win, nullptr, {}, {}, {});
  LuaHostApi::SetActiveRunner(runner);
  LuaHostApi::SetShowModalFn([&](RedactorWindow *, DeclarativeWidget w, WeakRef<LuaRunner>, std::string on_result) {
    shown = true;
    captured = std::move(w);
    captured_on_result = std::move(on_result);
  });

  assert(runner->CallEntry("runLegacyModal"));

  assert(shown);
  assert(captured_on_result == "onLegacyResult");
  assert(captured.kind == WidgetKind::MODAL);
  assert(captured.id == "myLegacyModal");
  assert(captured.children.size() == 2);
  assert(captured.children[0].kind == WidgetKind::TEXT);
  assert(captured.children[0].text == "Hello Legacy");
  assert(captured.children[1].kind == WidgetKind::BUTTON);
  assert(captured.children[1].id == "ok_btn");
  assert(captured.children[1].text == "OK");

  LuaHostApi::SetActiveRunner({});
  LuaHostApi::SetShowModalFn({});
  ScriptHost::SetActiveWindow(nullptr, {}, {}, {}, {});
}
REGISTER_TEST(test_lua_legacy_handle_modal_backward_compatibility);

void test_lua_editor_metadata_and_navigation()
{
  Buffer buf;
  buf.Insert({0, 0}, "line zero\nline one\nline two");
  TestEditorFixture fx{
    .buf = &buf,
    .cursor_a = {0, 0},
    .cursor_b = {0, 0},
    .file_path = "/workspace/src/app.cpp",
    .language = "cpp",
    .is_dirty = true,
    .saved = false
  };
  SetActiveTestEditor(fx);

  LuaRunner runner;
  assert(runner.Init("editor-meta-test"));
  assert(runner.RegisterHostModules());

  std::string script = R"(
    local editor = require("redactor.editor")

    function testMeta()
      assert(editor.getFilePath() == "/workspace/src/app.cpp")
      assert(editor.getLanguage() == "cpp")
      assert(editor.isDirty() == true)
      assert(editor.save() == true)
      assert(editor.isDirty() == false)

      assert(editor.setCursor(1, 4) == true)
      assert(editor.getCursorLine() == 1)
      assert(editor.getCursorCol() == 4)
      assert(editor.hasSelection() == false)

      assert(editor.setSelection(0, 2, 2, 5) == true)
      assert(editor.hasSelection() == true)
      assert(editor.getCursorLine() == 2)
      assert(editor.getCursorCol() == 5)
    end
  )";

  assert(runner.LoadScript("main.lua", script));
  assert(runner.CallEntry("testMeta"));

  assert(fx.saved == true);
  assert(fx.cursor_b.line == 0 && fx.cursor_b.column == 2);
  assert(fx.cursor_a.line == 2 && fx.cursor_a.column == 5);

  ScriptHost::SetActiveEditor(nullptr, {}, {}, {});
}
REGISTER_TEST(test_lua_editor_metadata_and_navigation);

void test_lua_workspace_module()
{
  RedactorWindow *fake_win = reinterpret_cast<RedactorWindow *>(0x2);
  auto mock_root = [](RedactorWindow *) -> std::string {
    return "/home/user/project";
  };
  auto mock_open = [](RedactorWindow *) -> std::vector<std::string> {
    return {"/home/user/project/src/main.cpp", "/home/user/project/README.md"};
  };
  auto mock_find = [](RedactorWindow *, std::string pattern) -> std::vector<std::string> {
    std::vector<std::string> all = {"src/main.cpp", "src/util.cpp", "include/util.hpp", "README.md"};
    std::vector<std::string> matched;
    for (const auto &f : all) {
      if (pattern.empty() || f.find(pattern) != std::string::npos) matched.push_back(f);
    }
    return matched;
  };

  ScriptHost::SetActiveWindow(fake_win, nullptr, {}, {}, {}, nullptr, nullptr, mock_root, mock_open, mock_find);

  Buffer buf;
  buf.Insert({0, 0}, "int main() {}");
  TestEditorFixture fx{
    .buf = &buf,
    .cursor_a = {0, 0},
    .cursor_b = {0, 0},
    .file_path = "/home/user/project/src/main.cpp",
    .language = "cpp",
    .is_dirty = false,
    .saved = false
  };
  SetActiveTestEditor(fx);

  LuaRunner runner;
  assert(runner.Init("workspace-test"));
  assert(runner.RegisterHostModules());

  std::string script = R"(
    local ws1 = require("redactor.workspace")
    local ws2 = require("workspace")

    function testWorkspace()
      assert(ws1.getRoot() == "/home/user/project")
      assert(ws2.getRoot() == "/home/user/project")

      assert(ws1.getActiveFile() == "/home/user/project/src/main.cpp")

      local open_files = ws1.getOpenFiles()
      assert(#open_files == 2)
      assert(open_files[1] == "/home/user/project/src/main.cpp")
      assert(open_files[2] == "/home/user/project/README.md")

      local all_files = ws1.findFiles()
      assert(#all_files == 4)

      local cpp_files = ws1.findFiles("cpp")
      assert(#cpp_files == 2)
      assert(cpp_files[1] == "src/main.cpp")
      assert(cpp_files[2] == "src/util.cpp")
    end
  )";

  assert(runner.LoadScript("main.lua", script));
  assert(runner.CallEntry("testWorkspace"));

  ScriptHost::SetActiveWindow(nullptr, {}, {}, {}, {});
  ScriptHost::SetActiveEditor(nullptr, {}, {}, {});
}
REGISTER_TEST(test_lua_workspace_module);

void test_umka_editor_metadata_and_navigation()
{
  Buffer buf;
  buf.Insert({0, 0}, "alpha\nbeta\ngamma");
  TestEditorFixture fx{
    .buf = &buf,
    .cursor_a = {0, 0},
    .cursor_b = {0, 0},
    .file_path = "/test/doc.py",
    .language = "python",
    .is_dirty = true,
    .saved = false
  };
  SetActiveTestEditor(fx);

  UmkaRunner runner;
  std::string script = R"(
import (
  "editor.um"
  "report.um"
)

fn run*() {
  report::reportStr(editor::getFilePath())
  report::reportStr(editor::getLanguage())
  report::reportBool(editor::isDirty())
  report::reportBool(editor::save())
  report::reportBool(editor::isDirty())

  report::reportBool(editor::setCursor(1, 2))
  report::reportInt(editor::getCursorLine())
  report::reportInt(editor::getCursorCol())
  report::reportBool(editor::hasSelection())

  report::reportBool(editor::setSelection(0, 1, 2, 3))
  report::reportBool(editor::hasSelection())
  report::reportInt(editor::getCursorLine())
  report::reportInt(editor::getCursorCol())
}
)";

  assert(runner.Init("main.um", script));
  assert(UmkaHostApi::RegisterEditorModule(runner));
  assert(RegisterTestReportModule(runner));
  assert(runner.Compile());

  g_test_log.clear();
  assert(runner.CallEntry("run"));
  ScriptHost::SetActiveEditor(nullptr, {}, {}, {});

  assert(fx.saved == true);
  assert(fx.cursor_b.line == 0 && fx.cursor_b.column == 1);
  assert(fx.cursor_a.line == 2 && fx.cursor_a.column == 3);

  assert(g_test_log.size() == 13);
  assert(g_test_log[0] == "/test/doc.py");
  assert(g_test_log[1] == "python");
  assert(g_test_log[2] == "true");
  assert(g_test_log[3] == "true");
  assert(g_test_log[4] == "false");
  assert(g_test_log[5] == "true");
  assert(g_test_log[6] == "1");
  assert(g_test_log[7] == "2");
  assert(g_test_log[8] == "false");
  assert(g_test_log[9] == "true");
  assert(g_test_log[10] == "true");
  assert(g_test_log[11] == "2");
  assert(g_test_log[12] == "3");
}
REGISTER_TEST(test_umka_editor_metadata_and_navigation);

void test_umka_workspace_module()
{
  RedactorWindow *fake_win = reinterpret_cast<RedactorWindow *>(0x3);
  auto mock_root = [](RedactorWindow *) -> std::string {
    return "/workspace/root";
  };
  auto mock_open = [](RedactorWindow *) -> std::vector<std::string> {
    return {"/workspace/root/foo.um", "/workspace/root/bar.um"};
  };
  auto mock_find = [](RedactorWindow *, std::string pattern) -> std::vector<std::string> {
    std::vector<std::string> all = {"foo.um", "bar.um", "baz.txt"};
    std::vector<std::string> matched;
    for (const auto &f : all) {
      if (pattern.empty() || f.find(pattern) != std::string::npos) matched.push_back(f);
    }
    return matched;
  };

  ScriptHost::SetActiveWindow(fake_win, nullptr, {}, {}, {}, nullptr, nullptr, mock_root, mock_open, mock_find);

  Buffer buf;
  buf.Insert({0, 0}, "fn main() {}");
  TestEditorFixture fx{
    .buf = &buf,
    .cursor_a = {0, 0},
    .cursor_b = {0, 0},
    .file_path = "/workspace/root/foo.um",
    .language = "umka",
    .is_dirty = false,
    .saved = false
  };
  SetActiveTestEditor(fx);

  UmkaRunner runner;
  std::string script = R"(
import (
  "workspace.um"
  "report.um"
)

fn run*() {
  report::reportStr(workspace::getRoot())
  report::reportStr(workspace::getActiveFile())

  openFiles := workspace::getOpenFiles()
  report::reportInt(len(openFiles))
  report::reportStr(openFiles[0])
  report::reportStr(openFiles[1])

  umFiles := workspace::findFiles("um")
  report::reportInt(len(umFiles))
  report::reportStr(umFiles[0])
  report::reportStr(umFiles[1])
}
)";

  assert(runner.Init("main.um", script));
  assert(UmkaHostApi::RegisterWorkspaceModule(runner));
  assert(RegisterTestReportModule(runner));
  assert(runner.Compile());

  g_test_log.clear();
  assert(runner.CallEntry("run"));

  ScriptHost::SetActiveWindow(nullptr, {}, {}, {}, {});
  ScriptHost::SetActiveEditor(nullptr, {}, {}, {});

  assert(g_test_log.size() == 8);
  assert(g_test_log[0] == "/workspace/root");
  assert(g_test_log[1] == "/workspace/root/foo.um");
  assert(g_test_log[2] == "2");
  assert(g_test_log[3] == "/workspace/root/foo.um");
  assert(g_test_log[4] == "/workspace/root/bar.um");
  assert(g_test_log[5] == "2");
  assert(g_test_log[6] == "foo.um");
  assert(g_test_log[7] == "bar.um");
}
REGISTER_TEST(test_umka_workspace_module);

void test_umka_window_status_bar()
{
  ScriptHost::ClearStatusBarItems();

  UmkaRunner runner;
  std::string script = R"(
import (
  "window.um"
  "report.um"
)

fn run*() {
  report::reportBool(window::setStatusBarItem("item1", "Hello Status"))
  report::reportStr(window::getStatusBarItem("item1"))
  report::reportBool(window::setStatusBarButton("btn1", "Click Me", "test.cmd"))
  report::reportStr(window::getStatusBarItem("btn1"))
  report::reportBool(window::removeStatusBarItem("item1"))
  report::reportStr(window::getStatusBarItem("item1"))
}
)";

  assert(runner.Init("main.um", script));
  assert(UmkaHostApi::RegisterWindowModule(runner));
  assert(RegisterTestReportModule(runner));
  assert(runner.Compile());

  g_test_log.clear();
  assert(runner.CallEntry("run"));

  assert(g_test_log.size() == 6);
  assert(g_test_log[0] == "true");
  assert(g_test_log[1] == "Hello Status");
  assert(g_test_log[2] == "true");
  assert(g_test_log[3] == "Click Me");
  assert(g_test_log[4] == "true");
  assert(g_test_log[5] == "");

  auto items = ScriptHost::GetStatusBarItems();
  assert(items.size() == 1);
  assert(items[0].id == "btn1");
  assert(items[0].text == "Click Me");
  assert(items[0].command_id == "test.cmd");

  ScriptHost::ClearStatusBarItems();
}
REGISTER_TEST(test_umka_window_status_bar);

void test_umka_window_metrics_and_prompt()
{
  UmkaRunner runner;
  std::string script = R"(
import (
  "window.um"
  "report.um"
)

var lastResult: str

fn onPromptResult*(action: str, label: str) {
  lastResult = action
}

fn run*() {
  report::reportInt(window::getWidth())
  report::reportInt(window::getHeight())
  report::reportBool(window::isFocused())
  actions := [2]str{"Yes", "No"}
  report::reportBool(window::showActionPrompt("Confirm Action", "Do you want to continue?", actions, "onPromptResult"))
}

fn checkResult*() {
  report::reportStr(lastResult)
}
)";

  assert(runner.Init("main.um", script));
  assert(UmkaHostApi::RegisterWindowModule(runner));
  assert(RegisterTestReportModule(runner));
  assert(runner.Compile());

  bool shown = false;
  DeclarativeWidget captured_widget;
  std::string captured_on_result;

  RedactorWindow *fake_win = reinterpret_cast<RedactorWindow *>(0x1);
  ScriptHost::SetActiveWindow(fake_win,
    [&](RedactorWindow *, DeclarativeWidget w, WeakRef<UmkaRunner>, std::string on_result) {
      shown = true;
      captured_widget = std::move(w);
      captured_on_result = std::move(on_result);
    },
    {}, {}, {},
    nullptr, nullptr, nullptr, nullptr, nullptr,
    [](RedactorWindow *) -> int { return 1280; },
    [](RedactorWindow *) -> int { return 720; },
    [](RedactorWindow *) -> bool { return true; });

  g_test_log.clear();
  assert(runner.CallEntry("run"));

  assert(g_test_log.size() == 4);
  assert(g_test_log[0] == "1280");
  assert(g_test_log[1] == "720");
  assert(g_test_log[2] == "true");
  assert(g_test_log[3] == "true");

  assert(shown);
  assert(captured_on_result == "onPromptResult");
  assert(captured_widget.kind == WidgetKind::MODAL);
  assert(captured_widget.id == "Confirm Action");
  assert(captured_widget.children.size() >= 2);
  assert(captured_widget.children[0].kind == WidgetKind::TEXT);
  assert(captured_widget.children[0].text == "Do you want to continue?");
  assert(captured_widget.children.back().kind == WidgetKind::ROW);
  const auto &btn_row = captured_widget.children.back();
  assert(!btn_row.children.empty());
  assert(btn_row.children[0].kind == WidgetKind::BUTTON);
  assert(btn_row.children[0].id == "Yes");

  // Simulate user clicking "Yes"
  assert(runner.CallEntryWithStrArgs(captured_on_result, {"Yes", "Yes"}));
  g_test_log.clear();
  assert(runner.CallEntry("checkResult"));
  assert(g_test_log.size() == 1);
  assert(g_test_log[0] == "Yes");

  ScriptHost::SetActiveWindow(nullptr, {}, {}, {}, {});
}
REGISTER_TEST(test_umka_window_metrics_and_prompt);

void test_lua_window_status_bar()
{
  ScriptHost::ClearStatusBarItems();

  auto runner = RefCnt<LuaRunner>::Make();
  assert(runner->Init("main.lua"));
  assert(runner->RegisterHostModules());

  std::string script = R"(
    local window = require("redactor.window")
    assert(window.setStatusBarItem("lua_item", "Lua Status"))
    assert(window.getStatusBarItem("lua_item") == "Lua Status")
    assert(window.setStatusBarButton("lua_btn", "Run Task", "task.run"))
    assert(window.getStatusBarItem("lua_btn") == "Run Task")
    assert(window.removeStatusBarItem("lua_item"))
    assert(window.getStatusBarItem("lua_item") == "")
    return true
  )";

  assert(runner->LoadScript("main.lua", script));

  auto items = ScriptHost::GetStatusBarItems();
  assert(items.size() == 1);
  assert(items[0].id == "lua_btn");
  assert(items[0].text == "Run Task");
  assert(items[0].command_id == "task.run");

  ScriptHost::ClearStatusBarItems();
}
REGISTER_TEST(test_lua_window_status_bar);

void test_lua_window_metrics_and_prompt()
{
  auto runner = RefCnt<LuaRunner>::Make();
  assert(runner->Init("main.lua"));
  assert(runner->RegisterHostModules());

  bool shown = false;
  DeclarativeWidget captured_widget;
  std::string captured_on_result;

  RedactorWindow *fake_win = reinterpret_cast<RedactorWindow *>(0x1);
  ScriptHost::SetActiveWindow(fake_win,
    {}, {}, {}, {},
    nullptr, nullptr, nullptr, nullptr, nullptr,
    [](RedactorWindow *) -> int { return 1920; },
    [](RedactorWindow *) -> int { return 1080; },
    [](RedactorWindow *) -> bool { return true; });
  LuaHostApi::SetActiveRunner(runner);
  LuaHostApi::SetShowModalFn([&](RedactorWindow *, DeclarativeWidget w, WeakRef<LuaRunner>, std::string on_result) {
    shown = true;
    captured_widget = std::move(w);
    captured_on_result = std::move(on_result);
  });

  std::string script = R"(
    local window = require("redactor.window")
    prompt_result = nil

    function runPrompt()
      assert(window.getWidth() == 1920)
      assert(window.getHeight() == 1080)
      assert(window.isFocused() == true)

      return window.showActionPrompt("Save File", "Save unsaved changes?", {"Save", "Don't Save", "Cancel"}, function(action, label)
        prompt_result = action
      end)
    end
  )";

  assert(runner->LoadScript("main.lua", script));
  assert(runner->CallEntry("runPrompt"));

  assert(shown);
  assert(!captured_on_result.empty());
  assert(captured_widget.kind == WidgetKind::MODAL);
  assert(captured_widget.id == "Save File");
  assert(captured_widget.children.size() >= 2);
  assert(captured_widget.children[0].kind == WidgetKind::TEXT);
  assert(captured_widget.children[0].text == "Save unsaved changes?");
  assert(captured_widget.children.back().kind == WidgetKind::ROW);
  const auto &btn_row = captured_widget.children.back();
  assert(btn_row.children.size() >= 3);
  assert(btn_row.children[0].id == "Save");

  // Simulate user clicking "Save"
  assert(runner->CallEntryWithStrArgs(captured_on_result, {"Save", "Save"}));

  // Verify prompt_result is "Save"
  std::string verify_script = "assert(prompt_result == 'Save')";
  assert(runner->LoadScript("verify.lua", verify_script));

  LuaHostApi::SetActiveRunner({});
  LuaHostApi::SetShowModalFn({});
  ScriptHost::SetActiveWindow(nullptr, {}, {}, {}, {});
}
REGISTER_TEST(test_lua_window_metrics_and_prompt);

void test_umka_window_quick_pick()
{
  auto runner = RefCnt<UmkaRunner>::Make();
  std::string script = R"(
import (
  "window.um"
  "report.um"
)

var lastPickId: str
var lastPickLabel: str

fn onPickStr*(item: str) {
  lastPickId = item
  lastPickLabel = item
}

fn onPickItem*(id: str, label: str) {
  lastPickId = id
  lastPickLabel = label
}

fn runSimple*() {
  items := [3]str{"apple", "banana", "cherry"}
  report::reportBool(window::showQuickPick(items, "Choose fruit", "onPickStr"))
}

fn runStructured*() {
  items := [2]window::QuickPickItem{
    window::QuickPickItem{id: "id_test", label: "Test Label", description: "Test Desc"},
    window::QuickPickItem{id: "id_build", label: "Build Label", description: "Build Desc"}
  }
  report::reportBool(window::showQuickPickItems(items, "Select Task", "onPickItem"))
}

fn checkResult*() {
  report::reportStr(lastPickId)
  report::reportStr(lastPickLabel)
}
)";

  assert(runner->Init("main.um", script));
  assert(UmkaHostApi::RegisterWindowModule(*runner));
  assert(RegisterTestReportModule(*runner));
  assert(runner->Compile());

  bool shown = false;
  std::vector<ScriptHost::QuickPickItem> captured_items;
  std::string captured_placeholder;
  std::string captured_on_result;
  WeakRef<UmkaRunner> captured_runner;

  RedactorWindow *fake_win = reinterpret_cast<RedactorWindow *>(0x1);
  auto wire = [&]() {
    ScriptHost::SetActiveWindow(fake_win,
      {}, {}, {}, {},
      nullptr, nullptr, nullptr, nullptr, nullptr,
      nullptr, nullptr, nullptr,
      [&](RedactorWindow *, std::vector<ScriptHost::QuickPickItem> items, std::string placeholder, WeakRef<UmkaRunner> r, std::string on_result) {
        shown = true;
        captured_items = std::move(items);
        captured_placeholder = std::move(placeholder);
        captured_runner = r;
        captured_on_result = std::move(on_result);
      });
    ScriptHost::SetActiveRunner(runner);
  };

  wire();

  // Test simple strings
  g_test_log.clear();
  assert(runner->CallEntry("runSimple"));
  assert(g_test_log.size() == 1);
  assert(g_test_log[0] == "true");
  assert(shown);
  assert(captured_placeholder == "Choose fruit");
  assert(captured_on_result == "onPickStr");
  assert(captured_items.size() == 3);
  assert(captured_items[0].id == "apple");
  assert(captured_items[0].label == "apple");
  assert(captured_items[1].id == "banana");
  assert(captured_items[2].id == "cherry");

  // Dispatch selection via ExtHost
  ExtHost host;
  ScriptHost::QuickPickItem chosen_fruit = captured_items[1];
  host.DispatchPluginQuickPickResult(fake_win, captured_runner, captured_on_result, &chosen_fruit);

  g_test_log.clear();
  assert(runner->CallEntry("checkResult"));
  assert(g_test_log.size() == 2);
  assert(g_test_log[0] == "banana");
  assert(g_test_log[1] == "banana");

  // Test structured items
  shown = false;
  captured_items.clear();
  g_test_log.clear();
  wire();
  assert(runner->CallEntry("runStructured"));
  assert(g_test_log.size() == 1);
  assert(g_test_log[0] == "true");
  assert(shown);
  assert(captured_placeholder == "Select Task");
  assert(captured_on_result == "onPickItem");
  assert(captured_items.size() == 2);
  assert(captured_items[0].id == "id_test");
  assert(captured_items[0].label == "Test Label");
  assert(captured_items[0].description == "Test Desc");
  assert(captured_items[1].id == "id_build");

  ScriptHost::QuickPickItem chosen_task = captured_items[0];
  host.DispatchPluginQuickPickResult(fake_win, captured_runner, captured_on_result, &chosen_task);

  g_test_log.clear();
  assert(runner->CallEntry("checkResult"));
  assert(g_test_log.size() == 2);
  assert(g_test_log[0] == "id_test");
  assert(g_test_log[1] == "Test Label");

  ScriptHost::SetActiveRunner({});
  ScriptHost::SetActiveWindow(nullptr, {}, {}, {}, {});
}
REGISTER_TEST(test_umka_window_quick_pick);

void test_lua_window_quick_pick()
{
  auto runner = RefCnt<LuaRunner>::Make();
  runner->self_ref = runner;
  assert(runner->Init("main.lua"));
  assert(runner->RegisterHostModules());

  bool shown = false;
  std::vector<ScriptHost::QuickPickItem> captured_items;
  std::string captured_placeholder;
  std::string captured_on_result;
  WeakRef<LuaRunner> captured_runner;

  RedactorWindow *fake_win = reinterpret_cast<RedactorWindow *>(0x1);
  auto wire = [&]() {
    ScriptHost::SetActiveWindow(fake_win, {}, {}, {}, {});
    LuaHostApi::SetActiveRunner(runner);
    LuaHostApi::SetShowQuickPickFn([&](RedactorWindow *, std::vector<ScriptHost::QuickPickItem> items, std::string placeholder, WeakRef<LuaRunner> r, std::string on_result) {
      shown = true;
      captured_items = std::move(items);
      captured_placeholder = std::move(placeholder);
      captured_runner = r;
      captured_on_result = std::move(on_result);
    });
  };

  std::string script = R"(
    local window = require("redactor.window")
    selected_id = nil
    selected_label = nil
    cancelled = false

    function pickFruit()
      return window.showQuickPick({"apple", "banana", "cherry"}, "Choose a fruit", function(id, label)
        if id == nil then
          cancelled = true
        else
          selected_id = id
          selected_label = label
        end
      end)
    end

    function pickItem()
      return window.showQuickPick({
        { id = "item1", label = "Item 1", description = "Desc 1" },
        { id = "item2", label = "Item 2", description = "Desc 2" }
      }, { placeholder = "Select an item" }, function(id, label)
        if id == nil then
          cancelled = true
        else
          selected_id = id
          selected_label = label
        end
      end)
    end
  )";

  assert(runner->LoadScript("main.lua", script));

  // Test 1: Simple strings
  wire();
  assert(runner->CallEntry("pickFruit"));
  assert(shown);
  assert(captured_placeholder == "Choose a fruit");
  assert(captured_items.size() == 3);
  assert(captured_items[1].id == "banana");
  assert(captured_items[1].label == "banana");

  ExtHost host;
  ScriptHost::QuickPickItem chosen = captured_items[1];
  host.DispatchLuaPluginQuickPickResult(fake_win, captured_runner, captured_on_result, &chosen);

  std::string verify_script = "assert(selected_id == 'banana' and selected_label == 'banana' and cancelled == false)";
  assert(runner->LoadScript("verify1.lua", verify_script));

  // Test 2: Structured items
  shown = false;
  captured_items.clear();
  wire();
  assert(runner->CallEntry("pickItem"));
  assert(shown);
  assert(captured_placeholder == "Select an item");
  assert(captured_items.size() == 2);
  assert(captured_items[0].id == "item1");
  assert(captured_items[0].label == "Item 1");
  assert(captured_items[0].description == "Desc 1");

  ScriptHost::QuickPickItem chosen_struct = captured_items[0];
  host.DispatchLuaPluginQuickPickResult(fake_win, captured_runner, captured_on_result, &chosen_struct);

  std::string verify_script2 = "assert(selected_id == 'item1' and selected_label == 'Item 1')";
  assert(runner->LoadScript("verify2.lua", verify_script2));

  // Test 3: Cancellation (nullptr item)
  shown = false;
  captured_items.clear();
  wire();
  assert(runner->CallEntry("pickItem"));
  assert(shown);
  host.DispatchLuaPluginQuickPickResult(fake_win, captured_runner, captured_on_result, nullptr);

  std::string verify_script3 = "assert(cancelled == true)";
  assert(runner->LoadScript("verify3.lua", verify_script3));

  LuaHostApi::SetActiveRunner({});
  LuaHostApi::SetShowQuickPickFn({});
  ScriptHost::SetActiveWindow(nullptr, {}, {}, {}, {});
}
REGISTER_TEST(test_lua_window_quick_pick);

void test_umka_diagnostics_module()
{
  ScriptHost::ClearAllDiagnostics();

  UmkaRunner runner;
  std::string script = R"(
    import "diagnostics.um"

    fn runTests*(): bool {
      diags := make([]diagnostics::Diagnostic, 2)
      diags[0] = diagnostics::Diagnostic{
        startLine: 1,
        startCol: 2,
        endLine: 1,
        endCol: 8,
        message: "Type error: expected int",
        severity: diagnostics::DiagnosticSeverity.ERROR,
        source: "typechecker",
        code: "E001"
      }
      diags[1] = diagnostics::Diagnostic{
        startLine: 4,
        startCol: 0,
        endLine: 4,
        endCol: 5,
        message: "Unused variable 'x'",
        severity: diagnostics::DiagnosticSeverity.WARNING,
        source: "linter",
        code: "W002"
      }
      return diagnostics::set("test_file.um", "my_linter", diags)
    }

    fn checkCounts*(): int {
      diags := diagnostics::get("test_file.um", "my_linter")
      return len(diags)
    }

    fn addSecondCollection*(): bool {
      diags := make([]diagnostics::Diagnostic, 1)
      diags[0] = diagnostics::Diagnostic{
        startLine: 10,
        startCol: 0,
        endLine: 10,
        endCol: 1,
        message: "Style suggestion",
        severity: diagnostics::DiagnosticSeverity.HINT,
        source: "style",
        code: "S003"
      }
      return diagnostics::set("test_file.um", "style_checker", diags)
    }

    fn checkAllCount*(): int {
      diags := diagnostics::getAll("test_file.um")
      return len(diags)
    }

    fn clearFirstCollection*(): bool {
      return diagnostics::clear("test_file.um", "my_linter")
    }

    fn clearEverything*(): bool {
      return diagnostics::clearAll()
    }
  )";

  assert(runner.Init("main.um", script));
  assert(UmkaHostApi::RegisterAllHostModules(runner));
  assert(runner.Compile());
  assert(runner.CallEntry("runTests"));

  // Check C++ query matches
  auto diags = ScriptHost::GetDiagnostics("test_file.um", "my_linter");
  assert(diags.size() == 2);
  assert(diags[0].line_start == 1);
  assert(diags[0].col_start == 2);
  assert(diags[0].line_end == 1);
  assert(diags[0].col_end == 8);
  assert(diags[0].msg == "Type error: expected int");
  assert(diags[0].severity == 1);
  assert(diags[0].source == "typechecker");
  assert(diags[0].code == "E001");

  assert(diags[1].line_start == 4);
  assert(diags[1].col_start == 0);
  assert(diags[1].line_end == 4);
  assert(diags[1].col_end == 5);
  assert(diags[1].msg == "Unused variable 'x'");
  assert(diags[1].severity == 2);
  assert(diags[1].source == "linter");
  assert(diags[1].code == "W002");

  assert(runner.CallEntry("checkCounts"));

  // Add second collection
  assert(runner.CallEntry("addSecondCollection"));
  assert(runner.CallEntry("checkAllCount"));
  auto all_diags = ScriptHost::GetDiagnostics("test_file.um");
  assert(all_diags.size() == 3);

  // Clear first collection: style_checker should remain
  assert(runner.CallEntry("clearFirstCollection"));
  diags = ScriptHost::GetDiagnostics("test_file.um", "my_linter");
  assert(diags.empty());
  diags = ScriptHost::GetDiagnostics("test_file.um", "style_checker");
  assert(diags.size() == 1);
  assert(diags[0].severity == 4);

  // Clear all
  assert(runner.CallEntry("clearEverything"));
  all_diags = ScriptHost::GetDiagnostics("test_file.um");
  assert(all_diags.empty());
}
REGISTER_TEST(test_umka_diagnostics_module);

void test_lua_diagnostics_module()
{
  ScriptHost::ClearAllDiagnostics();

  auto runner = RefCnt<LuaRunner>::Make();
  runner->self_ref = runner;
  assert(runner->Init("diagnostics_test.lua"));
  assert(runner->RegisterHostModules());

  std::string script = R"(
    local diag = require("redactor.diagnostics")
    local d_alias = require("diagnostics")

    assert(diag.ERROR == 1)
    assert(diag.WARNING == 2)
    assert(diag.INFO == 3)
    assert(diag.HINT == 4)
    assert(diag.Severity.ERROR == 1)
    assert(d_alias.ERROR == 1)
    assert(d_alias.set ~= nil)

    function runSet()
      return diag.set("test_lua.lua", "luacheck", {
        {
          startLine = 2,
          startCol = 5,
          endLine = 2,
          endCol = 15,
          message = "syntax error",
          severity = "error",
          source = "luacheck",
          code = "111"
        },
        {
          start_line = 6,
          start_col = 0,
          end_line = 6,
          end_col = 4,
          message = "unused variable 'y'",
          severity = "warning",
          source = "luacheck",
          code = 211
        },
        {
          line = 8,
          col = 1,
          message = "consider using local",
          severity = "info"
        },
        {
          line = 12,
          column = 0,
          message = "hint message",
          severity = "hint"
        }
      })
    end

    function runGet()
      local items = diag.get("test_lua.lua", "luacheck")
      assert(#items == 4)
      assert(items[1].startLine == 2)
      assert(items[1].severity == 1)
      assert(items[1].message == "syntax error")
      assert(items[2].severity == 2)
      assert(items[3].severity == 3)
      assert(items[4].severity == 4)
      return #items
    end

    function runClearCollection()
      return diag.clear("test_lua.lua", "luacheck")
    end
  )";

  assert(runner->LoadScript("diagnostics_test.lua", script));
  assert(runner->CallEntry("runSet"));

  auto diags = ScriptHost::GetDiagnostics("test_lua.lua", "luacheck");
  assert(diags.size() == 4);
  assert(diags[0].line_start == 2);
  assert(diags[0].col_start == 5);
  assert(diags[0].line_end == 2);
  assert(diags[0].col_end == 15);
  assert(diags[0].msg == "syntax error");
  assert(diags[0].severity == 1);
  assert(diags[0].source == "luacheck");
  assert(diags[0].code == "111");

  assert(diags[1].line_start == 6);
  assert(diags[1].severity == 2);
  assert(diags[1].code == "211");

  assert(diags[2].line_start == 8);
  assert(diags[2].col_start == 1);
  assert(diags[2].severity == 3);

  assert(diags[3].line_start == 12);
  assert(diags[3].severity == 4);

  assert(runner->CallEntry("runGet"));

  // Add another collection using default 2-argument form
  std::string script2 = R"(
    local diag = require("diagnostics")
    diag.set("test_lua.lua", {
      { line = 20, col = 0, message = "default collection error", severity = 1 }
    })
  )";
  assert(runner->LoadScript("script2.lua", script2));
  auto all = ScriptHost::GetDiagnostics("test_lua.lua");
  assert(all.size() == 5); // 4 from luacheck + 1 from default

  // Clear luacheck
  assert(runner->CallEntry("runClearCollection"));
  auto remaining = ScriptHost::GetDiagnostics("test_lua.lua");
  assert(remaining.size() == 1);
  assert(remaining[0].msg == "default collection error");

  // Clear all for file
  std::string script3 = R"(
    local diag = require("diagnostics")
    diag.clear("test_lua.lua")
  )";
  assert(runner->LoadScript("script3.lua", script3));
  assert(ScriptHost::GetDiagnostics("test_lua.lua").empty());

  ScriptHost::ClearAllDiagnostics();
}
REGISTER_TEST(test_lua_diagnostics_module);

void test_umka_storage_module()
{
  std::filesystem::path temp_dir = std::filesystem::temp_directory_path() / "redactor_test_storage_umka";
  std::filesystem::remove_all(temp_dir);
  std::filesystem::create_directories(temp_dir);

  RedactorWindow *fake_win = reinterpret_cast<RedactorWindow *>(0x1);
  ScriptHost::SetActiveWindow(fake_win, {}, {}, {}, {});
  ScriptHost::SetProjectRootFn([&](RedactorWindow *) { return temp_dir.string(); });

  auto runner = RefCnt<UmkaRunner>::Make();
  runner->plugin_name = "test_plugin";
  runner->capabilities = CapsOf({"storage"});
  ScriptHost::SetActiveRunner(runner);

  std::string script = R"(
import (
  "storage.um"
  "report.um"
)

fn runTests*() {
  // 1. Initial state
  report::reportBool(storage::hasKey("key1"))
  report::reportStr(storage::readText("key1"))
  report::reportStr(storage::get("key1", "default_val"))

  // 2. Write key1 & key2
  report::reportBool(storage::writeText("key1", "hello umka storage"))
  report::reportBool(storage::set("key2", "value two"))

  // 3. Verify key1 & key2
  report::reportBool(storage::hasKey("key1"))
  report::reportStr(storage::readText("key1"))
  report::reportStr(storage::get("key1", "fallback"))
  report::reportStr(storage::readText("key2"))

  // 4. List keys
  keys := storage::listKeys()
  report::reportInt(len(keys))
  for i := 0; i < len(keys); i++ {
    report::reportStr(keys[i])
  }

  // 5. Delete key1 and remove key2
  report::reportBool(storage::deleteKey("key1"))
  report::reportBool(storage::hasKey("key1"))
  report::reportStr(storage::readText("key1"))
  report::reportBool(storage::remove("key2"))
  report::reportBool(storage::hasKey("key2"))

  // 6. List keys after delete
  keys2 := storage::listKeys()
  report::reportInt(len(keys2))

  // 7. Key validation
  report::reportBool(storage::writeText("../bad", "val"))
  report::reportBool(storage::writeText("bad space", "val"))
  report::reportBool(storage::writeText("", "val"))

  // 8. Delete non-existent key returns true
  report::reportBool(storage::deleteKey("non_existent"))
}
)";

  assert(runner->Init("main.um", script));
  assert(UmkaHostApi::RegisterStorageModule(*runner));
  assert(RegisterTestReportModule(*runner));
  assert(runner->Compile());

  g_test_log.clear();
  assert(runner->CallEntry("runTests"));

  std::vector<std::string> expected = {
    // 1. Initial state
    "false",
    "",
    "default_val",
    // 2. Write
    "true",
    "true",
    // 3. Verify
    "true",
    "hello umka storage",
    "hello umka storage",
    "value two",
    // 4. List keys (2 keys: key1, key2)
    "2",
    "key1",
    "key2",
    // 5. Delete
    "true",
    "false",
    "",
    "true",
    "false",
    // 6. List keys after delete
    "0",
    // 7. Validation
    "false",
    "false",
    "false",
    // 8. Delete non-existent
    "true"
  };

  assert(g_test_log.size() == expected.size());
  for (size_t i = 0; i < expected.size(); ++i) {
    assert(g_test_log[i] == expected[i]);
  }

  // Size limit check: 1MB + 1 byte
  std::string huge(1024 * 1024 + 1, 'a');
  assert(!ScriptHost::StorageWriteText("test_plugin", true, "huge", huge, fake_win));

  // Test runner WITHOUT permission
  auto no_perm_runner = RefCnt<UmkaRunner>::Make();
  no_perm_runner->plugin_name = "test_plugin";
  ScriptHost::SetActiveRunner(no_perm_runner);

  std::string script_no_perm = R"(
import (
  "storage.um"
  "report.um"
)

fn runNoPerm*() {
  report::reportBool(storage::writeText("key1", "val"))
  report::reportStr(storage::readText("key1"))
  report::reportBool(storage::deleteKey("key1"))
  report::reportInt(len(storage::listKeys()))
}
)";
  assert(no_perm_runner->Init("no_perm.um", script_no_perm));
  assert(UmkaHostApi::RegisterStorageModule(*no_perm_runner));
  assert(RegisterTestReportModule(*no_perm_runner));
  assert(no_perm_runner->Compile());

  g_test_log.clear();
  assert(no_perm_runner->CallEntry("runNoPerm"));
  assert(g_test_log.size() == 4);
  assert(g_test_log[0] == "false");
  assert(g_test_log[1] == "");
  assert(g_test_log[2] == "false");
  assert(g_test_log[3] == "0");

  // Cleanup
  ScriptHost::SetActiveRunner({});
  ScriptHost::SetActiveWindow(nullptr, {}, {}, {}, {});
  ScriptHost::SetProjectRootFn({});
  std::filesystem::remove_all(temp_dir);
}
REGISTER_TEST(test_umka_storage_module);

void test_lua_storage_module()
{
  std::filesystem::path temp_dir = std::filesystem::temp_directory_path() / "redactor_test_storage_lua";
  std::filesystem::remove_all(temp_dir);
  std::filesystem::create_directories(temp_dir);

  RedactorWindow *fake_win = reinterpret_cast<RedactorWindow *>(0x1);
  ScriptHost::SetActiveWindow(fake_win, {}, {}, {}, {});
  ScriptHost::SetProjectRootFn([&](RedactorWindow *) { return temp_dir.string(); });

  auto runner = RefCnt<LuaRunner>::Make();
  runner->self_ref = runner;
  assert(runner->Init("lua_plugin"));
  runner->capabilities = CapsOf({"storage"});
  assert(runner->RegisterHostModules());
  LuaHostApi::SetActiveRunner(runner);

  std::string script = R"(
    local s1 = require("redactor.storage")
    local s2 = require("storage")

    -- Check module identity / function presence
    assert(s1.readText ~= nil)
    assert(s1.get ~= nil)
    assert(s1.set ~= nil)
    assert(s1.delete ~= nil)
    assert(s1.list ~= nil)
    assert(s2.has ~= nil)

    function runTests()
      -- 1. Initial state (missing returns nil or default)
      assert(s1.has("k1") == false)
      assert(s1.get("k1") == nil)
      assert(s1.get("k1", "fallback_val") == "fallback_val")

      -- 2. Write using various aliases
      assert(s1.writeText("k1", "val1") == true)
      assert(s2.set("k2", "val2") == true)
      assert(s1.write_text("k3", "val3") == true)

      -- 3. Read using various aliases
      assert(s1.hasKey("k1") == true)
      assert(s2.has_key("k2") == true)
      assert(s1.has("k3") == true)
      assert(s1.readText("k1") == "val1")
      assert(s2.get("k2") == "val2")
      assert(s1.read_text("k3") == "val3")

      -- 4. List keys (sorted array)
      local keys = s1.listKeys()
      assert(#keys == 3)
      assert(keys[1] == "k1")
      assert(keys[2] == "k2")
      assert(keys[3] == "k3")

      local keys_alias = s2.list_keys()
      assert(#keys_alias == 3)

      -- 5. Delete keys
      assert(s1.deleteKey("k1") == true)
      assert(s1.has("k1") == false)
      assert(s1.get("k1") == nil)

      assert(s2.delete("k2") == true)
      assert(s1.remove("k3") == true)

      local remaining = s1.list()
      assert(#remaining == 0)

      -- 6. Key validation
      assert(s1.set("../bad", "val") == false)
      assert(s1.set("invalid char", "val") == false)
      assert(s1.set("", "val") == false)

      -- 7. Delete non-existent key returns true
      assert(s1.delete("non_existent") == true)

      return true
    end
  )";

  assert(runner->LoadScript("test_lua_storage.lua", script));
  assert(runner->CallEntry("runTests"));

  // Check on disk: file was created in correct location
  std::filesystem::path key_path = temp_dir / ".redactor" / "plugins" / "lua_plugin" / "disk_test.txt";
  assert(ScriptHost::StorageWriteText("lua_plugin", true, "disk_test", "disk content", fake_win));
  assert(std::filesystem::exists(key_path));
  assert(FS::ReadRawFileString(key_path.string()) == "disk content");

  // Size limit check
  std::string huge(1024 * 1024 + 1, 'x');
  assert(!ScriptHost::StorageWriteText("lua_plugin", true, "huge", huge, fake_win));

  // Test runner WITHOUT permission
  auto no_perm = RefCnt<LuaRunner>::Make();
  no_perm->self_ref = no_perm;
  no_perm->plugin_name = "lua_untrusted";
  assert(no_perm->Init("no_perm.lua"));
  assert(no_perm->RegisterHostModules());
  LuaHostApi::SetActiveRunner(no_perm);

  std::string script_no_perm = R"(
    local storage = require("redactor.storage")
    function runNoPerm()
      assert(storage.set("k1", "val") == false)
      assert(storage.get("k1") == nil)
      assert(storage.has("k1") == false)
      assert(storage.delete("k1") == false)
      local keys = storage.list()
      assert(#keys == 0)
      return true
    end
  )";
  assert(no_perm->LoadScript("no_perm.lua", script_no_perm));
  assert(no_perm->CallEntry("runNoPerm"));

  // Cleanup
  LuaHostApi::SetActiveRunner({});
  ScriptHost::SetActiveWindow(nullptr, {}, {}, {}, {});
  ScriptHost::SetProjectRootFn({});
  std::filesystem::remove_all(temp_dir);
}
REGISTER_TEST(test_lua_storage_module);

void test_plugin_config_manifest_parsing()
{
  std::string toml_data =
    "[plugin]\n"
    "name = \"config-test-plugin\"\n"
    "version = \"1.0.0\"\n"
    "description = \"Config test\"\n\n"
    "[[configuration]]\n"
    "name = \"editor.tabSize\"\n"
    "title = \"Tab Size\"\n"
    "type = \"integer\"\n"
    "default = \"4\"\n"
    "description = \"Number of spaces per indentation level\"\n\n"
    "[[configuration]]\n"
    "key = \"editor.wordWrap\"\n"
    "title = \"Word Wrap\"\n"
    "type = \"boolean\"\n"
    "default = \"true\"\n"
    "description = \"Wrap lines\"\n\n"
    "[[settings]]\n"
    "id = \"linter.executable\"\n"
    "title = \"Linter Path\"\n"
    "type = \"string\"\n"
    "default = \"/usr/bin/linter\"\n"
    "description = \"Path to linter\"\n\n"
    "[[configuration]]\n"
    "name = \"ui.scale\"\n"
    "title = \"UI Scale\"\n"
    "type = \"number\"\n"
    "default = \"1.25\"\n"
    "description = \"UI Scaling factor\"\n";

  auto manifest = ExtHost::ParseManifest(toml_data);
  assert(manifest.has_value());
  assert(manifest->configuration.size() == 4);

  assert(manifest->configuration[0].name == "editor.tabSize");
  assert(manifest->configuration[0].title == "Tab Size");
  assert(manifest->configuration[0].type == "integer");
  assert(manifest->configuration[0].default_value == "4");
  assert(manifest->configuration[0].description == "Number of spaces per indentation level");

  assert(manifest->configuration[1].name == "editor.wordWrap");
  assert(manifest->configuration[1].title == "Word Wrap");
  assert(manifest->configuration[1].type == "boolean");
  assert(manifest->configuration[1].default_value == "true");

  assert(manifest->configuration[2].name == "ui.scale");
  assert(manifest->configuration[2].title == "UI Scale");
  assert(manifest->configuration[2].type == "number");
  assert(manifest->configuration[2].default_value == "1.25");

  assert(manifest->configuration[3].name == "linter.executable");
  assert(manifest->configuration[3].title == "Linter Path");
  assert(manifest->configuration[3].type == "string");
  assert(manifest->configuration[3].default_value == "/usr/bin/linter");
}
REGISTER_TEST(test_plugin_config_manifest_parsing);

void test_umka_config_module()
{
  std::filesystem::path temp_dir = std::filesystem::temp_directory_path() / "redactor_test_config_umka";
  std::filesystem::remove_all(temp_dir);
  std::filesystem::create_directories(temp_dir);

  RedactorWindow *fake_win = reinterpret_cast<RedactorWindow *>(0x1);
  ScriptHost::SetActiveWindow(fake_win, {}, {}, {}, {});
  ScriptHost::SetProjectRootFn([&](RedactorWindow *) { return temp_dir.string(); });
  ScriptHost::ClearConfigCache();

  std::string plugin = "test_config_umka";
  ScriptHost::SetManifestConfigDefault(plugin, "editor.tabSize", "4");
  ScriptHost::SetManifestConfigType(plugin, "editor.tabSize", "integer");
  ScriptHost::SetManifestConfigDefault(plugin, "editor.wordWrap", "true");
  ScriptHost::SetManifestConfigType(plugin, "editor.wordWrap", "boolean");

  auto runner = RefCnt<UmkaRunner>::Make();
  runner->plugin_name = plugin;
  ScriptHost::SetActiveRunner(runner);
  ScriptHost::RegisterUmkaRunner(plugin, runner);

  std::string script = R"(
import (
  "config.um"
  "report.um"
)

fn onConfigChanged*(key: str, value: str) {
  report::reportStr("onConfigChanged:" + key + "=" + value)
  // Test re-entrancy prevention: setting inside callback should not recurse
  if key == "trigger_reentrant" {
    config::set("reentrant_done", "1")
  }
}

fn runTests*() {
  // 1. Initial / manifest defaults
  report::reportBool(config::has("editor.tabSize"))
  report::reportStr(config::get("editor.tabSize", "2"))
  report::reportBool(config::has("editor.wordWrap"))
  report::reportBool(config::getBool("editor.wordWrap", false))

  // 2. Missing key fallbacks
  report::reportBool(config::has("missing.key"))
  report::reportStr(config::get("missing.key", "fallback"))
  report::reportBool(config::getBool("missing.flag", true))

  // 3. Set and get
  report::reportBool(config::set("custom.option", "custom_val"))
  report::reportBool(config::has("custom.option"))
  report::reportStr(config::get("custom.option", ""))

  report::reportBool(config::setBool("editor.wordWrap", false))
  report::reportBool(config::getBool("editor.wordWrap", true))

  // 4. Invalid key validation
  report::reportBool(config::set("../bad", "val"))
  report::reportBool(config::set("bad key", "val"))
  report::reportBool(config::set("", "val"))

  // 5. Trigger re-entrancy test
  report::reportBool(config::set("trigger_reentrant", "yes"))
}
)";

  assert(runner->Init("main.um", script));
  assert(UmkaHostApi::RegisterConfigModule(*runner));
  assert(RegisterTestReportModule(*runner));
  assert(runner->Compile());

  g_test_log.clear();
  assert(runner->CallEntry("runTests"));

  std::vector<std::string> expected = {
    // 1. Manifest defaults
    "true",
    "4",
    "true",
    "true",
    // 2. Missing
    "false",
    "fallback",
    "true",
    // 3. Set and get
    "onConfigChanged:custom.option=custom_val",
    "true",
    "true",
    "custom_val",
    "onConfigChanged:editor.wordWrap=false",
    "true",
    "false",
    // 4. Invalid keys
    "false",
    "false",
    "false",
    // 5. Re-entrant
    "onConfigChanged:trigger_reentrant=yes",
    "true"
  };

  assert(g_test_log.size() == expected.size());
  for (size_t i = 0; i < expected.size(); ++i) {
    assert(g_test_log[i] == expected[i]);
  }

  // Persistence check: config.toml exists on disk
  std::filesystem::path cfg_file = temp_dir / ".redactor" / "plugins" / plugin / "config.toml";
  assert(std::filesystem::exists(cfg_file));
  auto file_content = FS::ReadRawFileString(cfg_file.string());
  assert(file_content.has_value());
  assert(file_content->find("custom.option = \"custom_val\"") != std::string::npos);
  assert(file_content->find("editor.wordWrap = \"false\"") != std::string::npos);
  assert(file_content->find("reentrant_done = \"1\"") != std::string::npos);

  // Clear memory cache and ensure values reload from disk
  ScriptHost::ClearConfigCache();
  assert(ScriptHost::ConfigGet(plugin, "custom.option", "", fake_win) == "custom_val");
  assert(ScriptHost::ConfigGet(plugin, "editor.wordWrap", "", fake_win) == "false");
  assert(ScriptHost::ConfigGet(plugin, "reentrant_done", "", fake_win) == "1");

  // Cleanup
  ScriptHost::SetActiveRunner({});
  ScriptHost::SetActiveWindow(nullptr, {}, {}, {}, {});
  ScriptHost::SetProjectRootFn({});
  std::filesystem::remove_all(temp_dir);
}
REGISTER_TEST(test_umka_config_module);

void test_lua_config_module()
{
  std::filesystem::path temp_dir = std::filesystem::temp_directory_path() / "redactor_test_config_lua";
  std::filesystem::remove_all(temp_dir);
  std::filesystem::create_directories(temp_dir);

  RedactorWindow *fake_win = reinterpret_cast<RedactorWindow *>(0x1);
  ScriptHost::SetActiveWindow(fake_win, {}, {}, {}, {});
  ScriptHost::SetProjectRootFn([&](RedactorWindow *) { return temp_dir.string(); });
  ScriptHost::ClearConfigCache();

  std::string plugin = "lua_config_plugin";
  ScriptHost::SetManifestConfigDefault(plugin, "enable_lint", "true");
  ScriptHost::SetManifestConfigType(plugin, "enable_lint", "boolean");
  ScriptHost::SetManifestConfigDefault(plugin, "max_lines", "500");
  ScriptHost::SetManifestConfigType(plugin, "max_lines", "integer");
  ScriptHost::SetManifestConfigDefault(plugin, "ratio", "3.14");
  ScriptHost::SetManifestConfigType(plugin, "ratio", "number");

  auto runner = RefCnt<LuaRunner>::Make();
  runner->self_ref = runner;
  assert(runner->Init(plugin));
  assert(runner->RegisterHostModules());
  LuaHostApi::SetActiveRunner(runner);

  std::string script = R"(
    local c1 = require("redactor.config")
    local c2 = require("config")

    events = {}

    function onConfigChanged(key, value)
      table.insert(events, key .. "=" .. tostring(value))
      if key == "reentrant_key" then
        c1.set("nested", "nested_val")
      end
    end

    function runTests()
      -- 1. Check has / has_key / hasKey
      assert(c1.has("enable_lint") == true)
      assert(c2.has_key("max_lines") == true)
      assert(c1.hasKey("ratio") == true)
      assert(c1.has("nonexistent") == false)

      -- 2. Manifest typed defaults
      assert(c1.get("enable_lint") == true)
      assert(type(c1.get("enable_lint")) == "boolean")
      assert(c2.get("max_lines") == 500)
      assert(type(c2.get("max_lines")) == "number")
      assert(math.abs(c1.get("ratio") - 3.14) < 0.001)

      -- 3. Missing keys & fallbacks
      assert(c1.get("nonexistent") == nil)
      assert(c1.get("nonexistent", "fallback") == "fallback")
      assert(c1.get("nonexistent", 42) == 42)
      assert(c1.get("nonexistent", false) == false)

      -- 4. Set values (different types)
      assert(c1.set("enable_lint", false) == true)
      assert(c1.get("enable_lint") == false)

      assert(c2.set("max_lines", 1000) == true)
      assert(c2.get("max_lines") == 1000)

      assert(c1.set("user_title", "My Project") == true)
      assert(c1.get("user_title") == "My Project")

      -- 5. Invalid keys
      assert(c1.set("../evil", "val") == false)
      assert(c1.set("bad space", "val") == false)
      assert(c1.set("", "val") == false)

      -- 6. Re-entrant callback trigger
      assert(c1.set("reentrant_key", "trigger") == true)

      return true
    end

    function getEvents()
      return events
    end
  )";

  assert(runner->LoadScript("test_config.lua", script));
  assert(runner->CallEntry("runTests"));

  // Check callback events
  lua_getglobal(runner->L, "getEvents");
  assert(lua_pcall(runner->L, 0, 1, 0) == LUA_OK);
  assert(lua_istable(runner->L, -1));
  int len = (int)lua_rawlen(runner->L, -1);
  std::vector<std::string> events;
  for (int i = 1; i <= len; ++i) {
    lua_rawgeti(runner->L, -1, i);
    events.push_back(lua_tostring(runner->L, -1));
    lua_pop(runner->L, 1);
  }
  lua_pop(runner->L, 1);

  std::vector<std::string> expected_events = {
    "enable_lint=false",
    "max_lines=1000",
    "user_title=My Project",
    "reentrant_key=trigger"
  };
  assert(events.size() == expected_events.size());
  for (size_t i = 0; i < expected_events.size(); ++i) {
    assert(events[i] == expected_events[i]);
  }

  // Persistence check: config.toml exists on disk
  std::filesystem::path cfg_file = temp_dir / ".redactor" / "plugins" / plugin / "config.toml";
  assert(std::filesystem::exists(cfg_file));
  auto file_content = FS::ReadRawFileString(cfg_file.string());
  assert(file_content.has_value());
  assert(file_content->find("enable_lint = \"false\"") != std::string::npos);
  assert(file_content->find("max_lines = \"1000\"") != std::string::npos);
  assert(file_content->find("user_title = \"My Project\"") != std::string::npos);
  assert(file_content->find("nested = \"nested_val\"") != std::string::npos);

  // Clear memory cache and reload
  ScriptHost::ClearConfigCache();
  assert(ScriptHost::ConfigGet(plugin, "user_title", "", fake_win) == "My Project");
  assert(ScriptHost::ConfigGet(plugin, "nested", "", fake_win) == "nested_val");

  // Cleanup
  LuaHostApi::SetActiveRunner({});
  ScriptHost::SetActiveWindow(nullptr, {}, {}, {}, {});
  ScriptHost::SetProjectRootFn({});
  std::filesystem::remove_all(temp_dir);
}
REGISTER_TEST(test_lua_config_module);

void test_umka_tasks_module()
{
  RedactorWindow *fake_win = reinterpret_cast<RedactorWindow *>(0x1);
  TaskHost task_host;
  ConsentGate task_consent;
  AllowTasks(task_host, task_consent);
  ScriptHost::SetTaskHost(&task_host);
  ScriptHost::SetActiveWindow(fake_win, {}, {}, {}, {});

  // 1. Untrusted runner without "tasks" permission
  auto no_perm_runner = RefCnt<UmkaRunner>::Make();
  no_perm_runner->plugin_name = "untrusted_plugin";
  no_perm_runner->capabilities = CapsOf({});
  ScriptHost::SetActiveRunner(no_perm_runner);

  std::string no_perm_script = R"(
import (
  "tasks.um"
  "report.um"
)

fn runNoPerm*() {
  report::reportBool(tasks::permitted())
  args := make([]str, 1)
  args[0] = "hello"
  report::reportInt(tasks::spawn("echo", args, ""))
}
)";

  assert(no_perm_runner->Init("no_perm.um", no_perm_script));
  assert(UmkaHostApi::RegisterTasksModule(*no_perm_runner));
  assert(RegisterTestReportModule(*no_perm_runner));
  assert(no_perm_runner->Compile());

  g_test_log.clear();
  assert(no_perm_runner->CallEntry("runNoPerm"));
  assert(g_test_log.size() == 2);
  assert(g_test_log[0] == "false");
  assert(g_test_log[1] == "0");

  // 2. Permitted runner
  auto runner = RefCnt<UmkaRunner>::Make();
  runner->plugin_name = "task_plugin";
  runner->capabilities = CapsOf({"tasks"});
  ScriptHost::SetActiveRunner(runner);

  std::string script = R"(
import (
  "tasks.um"
  "report.um"
)

fn onTaskResult*(taskId: int, exitCode: int, output: str) {
  report::reportStr("callback_received")
  report::reportInt(exitCode)
  report::reportStr(output)
}

fn runTests*() {
  report::reportBool(tasks::permitted())
  args := make([]str, 1)
  args[0] = "hello_umka_tasks"
  taskId := tasks::spawn("echo", args, "")
  report::reportBool(taskId > 0)
  report::reportBool(tasks::cancel(999999))
}
)";

  assert(runner->Init("main.um", script));
  assert(UmkaHostApi::RegisterTasksModule(*runner));
  assert(RegisterTestReportModule(*runner));
  assert(runner->Compile());

  g_test_log.clear();
  assert(runner->CallEntry("runTests"));
  assert(g_test_log.size() == 3);
  assert(g_test_log[0] == "true");
  assert(g_test_log[1] == "true");
  assert(g_test_log[2] == "false"); // cancel invalid task returns false

  // Now pump the results to the runner
  int delivered = 0;
  task_host.Pump(fake_win,
    [&](const RefCnt<UmkaRunner> &r, const TaskResult &res) {
      delivered++;
      ScriptHost::SetActiveRunner(r);
      assert(r->CallEntryWithArgs("onTaskResult",
        {UmkaArg::Int(res.task_id), UmkaArg::Int(res.exit_code), UmkaArg::Str(res.output)}));
    });

  assert(delivered == 1);
  assert(g_test_log.size() == 6);
  assert(g_test_log[3] == "callback_received");
  assert(g_test_log[4] == "0");
  assert(g_test_log[5].find("hello_umka_tasks") != std::string::npos);

  // Cleanup
  ScriptHost::SetTaskHost(nullptr);
  ScriptHost::SetActiveRunner({});
  ScriptHost::SetActiveWindow(nullptr, {}, {}, {}, {});
}
REGISTER_TEST(test_umka_tasks_module);

#if !defined(_WIN32) && !defined(__EMSCRIPTEN__)
// A plugin's program gets none of the editor's open files or sockets: with a
// file left open at fd 250 without close-on-exec (as ixwebsocket leaves the
// server's sockets), the task sees only stdin, stdout and stderr.
void test_umka_task_gets_no_editor_fds()
{
  RedactorWindow *fake_win = reinterpret_cast<RedactorWindow *>(0x1);
  TaskHost task_host;
  ConsentGate task_consent;
  AllowTasks(task_host, task_consent);
  ScriptHost::SetTaskHost(&task_host);
  ScriptHost::SetActiveWindow(fake_win, {}, {}, {}, {});

  auto runner = RefCnt<UmkaRunner>::Make();
  runner->plugin_name = "fd_plugin";
  runner->capabilities = CapsOf({"tasks"});
  ScriptHost::SetActiveRunner(runner);
  std::string script = R"(
import (
  "tasks.um"
  "report.um"
)
fn onTaskResult*(taskId: int, exitCode: int, output: str) {
  report::reportStr(output)
}
fn run*() {
  args := make([]str, 2)
  args[0] = "-c"
  args[1] = "ls /proc/$$/fd"
  report::reportBool(tasks::spawn("sh", args, "") > 0)
}
)";
  assert(runner->Init("fd.um", script));
  assert(UmkaHostApi::RegisterTasksModule(*runner));
  assert(RegisterTestReportModule(*runner));
  assert(runner->Compile());

  int tmp = open("/dev/null", O_RDONLY);  // no O_CLOEXEC on purpose
  int leak = fcntl(tmp, F_DUPFD, 250);
  close(tmp);
  assert(leak == 250);

  g_test_log.clear();
  assert(runner->CallEntry("run"));
  assert(g_test_log.size() == 1 && g_test_log[0] == "true");
  int delivered = 0;
  for (int i = 0; i < 250 && delivered == 0; i++) {
    task_host.Pump(fake_win, [&](const RefCnt<UmkaRunner> &r, const TaskResult &res) {
      delivered++;
      ScriptHost::SetActiveRunner(r);
      assert(r->CallEntryWithArgs("onTaskResult",
        {UmkaArg::Int(res.task_id), UmkaArg::Int(res.exit_code), UmkaArg::Str(res.output)}));
    });
    if (delivered == 0) std::this_thread::sleep_for(std::chrono::milliseconds(20));
  }
  close(leak);
  assert(delivered == 1 && g_test_log.size() == 2);
  std::istringstream in(g_test_log[1]);
  std::set<std::string> fds;
  std::string word;
  while (in >> word) fds.insert(word);
  assert(fds == (std::set<std::string>{"0", "1", "2"}));

  ScriptHost::SetTaskHost(nullptr);
  ScriptHost::SetActiveRunner({});
  ScriptHost::SetActiveWindow(nullptr, {}, {}, {}, {});
}
REGISTER_TEST(test_umka_task_gets_no_editor_fds);
#endif

// What a plugin's program reads on stdin: spawnWithInput hands it the text, a
// large one too (a pipe fed by a blocking write would deadlock once the output
// fills), and no file of it is left behind. "@umka" runs the interpreter that
// ships with the app, so a plugin can run an Umka program with input.
void test_umka_tasks_stdin_and_bundled_umka()
{
  namespace fs = std::filesystem;
  RedactorWindow *fake_win = reinterpret_cast<RedactorWindow *>(0x1);
  TaskHost task_host;
  ConsentGate task_consent;
  AllowTasks(task_host, task_consent);
  task_host.umka_cli = Paths::BundledTool("umka");
  assert(!task_host.umka_cli.empty());  // built next to the test binary (CMake: umka-cli)
  ScriptHost::SetTaskHost(&task_host);
  ScriptHost::SetActiveWindow(fake_win, {}, {}, {}, {});

  auto count_stdin_files = []() {
    int n = 0;
    for (const auto &entry : fs::directory_iterator(fs::temp_directory_path())) {
      if (entry.path().filename().string().rfind("redactor-stdin-", 0) == 0) n++;
    }
    return n;
  };
  int stdin_files_before = count_stdin_files();

  auto runner = RefCnt<UmkaRunner>::Make();
  runner->plugin_name = "stdin_plugin";
  runner->capabilities = CapsOf({"tasks"});
  ScriptHost::SetActiveRunner(runner);

  fs::path dir = fs::temp_directory_path() / "test_tasks_stdin";
  fs::remove_all(dir);
  fs::create_directories(dir);
  std::ofstream(dir / "double.um") << "fn main() {\n  var n: int32\n  scanf(\"%d\", &n)\n  printf(\"%d\\n\", n * 2)\n}\n";

  std::string big;
  while (big.size() < 1000000) big += "a line of text that is repeated to fill a megabyte\n";

  std::string script = R"(
import (
  "tasks.um"
  "report.um"
)

fn runAll*(dir: str, big: str) {
  none := make([]str, 0)
  report::reportBool(tasks::spawnWithInput("cat", none, "", "hello\nworld\n", 0) > 0)
  report::reportBool(tasks::spawnWithInput("cat", none, "", big, 0) > 0)
  script := make([]str, 1)
  script[0] = dir + "/double.um"
  report::reportBool(tasks::spawnWithInput("@umka", script, "", "21\n", 0) > 0)
  report::reportBool(tasks::spawnWithInput("@umka", script, "", "", 0) > 0)
  report::reportBool(tasks::spawn("cat", none, "") > 0)
}
)";
  assert(runner->Init("main.um", script));
  assert(UmkaHostApi::RegisterTasksModule(*runner));
  assert(RegisterTestReportModule(*runner));
  assert(runner->Compile());

  g_test_log.clear();
  assert(runner->CallEntryWithArgs("runAll", {UmkaArg::Str(dir.string()), UmkaArg::Str(big)}));
  assert(g_test_log.size() == 5);
  for (const std::string &line : g_test_log) assert(line == "true");

  // Tasks run inline here (no job pool), so everything has finished.
  std::map<int, TaskResult> results;
  task_host.Pump(fake_win, [&](const RefCnt<UmkaRunner> &, const TaskResult &res) { results[res.task_id] = res; });
  assert(results.size() == 5);
  std::vector<TaskResult> by_order;
  for (auto &[id, res] : results) by_order.push_back(res);

  assert(by_order[0].exit_code == 0 && by_order[0].output == "hello\nworld\n");
  assert(by_order[1].exit_code == 0 && by_order[1].output == big);
  assert(by_order[2].exit_code == 0 && by_order[2].output == "42\n");
  // No input: the program sees an empty stdin, not the editor's.
  assert(by_order[3].exit_code == 0 && by_order[3].output == "0\n");
  assert(by_order[4].exit_code == 0 && by_order[4].output.empty());  // spawn(): stdin is empty too

  assert(count_stdin_files() == stdin_files_before);
  fs::remove_all(dir);
  ScriptHost::SetTaskHost(nullptr);
  ScriptHost::SetActiveRunner({});
  ScriptHost::SetActiveWindow(nullptr, {}, {}, {}, {});
}
REGISTER_TEST(test_umka_tasks_stdin_and_bundled_umka);

// A bundled program is found next to the executable, then the directory above
// it (the build tree runs build/RelWithDebInfo/redactor with build/umka), then
// the resource root; and not at all when it isn't there.
void test_find_bundled_tool()
{
  namespace fs = std::filesystem;
  fs::path base = fs::temp_directory_path() / "test_bundled_tool";
  fs::remove_all(base);
  fs::create_directories(base / "build" / "RelWithDebInfo");
  fs::create_directories(base / "root");
  fs::create_directories(base / "elsewhere");
  std::string exe_dir = (base / "build" / "RelWithDebInfo").string() + "/";  // as SDL_GetBasePath gives it

  assert(Paths::FindBundledTool("umka", exe_dir, "").empty());
  std::ofstream(base / "root" / "umka") << "x";
  assert(Paths::FindBundledTool("umka", exe_dir, (base / "root").string()) == (base / "root" / "umka").string());
  std::ofstream(base / "build" / "umka") << "x";  // the directory above beats the resource root
  assert(Paths::FindBundledTool("umka", exe_dir, (base / "root").string()) == (base / "build" / "umka").string());
  std::ofstream(base / "build" / "RelWithDebInfo" / "umka") << "x";  // next to the executable beats both
  assert(Paths::FindBundledTool("umka", exe_dir, (base / "root").string()) == (base / "build" / "RelWithDebInfo" / "umka").string());
  // A Windows build has it as umka.exe.
  std::ofstream(base / "elsewhere" / "umka.exe") << "x";
  assert(Paths::FindBundledTool("umka", (base / "elsewhere").string(), "") == (base / "elsewhere" / "umka.exe").string());
  assert(Paths::FindBundledTool("nothing-by-this-name", exe_dir, (base / "root").string()).empty());
  fs::remove_all(base);
}
REGISTER_TEST(test_find_bundled_tool);

// A task given a time limit is stopped when it runs past it, and says so.
void test_umka_tasks_time_limit()
{
  RedactorWindow *fake_win = reinterpret_cast<RedactorWindow *>(0x1);
  TaskHost task_host;
  ConsentGate task_consent;
  AllowTasks(task_host, task_consent);
  ScriptHost::SetTaskHost(&task_host);
  ScriptHost::SetActiveWindow(fake_win, {}, {}, {}, {});
  auto runner = RefCnt<UmkaRunner>::Make();
  runner->plugin_name = "limit_plugin";
  runner->capabilities = CapsOf({"tasks"});
  ScriptHost::SetActiveRunner(runner);

  std::string script = R"UM(
import (
  "tasks.um"
  "report.um"
)

fn run*() {
  args := make([]str, 1)
  args[0] = "30"
  report::reportBool(tasks::spawnWithInput("sleep", args, "", "", 300) > 0)
}
)UM";
  assert(runner->Init("main.um", script));
  assert(UmkaHostApi::RegisterTasksModule(*runner));
  assert(RegisterTestReportModule(*runner));
  assert(runner->Compile());

  g_test_log.clear();
  auto start = std::chrono::steady_clock::now();
  assert(runner->CallEntry("run"));
  TaskResult got;
  int delivered = 0;
  task_host.Pump(fake_win, [&](const RefCnt<UmkaRunner> &, const TaskResult &res) { got = res; delivered++; });
  auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();
  assert(delivered == 1 && got.timed_out && got.exit_code == -1);
  assert(ms < 10000);  // not the 30 seconds the program asked for, nor the default limit

  ScriptHost::SetTaskHost(nullptr);
  ScriptHost::SetActiveRunner({});
  ScriptHost::SetActiveWindow(nullptr, {}, {}, {}, {});
}
REGISTER_TEST(test_umka_tasks_time_limit);

// workspace::readText reads a file of the project folder for a plugin that
// asked for "files", and nothing outside the folder, however it is spelled.
void test_umka_workspace_read_text()
{
  namespace fs = std::filesystem;
  fs::path base = fs::temp_directory_path() / "test_read_text";
  fs::remove_all(base);
  fs::create_directories(base / "project" / "sub");
  std::ofstream(base / "project" / "a.txt") << "hello";
  std::ofstream(base / "project" / "sub" / "b.txt") << "nested";
  std::ofstream(base / "secret.txt") << "outside the folder";
  std::ofstream(base / "project" / "big.bin") << std::string(4 * 1024 * 1024 + 1, 'x');
  std::error_code ec;
  fs::create_symlink(base / "secret.txt", base / "project" / "link_out.txt", ec);
  bool have_links = !ec;
  fs::create_symlink(base / "project" / "a.txt", base / "project" / "link_in.txt", ec);

  RedactorWindow *fake_win = reinterpret_cast<RedactorWindow *>(0x1);
  std::string root = (base / "project").string();
  auto mock_root = [root](RedactorWindow *) -> std::string { return root; };
  ScriptHost::SetActiveWindow(fake_win, nullptr, {}, {}, {}, nullptr, nullptr, mock_root);

  std::string script = R"UM(
import (
  "workspace.um"
  "report.um"
)

fn run*(outside: str) {
  report::reportStr(workspace::readText("a.txt"))
  report::reportStr(workspace::readText("sub/b.txt"))
  report::reportStr(workspace::readText("./sub/../a.txt"))
  report::reportStr(workspace::readText("link_in.txt"))
  report::reportStr(workspace::readText("nothing.txt"))
  report::reportStr(workspace::readText("sub"))
  report::reportStr(workspace::readText(""))
  report::reportStr(workspace::readText("big.bin"))
  report::reportStr(workspace::readText("../secret.txt"))
  report::reportStr(workspace::readText("sub/../../secret.txt"))
  report::reportStr(workspace::readText(outside))
  report::reportStr(workspace::readText("link_out.txt"))
}
)UM";

  auto run_with = [&](std::vector<std::string> permissions) {
    auto runner = RefCnt<UmkaRunner>::Make();
    runner->plugin_name = "reader";
    runner->capabilities = CapsOf(permissions);
    ScriptHost::SetActiveRunner(runner);
    assert(runner->Init("main.um", script));
    assert(UmkaHostApi::RegisterWorkspaceModule(*runner));
    assert(RegisterTestReportModule(*runner));
    assert(runner->Compile());
    g_test_log.clear();
    assert(runner->CallEntryWithArgs("run", {UmkaArg::Str((base / "secret.txt").string())}));
    return g_test_log;
  };

  std::vector<std::string> allowed = run_with({"files"});
  assert(allowed.size() == 12);
  assert(allowed[0] == "hello" && allowed[1] == "nested" && allowed[2] == "hello");
  assert(!have_links || allowed[3] == "hello");     // a link that stays inside is fine
  for (int i = 4; i <= 7; i++) assert(allowed[i].empty());   // missing, a folder, no path, over 4 MB
  assert(allowed[8].empty() && allowed[9].empty() && allowed[10].empty());  // out through .., absolute
  assert(allowed[11].empty());                      // out through a link

  // Without the permission nothing is readable, though the files are there.
  std::vector<std::string> denied = run_with({});
  assert(denied.size() == 12);
  for (const std::string &line : denied) assert(line.empty());

  ScriptHost::SetActiveRunner({});
  ScriptHost::SetActiveWindow(nullptr, {}, {}, {}, {});
  fs::remove_all(base);
}
REGISTER_TEST(test_umka_workspace_read_text);

// workspace::installCourse copies a course the editor bundles into the user's
// course folder (once: what the learner has done there is never overwritten),
// and workspace::openFolder makes a folder the project. Both are for plugins
// with "files", and a course name can't name a path.
void test_umka_workspace_install_course_and_open_folder()
{
  namespace fs = std::filesystem;
  fs::path base = fs::temp_directory_path() / "test_install_course";
  fs::remove_all(base);
  fs::create_directories(base / "bundled" / "mini" / "exercises");
  fs::create_directories(base / "bundled" / "empty");
  std::ofstream(base / "bundled" / "mini" / "exercises.json") << "[]";
  std::ofstream(base / "bundled" / "mini" / "exercises" / "a.um") << "fn main() {}\n";
  std::ofstream(base / "bundled" / "stray.txt") << "not a course";

  ScriptHost::SetCourseDirs((base / "bundled").string(), (base / "installed").string());
  std::string opened_path;
  RedactorWindow *opened_in = nullptr;
  RedactorWindow *fake_win = reinterpret_cast<RedactorWindow *>(0x1);
  ScriptHost::SetOpenFolderFn([&](RedactorWindow *window, const std::string &path) {
    opened_in = window;
    opened_path = path;
  });
  ScriptHost::SetActiveWindow(fake_win, {}, {}, {}, {});

  std::string script = R"UM(
import (
  "workspace.um"
  "report.um"
)

fn run*(dir: str) {
  report::reportStr(workspace::installCourse("mini"))
  report::reportStr(workspace::installCourse("mini"))      // again: as it is now
  report::reportStr(workspace::installCourse("nope"))      // no such course
  report::reportStr(workspace::installCourse("stray.txt")) // not a folder
  report::reportStr(workspace::installCourse(""))
  report::reportStr(workspace::installCourse("../mini"))
  report::reportStr(workspace::installCourse("mini/exercises"))
  report::reportStr(workspace::installCourse("mini "))
  report::reportBool(workspace::openFolder(dir))
  report::reportBool(workspace::openFolder(dir + "/does-not-exist"))
  report::reportBool(workspace::openFolder(""))
  report::reportBool(workspace::openFolder(dir + "/bundled/stray.txt"))   // a file, not a folder
}
)UM";

  auto run_with = [&](std::vector<std::string> permissions) {
    auto runner = RefCnt<UmkaRunner>::Make();
    runner->plugin_name = "courses";
    runner->capabilities = CapsOf(permissions);
    ScriptHost::SetActiveRunner(runner);
    assert(runner->Init("main.um", script));
    assert(UmkaHostApi::RegisterWorkspaceModule(*runner));
    assert(RegisterTestReportModule(*runner));
    assert(runner->Compile());
    g_test_log.clear();
    assert(runner->CallEntryWithArgs("run", {UmkaArg::Str(base.string())}));
    return g_test_log;
  };

  // Without the permission: nothing is copied or opened.
  std::vector<std::string> denied = run_with({});
  assert(denied.size() == 12);
  for (int i = 0; i < 8; i++) assert(denied[i].empty());
  for (int i = 8; i < 12; i++) assert(denied[i] == "false");
  assert(!fs::exists(base / "installed") && opened_path.empty());

  std::string installed = (base / "installed" / "mini").string();
  std::vector<std::string> allowed = run_with({"files"});
  assert(allowed.size() == 12);
  assert(allowed[0] == installed && allowed[1] == installed);
  for (int i = 2; i < 8; i++) assert(allowed[i].empty());
  assert(ReadAllText(base / "installed" / "mini" / "exercises.json") == "[]");
  assert(fs::is_regular_file(base / "installed" / "mini" / "exercises" / "a.um"));
  assert(allowed[8] == "true" && allowed[9] == "false" && allowed[10] == "false" && allowed[11] == "false");
  assert(opened_in == fake_win && opened_path == base.string());

  // The learner's work in the installed copy survives another install.
  std::ofstream(base / "installed" / "mini" / "exercises" / "a.um") << "fn main() { /* mine */ }\n";
  run_with({"files"});
  assert(ReadAllText(base / "installed" / "mini" / "exercises" / "a.um").find("mine") != std::string::npos);

  ScriptHost::SetCourseDirs("", "");
  ScriptHost::SetOpenFolderFn(nullptr);
  ScriptHost::SetActiveRunner({});
  ScriptHost::SetActiveWindow(nullptr, {}, {}, {}, {});
  fs::remove_all(base);
}
REGISTER_TEST(test_umka_workspace_install_course_and_open_folder);

// The course that ships with the editor is complete: every exercise has its
// starter (still marked not done) and its solution, a unique id, and something
// to check the output against.
void test_bundled_course_is_complete()
{
  namespace fs = std::filesystem;
  fs::path course = Paths::Resource("courses/umka");
  if (!fs::is_regular_file(course / "exercises.json")) return;  // not run from the source tree

  std::string manifest = ReadAllText(course / "exercises.json");
  cJSON *root = cJSON_ParseWithOpts(manifest.c_str(), nullptr, 1);
  assert(root && cJSON_IsArray(root) && cJSON_GetArraySize(root) > 0);
  std::set<std::string> ids;
  cJSON *entry = nullptr;
  cJSON_ArrayForEach(entry, root) {
    auto text = [&](const char *key) -> std::string {
      cJSON *item = cJSON_GetObjectItemCaseSensitive(entry, key);
      return cJSON_IsString(item) && item->valuestring ? item->valuestring : "";
    };
    std::string id = text("id");
    assert(!id.empty() && ids.insert(id).second);
    assert(!text("name").empty() && !text("hint").empty());
    for (const char *key : {"path", "solution"}) {
      assert(fs::is_regular_file(course / text(key)));
    }
    assert(ReadAllText(course / text("path")).find("// I AM NOT DONE") != std::string::npos);
    assert(ReadAllText(course / text("solution")).find("// I AM NOT DONE") == std::string::npos);
    std::string mode = text("mode");
    if (mode == "regex") {
      cJSON *patterns = cJSON_GetObjectItemCaseSensitive(entry, "patterns");
      assert(cJSON_IsArray(patterns) && cJSON_GetArraySize(patterns) > 0);
    } else {
      assert(mode == "exact" && cJSON_GetObjectItemCaseSensitive(entry, "expected"));
    }
  }
  cJSON_Delete(root);
  assert(ids.size() >= 49);
}
REGISTER_TEST(test_bundled_course_is_complete);

#if REDACTOR_QUICKJS
// json.um reads a JSON text by path; regex.um tests a pattern (JavaScript's
// syntax, as in the find bar). Both are for plugins that read data: a lesson
// reads its course's manifest and checks a program's output.
void test_umka_json_and_regex_modules()
{
  auto runner = RefCnt<UmkaRunner>::Make();
  runner->plugin_name = "data_plugin";
  ScriptHost::SetActiveRunner(runner);

  std::string script = R"UM(
import (
  "json.um"
  "regex.um"
  "report.um"
)

fn run*() {
  doc := `[{"id":"a","n":3,"ok":true,"tags":["x","y"],"nest":{"k":"v","list":[{"z":1.5}]}},{"id":"b\n\"q\"","n":-7,"ok":false,"tags":[]}]`

  report::reportBool(json::isValid(doc))
  report::reportBool(json::isValid("[1,"))
  report::reportBool(json::isValid(""))

  report::reportInt(json::getLen(doc, ""))
  report::reportStr(json::getStr(doc, "[0].id"))
  report::reportStr(json::getStr(doc, "[1].id"))
  report::reportInt(json::getInt(doc, "[0].n", 99))
  report::reportInt(json::getInt(doc, "[1].n", 99))
  report::reportInt(json::getInt(doc, "[1].missing", 99))
  report::reportBool(json::getBool(doc, "[0].ok", false))
  report::reportBool(json::getBool(doc, "[1].ok", true))
  report::reportInt(json::getLen(doc, "[0].tags"))
  report::reportInt(json::getLen(doc, "[1].tags"))
  report::reportStr(json::getStr(doc, "[0].tags[1]"))
  report::reportStr(json::getStr(doc, "[0].nest.k"))
  report::reportReal(json::getReal(doc, "[0].nest.list[0].z", 0.0))
  report::reportBool(json::has(doc, "[0].nest"))
  report::reportBool(json::has(doc, "[0].nope"))
  report::reportBool(json::has(doc, "[5]"))
  report::reportInt(json::getLen(doc, "[0].id"))          // not a container
  report::reportInt(json::getLen(doc, "[0].nope"))        // missing
  report::reportStr(json::getStr(doc, "[0].n"))           // a number as text
  report::reportStr(json::getStr(doc, "[0].tags"))        // a container: nothing
  report::reportStr(json::getStr("not json", "x"))

  report::reportBool(regex::test("Word counts \\(9 unique", "Word counts (9 unique words)", false))
  report::reportBool(regex::test("to\\s*:\\s*4", "to : 4\nbe: 3", false))
  report::reportBool(regex::test("TO", "to be", false))
  report::reportBool(regex::test("TO", "to be", true))
  report::reportBool(regex::test("^be", "to\nbe", false))
  report::reportBool(regex::test("zzz", "to be", false))
  report::reportBool(regex::test("(", "to be", false))     // an invalid pattern matches nothing
  report::reportBool(regex::isValid("a(b|c)+"))
  report::reportBool(regex::isValid("("))
}
)UM";
  assert(runner->Init("main.um", script));
  assert(UmkaHostApi::RegisterJsonModule(*runner));
  assert(UmkaHostApi::RegisterRegexModule(*runner));
  assert(RegisterTestReportModule(*runner));
  assert(runner->Compile());

  g_test_log.clear();
  assert(runner->CallEntry("run"));
  std::vector<std::string> expected = {
    "true", "false", "false",                      // valid
    "2", "a", "b\n\"q\"", "3", "-7", "99",        // ids, numbers, fallback
    "true", "false",                               // bools
    "2", "0", "y", "v", std::to_string(1.5),       // lengths, nested
    "true", "false", "false",                      // has
    "-1", "-1", "3", "", "",                       // non-container, missing, number text
    "true", "true", "false", "true", "true", "false", "false", "true", "false",
  };
  for (size_t i = 0; i < expected.size() && i < g_test_log.size(); i++) {
    if (g_test_log[i] != expected[i]) printf("result %zu: [%s], expected [%s]\n", i, g_test_log[i].c_str(), expected[i].c_str());
  }
  assert(g_test_log == expected);
  ScriptHost::SetActiveRunner({});
}
REGISTER_TEST(test_umka_json_and_regex_modules);
#endif

void test_lua_tasks_module()
{
  RedactorWindow *fake_win = reinterpret_cast<RedactorWindow *>(0x1);
  TaskHost task_host;
  ConsentGate task_consent;
  AllowTasks(task_host, task_consent);
  ScriptHost::SetTaskHost(&task_host);
  ScriptHost::SetActiveWindow(fake_win, {}, {}, {}, {});

  // 1. Untrusted runner without "tasks" permission
  auto no_perm = RefCnt<LuaRunner>::Make();
  no_perm->self_ref = no_perm;
  no_perm->plugin_name = "untrusted_lua";
  no_perm->capabilities = CapsOf({});
  assert(no_perm->Init("no_perm.lua"));
  assert(no_perm->RegisterHostModules());
  LuaHostApi::SetActiveRunner(no_perm);

  std::string no_perm_script = R"(
    local tasks = require("redactor.tasks")
    function runNoPerm()
      assert(tasks.permitted() == false)
      assert(tasks.spawn("echo", {"hello"}) == nil)
      assert(tasks.execute("echo", {"hello"}, function() end) == nil)
      return true
    end
  )";
  assert(no_perm->LoadScript("no_perm.lua", no_perm_script));
  assert(no_perm->CallEntry("runNoPerm"));

  // 2. Permitted runner
  auto runner = RefCnt<LuaRunner>::Make();
  runner->self_ref = runner;
  runner->plugin_name = "lua_task_plugin";
  runner->capabilities = CapsOf({"tasks"});
  assert(runner->Init("tasks.lua"));
  assert(runner->RegisterHostModules());
  LuaHostApi::SetActiveRunner(runner);

  std::string script = R"(
    local t1 = require("redactor.tasks")
    local t2 = require("tasks")

    cb_exit_code = -1
    cb_output = ""
    global_task_id = -1
    global_exit_code = -1
    global_output = ""

    function onTaskResult(taskId, exitCode, output)
      global_task_id = taskId
      global_exit_code = exitCode
      global_output = output
    end

    function runTests()
      assert(t1.permitted() == true)
      assert(t2.permitted() == true)
      assert(t1.cancel(999999) == false)
      assert(t1.isRunning(999999) == false)
      assert(t2.is_running(999999) == false)

      -- 1. Execute with callback
      local id1 = t1.execute("echo", {"lua_callback_output"}, function(exit_code, output)
        cb_exit_code = exit_code
        cb_output = output
      end)
      assert(id1 ~= nil and id1 > 0)

      -- 2. Spawn with global onTaskResult
      local id2 = t2.spawn("echo", {"lua_global_output"})
      assert(id2 ~= nil and id2 > 0)

      return true
    end

    function checkResults()
      assert(cb_exit_code == 0)
      assert(string.find(cb_output, "lua_callback_output") ~= nil)
      assert(global_exit_code == 0)
      assert(string.find(global_output, "lua_global_output") ~= nil)
      return true
    end
  )";

  assert(runner->LoadScript("tasks.lua", script));
  assert(runner->CallEntry("runTests"));

  // Pump results to the Lua runner
  int delivered = 0;
  task_host.Pump(fake_win,
    {},
    [&](const RefCnt<LuaRunner> &r, const TaskResult &res, int cb_ref) {
      delivered++;
      LuaHostApi::SetActiveRunner(r);
      assert(r->CallTaskResult(res.task_id, res.exit_code, res.output, cb_ref));
    });

  assert(delivered == 2);
  assert(runner->CallEntry("checkResults"));

  // Cleanup
  ScriptHost::SetTaskHost(nullptr);
  LuaHostApi::SetActiveRunner({});
  ScriptHost::SetActiveWindow(nullptr, {}, {}, {}, {});
}
REGISTER_TEST(test_lua_tasks_module);

// A script timeout of 0 or less keeps the 30 s default (not "no deadline"),
// and a large one is capped at 10 minutes. Both bindings share this rule.
void test_script_task_timeout_default_and_cap()
{
  auto spec = [](long long timeout_ms) {
    ScriptTaskSpec s;
    s.command = "echo";
    s.timeout_ms = timeout_ms;
    return MakeScriptTaskRequest(std::move(s));
  };
  assert(spec(0).timeout_ms == 30000);
  assert(spec(-1).timeout_ms == 30000);
  assert(spec(1500).timeout_ms == 1500);
  assert(spec(600000).timeout_ms == 600000);
  assert(spec(9000000).timeout_ms == 600000);

  // The Lua binding passes timeout_ms = 0 through the same builder: the task
  // still runs to completion under the default deadline.
  TaskHost task_host;
  ConsentGate task_consent;
  AllowTasks(task_host, task_consent);
  ScriptHost::SetTaskHost(&task_host);
  ScriptHost::SetActiveWindow(reinterpret_cast<RedactorWindow *>(0x1), {}, {}, {}, {});
  auto runner = RefCnt<LuaRunner>::Make();
  runner->self_ref = runner;
  runner->plugin_name = "lua_task_timeout_zero";
  runner->capabilities = CapsOf({"tasks"});
  assert(runner->Init("timeout_zero.lua"));
  assert(runner->RegisterHostModules());
  LuaHostApi::SetActiveRunner(runner);
  std::string script = R"(
    local tasks = require("redactor.tasks")
    function runZero()
      local id = tasks.execute("echo", {"hi"}, { timeout_ms = 0 }, function(code, output)
        assert(code == 0)
      end)
      assert(type(id) == "number" and id > 0)
      return true
    end
  )";
  assert(runner->LoadScript("timeout_zero.lua", script));
  assert(runner->CallEntry("runZero"));
  ScriptHost::SetActiveRunner({});
  ScriptHost::SetTaskHost(nullptr);
}
REGISTER_TEST(test_script_task_timeout_default_and_cap);

void test_lua_async_process_module()
{
  RedactorWindow *fake_win = reinterpret_cast<RedactorWindow *>(0x1);
  TaskHost task_host;
  ConsentGate task_consent;
  AllowTasks(task_host, task_consent);
  ScriptHost::SetTaskHost(&task_host);
  ScriptHost::SetActiveWindow(fake_win, {}, {}, {}, {});

  // Without permission, process.exec resumes with exit code -1 instead of hanging.
  auto no_perm = RefCnt<LuaRunner>::Make();
  no_perm->self_ref = no_perm;
  no_perm->plugin_name = "async_untrusted";
  no_perm->capabilities = CapsOf({});
  assert(no_perm->Init("async_no_perm.lua"));
  assert(no_perm->RegisterHostModules());
  LuaHostApi::SetActiveRunner(no_perm);
  assert(no_perm->LoadScript("async_no_perm.lua", R"(
    local async = require("async")
    local process = require("process")
    function runNoPerm()
      assert(not pcall(async.await, process.exec("echo", {"x"})))
      done_code = nil
      async.run(function()
        local code = async.await(process.exec("echo", {"x"}))
        done_code = code
      end)
      assert(done_code == -1)
      return true
    end
  )"));
  assert(no_perm->CallEntry("runNoPerm"));

  auto runner = RefCnt<LuaRunner>::Make();
  runner->self_ref = runner;
  runner->plugin_name = "async_plugin";
  runner->capabilities = CapsOf({"tasks"});
  assert(runner->Init("async.lua"));
  assert(runner->RegisterHostModules());
  LuaHostApi::SetActiveRunner(runner);

  assert(runner->LoadScript("async.lua", R"(
    local async = require("redactor.async")
    local process = require("redactor.process")
    finished = false
    first_out, second_code = nil, nil

    function start()
      async.run(function()
        -- Two awaits in a row: the second starts only after the first returns.
        local code, out = async.await(process.exec("echo", {"async_first"}))
        assert(code == 0)
        first_out = out
        local code2 = async.await(process.exec("sh", {"-c", "exit 3"}))
        second_code = code2
        finished = true
      end)
      return finished
    end

    function check()
      assert(finished)
      assert(string.find(first_out, "async_first") ~= nil)
      assert(second_code == 3)
      return true
    end
  )"));

  assert(runner->CallEntry("start"));

  // Each Pump delivers the answers queued so far; the second process starts
  // only when the first one's answer resumes the coroutine.
  for (int round = 0; round < 4; round++) {
    task_host.Pump(fake_win,
      {},
      [&](const RefCnt<LuaRunner> &r, const TaskResult &res, int cb_ref) {
        LuaHostApi::SetActiveRunner(r);
        assert(r->CallTaskResult(res.task_id, res.exit_code, res.output, cb_ref));
      });
  }

  assert(runner->CallEntry("check"));

  ScriptHost::SetTaskHost(nullptr);
  LuaHostApi::SetActiveRunner({});
  ScriptHost::SetActiveWindow(nullptr, {}, {}, {}, {});
}
REGISTER_TEST(test_lua_async_process_module);

void test_lua_events_on_key_and_buffer_aliases()
{
  auto runner = RefCnt<LuaRunner>::Make();
  runner->self_ref = runner;
  runner->plugin_name = "events_plugin";
  assert(runner->Init("events.lua"));
  assert(runner->RegisterHostModules());
  LuaHostApi::SetActiveRunner(runner);

  assert(runner->LoadScript("events.lua", R"(
    local events = require("redactor.events")
    keys = ""
    opened, edited, saved = nil, nil, nil

    function setup()
      events.on_key(function(k) keys = keys .. k .. ";" end)
      events.on_buffer_open(function(p) opened = p end)
      events.on_buffer_edit(function(p) edited = p end)
      events.on_buffer_save(function(p) saved = p end)
      return true
    end

    function check()
      assert(keys == "ctrl+s;escape;")
      assert(opened == "/a.txt")
      assert(edited == "/a.txt")
      assert(saved == "/a.txt")
      return true
    end
  )"));

  assert(runner->CallEntry("setup"));
  assert(runner->CallKeyEvent("ctrl+s"));
  assert(runner->CallKeyEvent("escape"));
  assert(runner->CallDocumentEvent((int)ScriptHost::DocumentEventKind::DID_OPEN, "/a.txt"));
  assert(runner->CallDocumentEvent((int)ScriptHost::DocumentEventKind::DID_CHANGE, "/a.txt"));
  assert(runner->CallDocumentEvent((int)ScriptHost::DocumentEventKind::DID_SAVE, "/a.txt"));
  assert(runner->CallEntry("check"));

  LuaHostApi::SetActiveRunner({});
}
REGISTER_TEST(test_lua_events_on_key_and_buffer_aliases);

void test_umka_decorations_module()
{
  RedactorWindow *fake_win = reinterpret_cast<RedactorWindow *>(0x1);
  ScriptHost::SetActiveWindow(fake_win, {}, {}, {}, {});

  auto runner = RefCnt<UmkaRunner>::Make();
  runner->plugin_name = "decorations_plugin";
  ScriptHost::SetActiveRunner(runner);

  std::string script = R"(
import (
  "decorations.um"
  "report.um"
)

fn runDecorationsTest*() {
  report::reportBool(decorations::permitted())

  // 1. Convenience setters
  report::reportBool(decorations::setLineBackground("test.cpp", "coverage", 1, 0x28A7452A))
  report::reportBool(decorations::setGutterIcon("test.cpp", "runner", 1, "✓", 0x28A745FF))
  report::reportBool(decorations::setEolText("test.cpp", "blame", 1, " 2 days ago", 0x888888AA))
  report::reportBool(decorations::setInlayHint("test.cpp", "types", 1, 10, ": int", 0xAAAAAAFF, 0x33333388))

  // 2. Query collections
  cov := decorations::get("test.cpp", "coverage")
  report::reportInt(len(cov))
  if len(cov) > 0 {
    report::reportInt(cov[0].line)
    report::reportInt(cov[0].kind)
  }

  all_decs := decorations::getAll("test.cpp")
  report::reportInt(len(all_decs))

  // 3. Bulk setter
  bulk := make([]decorations::Decoration, 2)
  bulk[0] = decorations::Decoration{line: 2, column: 0, kind: int(decorations::DecorationKind.LineBackground), text: "", color: 0xFF00002A, background: 0}
  bulk[1] = decorations::Decoration{line: 2, column: 0, kind: int(decorations::DecorationKind.GutterIcon), text: "✕", color: 0xFF0000FF, background: 0}
  report::reportBool(decorations::set("test.cpp", "linter", bulk))

  linter_decs := decorations::get("test.cpp", "linter")
  report::reportInt(len(linter_decs))

  // 4. Clear and ClearAll
  report::reportBool(decorations::clear("test.cpp", "coverage"))
  after_clear := decorations::get("test.cpp", "coverage")
  report::reportInt(len(after_clear))

  report::reportBool(decorations::clearAll())
  after_clear_all := decorations::getAll("test.cpp")
  report::reportInt(len(after_clear_all))
}
)";

  assert(runner->Init("main.um", script));
  assert(UmkaHostApi::RegisterDecorationsModule(*runner));
  assert(RegisterTestReportModule(*runner));
  assert(runner->Compile());

  g_test_log.clear();
  assert(runner->CallEntry("runDecorationsTest"));
  // Expected logs:
  // permitted: true
  // setLineBackground: true
  // setGutterIcon: true
  // setEolText: true
  // setInlayHint: true
  // len(cov): 1
  // cov[0].line: 1
  // cov[0].kind: 1 (LineBackground)
  // len(all_decs): 4
  // set(bulk): true
  // len(linter_decs): 2
  // clear(coverage): true
  // len(after_clear): 0
  // clearAll(): true
  // len(after_clear_all): 0
  assert(g_test_log.size() == 15);
  assert(g_test_log[0] == "true");
  assert(g_test_log[1] == "true");
  assert(g_test_log[2] == "true");
  assert(g_test_log[3] == "true");
  assert(g_test_log[4] == "true");
  assert(g_test_log[5] == "1");
  assert(g_test_log[6] == "1");
  assert(g_test_log[7] == "1");
  assert(g_test_log[8] == "4");
  assert(g_test_log[9] == "true");
  assert(g_test_log[10] == "2");
  assert(g_test_log[11] == "true");
  assert(g_test_log[12] == "0");
  assert(g_test_log[13] == "true");
  assert(g_test_log[14] == "0");

  ScriptHost::ClearAllDecorations();
  ScriptHost::SetActiveRunner({});
  ScriptHost::SetActiveWindow(nullptr, {}, {}, {}, {});
}
REGISTER_TEST(test_umka_decorations_module);

void test_lua_decorations_module()
{
  RedactorWindow *fake_win = reinterpret_cast<RedactorWindow *>(0x1);
  ScriptHost::SetActiveWindow(fake_win, {}, {}, {}, {});

  auto runner = RefCnt<LuaRunner>::Make();
  runner->self_ref = runner;
  runner->plugin_name = "lua_decorations_plugin";
  assert(runner->Init("decorations.lua"));
  assert(runner->RegisterHostModules());
  LuaHostApi::SetActiveRunner(runner);

  std::string script = R"lua(
    local d1 = require("redactor.decorations")
    local d2 = require("decorations")

    function runTests()
      assert(d1.permitted() == true)
      assert(d2.permitted() == true)

      -- 1. Convenience setters with colors as numbers and strings
      assert(d1.setLineBackground("app.lua", 1, "#28A7452A") == true)
      assert(d2.setGutterIcon("app.lua", "runner", 1, "✓", 0x28A745FF) == true)
      assert(d1.setEolText("app.lua", 1, " (passed)") == true)
      assert(d2.setInlayHint("app.lua", "types", 1, 10, ": void", "#AAAAAAFF", "#33333388") == true)

      -- 2. Query
      local def_decs = d1.get("app.lua", "default")
      assert(#def_decs == 2) -- lineBackground + eolText in "default"

      local all_decs = d1.getAll("app.lua")
      assert(#all_decs == 4)

      -- 3. Bulk setter
      local bulk = {
        { kind = "line_background", line = 5, color = "#FF00002A" },
        { kind = "gutter_icon", line = 5, text = "✕", color = "#FF0000FF" },
        { kind = "eol_text", line = 5, text = " failed", color = "#FF0000FF" },
        { kind = "inlay_hint", line = 5, column = 2, text = "err:", color = "#FF0000FF" }
      }
      assert(d1.set("app.lua", "linter", bulk) == true)

      local linter_decs = d2.get("app.lua", "linter")
      assert(#linter_decs == 4)
      assert(linter_decs[1].line == 5)
      assert(linter_decs[2].text == "✕")

      -- 4. Clear
      assert(d1.clear("app.lua", "linter") == true)
      assert(#d1.get("app.lua", "linter") == 0)

      assert(d2.clearAll() == true)
      assert(#d1.getAll("app.lua") == 0)

      return true
    end
  )lua";

  assert(runner->LoadScript("decorations.lua", script));
  assert(runner->CallEntry("runTests"));

  ScriptHost::ClearAllDecorations();
  LuaHostApi::SetActiveRunner({});
  ScriptHost::SetActiveWindow(nullptr, {}, {}, {}, {});
}
REGISTER_TEST(test_lua_decorations_module);

void test_umka_events_module()
{
  RedactorWindow *fake_win = reinterpret_cast<RedactorWindow *>(0x1);
  ScriptHost::SetActiveWindow(fake_win, {}, {}, {}, {});

  auto runner = RefCnt<UmkaRunner>::Make();
  runner->plugin_name = "test_umka_events";

  std::string script = R"(
import (
  "events.um"
  "report.um"
)

fn onDidOpenTextDocument*(path: str) {
  report::reportStr("open:" + path)
}

fn onDidChangeTextDocument*(path: str) {
  report::reportStr("change:" + path)
}

fn onDidSaveTextDocument*(path: str) {
  report::reportStr("save:" + path)
}

fn onDidChangeActiveEditor*(path: str) {
  report::reportStr("active:" + path)
}

fn runEventsTest*() {
  report::reportBool(events::permitted())
  ev := events::getLastEvent()
  report::reportInt(ev.kind)
  report::reportStr(ev.path)
  report::reportInt(events::getLastKind())
  report::reportStr(events::getLastPath())
}
)";

  assert(runner->Init("main.um", script));
  assert(UmkaHostApi::RegisterEventsModule(*runner));
  assert(RegisterTestReportModule(*runner));
  assert(runner->Compile());

  ScriptHost::RegisterUmkaRunner("test_umka_events", runner);
  ScriptHost::SetActiveRunner(runner);

  ScriptHost::ClearLastDocumentEvent();
  assert(ScriptHost::GetLastDocumentEvent().path.empty());

  g_test_log.clear();
  ScriptHost::DispatchDocumentEvent(ScriptHost::DocumentEventKind::DID_OPEN, "doc1.txt");
  assert(g_test_log.size() == 1);
  assert(g_test_log[0] == "open:doc1.txt");

  ScriptHost::DispatchDocumentEvent(ScriptHost::DocumentEventKind::DID_CHANGE, "doc1.txt");
  assert(g_test_log.size() == 2);
  assert(g_test_log[1] == "change:doc1.txt");

  ScriptHost::DispatchDocumentEvent(ScriptHost::DocumentEventKind::DID_SAVE, "doc1.txt");
  assert(g_test_log.size() == 3);
  assert(g_test_log[2] == "save:doc1.txt");

  ScriptHost::DispatchDocumentEvent(ScriptHost::DocumentEventKind::DID_CHANGE_ACTIVE, "doc2.txt");
  assert(g_test_log.size() == 4);
  assert(g_test_log[3] == "active:doc2.txt");

  g_test_log.clear();
  assert(runner->CallEntry("runEventsTest"));
  assert(g_test_log.size() == 5);
  assert(g_test_log[0] == "true");
  assert(g_test_log[1] == "4"); // DidChangeActive
  assert(g_test_log[2] == "doc2.txt");
  assert(g_test_log[3] == "4");
  assert(g_test_log[4] == "doc2.txt");

  // Test ExtHost::DispatchDocumentEvent
  ExtHost host;
  g_test_log.clear();
  host.DispatchDocumentEvent(ScriptHost::DocumentEventKind::DID_OPEN, "doc3.txt");
  assert(g_test_log.size() == 1);
  assert(g_test_log[0] == "open:doc3.txt");

  ScriptHost::RegisterUmkaRunner("test_umka_events", {});
  ScriptHost::ClearLastDocumentEvent();
  ScriptHost::SetActiveRunner({});
  ScriptHost::SetActiveWindow(nullptr, {}, {}, {}, {});
}
REGISTER_TEST(test_umka_events_module);

void test_lua_events_module()
{
  RedactorWindow *fake_win = reinterpret_cast<RedactorWindow *>(0x1);
  ScriptHost::SetActiveWindow(fake_win, {}, {}, {}, {});

  auto runner = RefCnt<LuaRunner>::Make();
  runner->self_ref = runner;
  runner->plugin_name = "test_lua_events";
  assert(runner->Init("events_test.lua"));
  assert(runner->RegisterHostModules());
  LuaHostApi::SetActiveRunner(runner);
  ScriptHost::RegisterLuaRunner("test_lua_events", runner);

  std::string script = R"lua(
    local events = require("redactor.events")
    local ev2 = require("events")

    log_entries = {}

    function runSetup()
      assert(events.permitted() == true)
      assert(ev2.permitted() == true)

      -- Register listener callbacks
      events.onDidOpen(function(path)
        table.insert(log_entries, "cb_open:" .. path)
      end)

      events.onDidChange(function(path)
        table.insert(log_entries, "cb_change:" .. path)
      end)

      ev2.onDidSave(function(path)
        table.insert(log_entries, "cb_save:" .. path)
      end)

      ev2.onDidChangeActiveEditor(function(path)
        table.insert(log_entries, "cb_active:" .. path)
      end)

      return true
    end

    -- Exported global callbacks
    function onDidOpenTextDocument(path)
      table.insert(log_entries, "fn_open:" .. path)
    end

    function onDidChangeTextDocument(path)
      table.insert(log_entries, "fn_change:" .. path)
    end

    function onDidSaveTextDocument(path)
      table.insert(log_entries, "fn_save:" .. path)
    end

    function onDidChangeActiveEditor(path)
      table.insert(log_entries, "fn_active:" .. path)
    end

    function getLogCount()
      return #log_entries
    end

    function getLogItem(idx)
      return log_entries[idx]
    end

    function testQuery()
      local ev = events.getLastEvent()
      assert(ev ~= nil)
      assert(ev.kind_id == 4)
      assert(ev.kind == "did_change_active")
      assert(ev.path == "second.lua")
      assert(events.getLastPath() == "second.lua")
      assert(events.getLastKind() == 4)
      assert(events.get_last_path() == "second.lua")
      assert(events.get_last_kind() == 4)
      local ev_snake = events.get_last_event()
      assert(ev_snake.path == "second.lua")
      return true
    end
  )lua";

  assert(runner->LoadScript("events_test.lua", script));
  assert(runner->CallEntry("runSetup"));

  ScriptHost::ClearLastDocumentEvent();

  // Dispatch DID_OPEN: cb_open and fn_open should trigger
  ScriptHost::DispatchDocumentEvent(ScriptHost::DocumentEventKind::DID_OPEN, "first.lua");

  lua_getglobal(runner->L, "getLogCount");
  assert(lua_pcall(runner->L, 0, 1, 0) == LUA_OK);
  int count = (int)lua_tointeger(runner->L, -1);
  lua_pop(runner->L, 1);
  assert(count == 2);

  lua_getglobal(runner->L, "getLogItem");
  lua_pushinteger(runner->L, 1);
  assert(lua_pcall(runner->L, 1, 1, 0) == LUA_OK);
  std::string item1 = lua_tostring(runner->L, -1);
  lua_pop(runner->L, 1);
  assert(item1 == "cb_open:first.lua");

  lua_getglobal(runner->L, "getLogItem");
  lua_pushinteger(runner->L, 2);
  assert(lua_pcall(runner->L, 1, 1, 0) == LUA_OK);
  std::string item2 = lua_tostring(runner->L, -1);
  lua_pop(runner->L, 1);
  assert(item2 == "fn_open:first.lua");

  // Dispatch DID_CHANGE, DID_SAVE, DID_CHANGE_ACTIVE
  ScriptHost::DispatchDocumentEvent(ScriptHost::DocumentEventKind::DID_CHANGE, "first.lua");
  ScriptHost::DispatchDocumentEvent(ScriptHost::DocumentEventKind::DID_SAVE, "first.lua");
  ScriptHost::DispatchDocumentEvent(ScriptHost::DocumentEventKind::DID_CHANGE_ACTIVE, "second.lua");

  // Total items: 2 + 2 + 2 + 2 = 8
  lua_getglobal(runner->L, "getLogCount");
  assert(lua_pcall(runner->L, 0, 1, 0) == LUA_OK);
  count = (int)lua_tointeger(runner->L, -1);
  lua_pop(runner->L, 1);
  assert(count == 8);

  // Test queries from Lua
  assert(runner->CallEntry("testQuery"));

  ScriptHost::RegisterLuaRunner("test_lua_events", {});
  ScriptHost::ClearLastDocumentEvent();
  LuaHostApi::SetActiveRunner({});
  ScriptHost::SetActiveWindow(nullptr, {}, {}, {}, {});
}
REGISTER_TEST(test_lua_events_module);

void test_umka_sqlite_module()
{
  // 1. Permission check: runner without "sqlite" permission
  {
    UmkaRunner unpermitted;
    unpermitted.capabilities = CapsOf({});
    std::string unpermitted_script = R"(
      import "sqlite.um"
      fn runTest*(): bool {
        if sqlite::permitted() { return false }
        h := sqlite::open(":memory:")
        return h <= 0
      }
    )";
    assert(unpermitted.Init("main_unpermitted.um", unpermitted_script));
    assert(UmkaHostApi::RegisterAllHostModules(unpermitted));
    assert(unpermitted.Compile());
    assert(unpermitted.CallEntry("runTest"));
  }

  // 2. Permitted runner
  {
    UmkaRunner runner;
    runner.capabilities = CapsOf({"sqlite"}); AllowSqlite();
    std::string script = R"(
      import (
        "sqlite.um"
        "editor.um"
      )

      var (
        dbHandle: int
      )

      fn runSetup*(): bool {
        if !sqlite::permitted() { return false }
        dbHandle = sqlite::open(":memory:")
        if dbHandle <= 0 { return false }
        if !sqlite::isOpen(dbHandle) { return false }

        // Execute DDL
        res := sqlite::execute(dbHandle, "CREATE TABLE users (id INTEGER PRIMARY KEY, name TEXT, age INT);")
        if !res.success { return false }

        // Insert rows
        res1 := sqlite::execute(dbHandle, "INSERT INTO users (name, age) VALUES ('Alice', 30);")
        if !res1.success || res1.rowsAffected != 1 || res1.lastInsertRowId != 1 { return false }

        res2 := sqlite::execute(dbHandle, "INSERT INTO users (name, age) VALUES ('Bob', 25);")
        if !res2.success || res2.rowsAffected != 1 || res2.lastInsertRowId != 2 { return false }

        return true
      }

      fn checkIntrospection*(): bool {
        tables := sqlite::getTables(dbHandle)
        if len(tables) != 1 || tables[0] != "users" { return false }

        ddl := sqlite::getTableSchema(dbHandle, "users")
        if len(ddl) == 0 { return false }

        return true
      }

      fn checkQueryJson*(): bool {
        json := sqlite::queryJson(dbHandle, "SELECT name, age FROM users ORDER BY id;")
        if len(json) == 0 { return false }
        return true
      }

      fn checkOpenTable*(): bool {
        return editor::openTable("Users List", "name,age\nAlice,30\nBob,25\n")
      }

      fn runTeardown*(): bool {
        if !sqlite::close(dbHandle) { return false }
        if sqlite::isOpen(dbHandle) { return false }
        return true
      }
    )";

    // Wire mock openTable handler
    bool table_opened = false;
    std::string opened_title;
    std::string opened_csv;
    ScriptHost::SetOpenTableFn([&](RedactorWindow *, std::string t, std::string c) {
      table_opened = true;
      opened_title = t;
      opened_csv = c;
      return true;
    });

    assert(runner.Init("main.um", script));
    assert(UmkaHostApi::RegisterAllHostModules(runner));
    assert(runner.Compile());

    assert(runner.CallEntry("runSetup"));
    assert(runner.CallEntry("checkIntrospection"));
    assert(runner.CallEntry("checkQueryJson"));

    RedactorWindow *fake_win = (RedactorWindow *)0x1000;
    ScriptHost::SetActiveWindow(fake_win, {}, {}, {}, {});

    assert(runner.CallEntry("checkOpenTable"));
    assert(table_opened);
    assert(opened_title == "Users List");
    assert(opened_csv == "name,age\nAlice,30\nBob,25\n");

    assert(runner.CallEntry("runTeardown"));

    ScriptHost::SetActiveWindow(nullptr, {}, {}, {}, {});
    ScriptHost::SetOpenTableFn(nullptr);
  }
}
REGISTER_TEST(test_umka_sqlite_module);

void test_lua_sqlite_module()
{
  // 1. Unpermitted runner
  {
    auto unpermitted = RefCnt<LuaRunner>::Make();
    unpermitted->self_ref = unpermitted;
    unpermitted->plugin_name = "test_unpermitted_sqlite";
    unpermitted->capabilities = CapsOf({});
    assert(unpermitted->Init("unpermitted.lua"));
    assert(unpermitted->RegisterHostModules());
    LuaHostApi::SetActiveRunner(unpermitted);
    ScriptHost::RegisterLuaRunner("test_unpermitted_sqlite", unpermitted);

    std::string script = R"lua(
      local sqlite = require("redactor.sqlite")
      function test()
        assert(sqlite.permitted() == false)
        local h, err = sqlite.open(":memory:")
        assert(h == -1)
        assert(err ~= nil)
        return true
      end
    )lua";
    assert(unpermitted->LoadScript("unpermitted.lua", script));
    assert(unpermitted->CallEntry("test"));
    ScriptHost::RegisterLuaRunner("test_unpermitted_sqlite", {});
    LuaHostApi::SetActiveRunner({});
  }

  // 2. Permitted runner
  {
    auto runner = RefCnt<LuaRunner>::Make();
    runner->self_ref = runner;
    runner->plugin_name = "test_lua_sqlite";
    runner->capabilities = CapsOf({"sqlite"}); AllowSqlite();
    assert(runner->Init("sqlite_test.lua"));
    assert(runner->RegisterHostModules());
    LuaHostApi::SetActiveRunner(runner);
    ScriptHost::RegisterLuaRunner("test_lua_sqlite", runner);

    bool table_opened = false;
    std::string opened_title;
    std::string opened_csv;
    ScriptHost::SetOpenTableFn([&](RedactorWindow *, std::string t, std::string c) {
      table_opened = true;
      opened_title = t;
      opened_csv = c;
      return true;
    });

    RedactorWindow *fake_win = (RedactorWindow *)0x1000;
    ScriptHost::SetActiveWindow(fake_win, {}, {}, {}, {});

    std::string script = R"lua(
      local sqlite = require("redactor.sqlite")
      local sq2 = require("sqlite")
      local editor = require("redactor.editor")

      local h = 0

      function runSetup()
        assert(sqlite.permitted() == true)
        assert(sq2.permitted() == true)

        h = sqlite.open(":memory:")
        assert(h > 0)
        assert(sqlite.isOpen(h) == true)
        assert(sqlite.is_open(h) == true)

        -- Create table
        local res = sqlite.execute(h, "CREATE TABLE products (id INTEGER PRIMARY KEY, title TEXT, price REAL);")
        assert(res.success == true)

        -- Parameterized inserts
        local r1 = sqlite.execute(h, "INSERT INTO products (title, price) VALUES (?, ?);", {"Espresso", 2.50})
        assert(r1.success == true)
        assert(r1.rows_affected == 1)
        assert(r1.last_insert_rowid == 1)

        local r2 = sqlite.execute(h, "INSERT INTO products (title, price) VALUES (?, ?);", {"Croissant", 3.25})
        assert(r2.success == true)
        assert(r2.rows_affected == 1)
        assert(r2.last_insert_rowid == 2)

        return true
      end

      function checkQueries()
        -- Query tabular
        local q = sqlite.query(h, "SELECT id, title, price FROM products ORDER BY id;")
        assert(q.error == "")
        assert(#q.columns == 3)
        assert(q.columns[1] == "id")
        assert(q.columns[2] == "title")
        assert(q.columns[3] == "price")
        assert(#q.rows == 2)
        assert(q.rows[1][1] == 1)
        assert(q.rows[1][2] == "Espresso")
        assert(q.rows[1][3] == 2.50)
        assert(q.rows[2][1] == 2)
        assert(q.rows[2][2] == "Croissant")
        assert(q.rows[2][3] == 3.25)

        -- Query objects
        local objs = sqlite.queryObjects(h, "SELECT id, title FROM products WHERE id = ?;", {1})
        assert(#objs == 1)
        assert(objs[1].id == 1)
        assert(objs[1].title == "Espresso")

        -- Query JSON
        local json = sqlite.queryJson(h, "SELECT * FROM products;")
        assert(string.find(json, "Espresso") ~= nil)
        assert(string.find(json, "Croissant") ~= nil)

        -- Tables introspection
        local tbls = sqlite.tables(h)
        assert(#tbls == 1)
        assert(tbls[1] == "products")

        -- Schema DDL
        local schema = sqlite.schema(h, "products")
        assert(string.find(schema, "CREATE TABLE products") ~= nil)

        -- Column info
        local cols = sqlite.tableInfo(h, "products")
        assert(#cols == 3)
        assert(cols[1].name == "id")
        assert(cols[1].is_pk == true)
        assert(cols[2].name == "title")
        assert(cols[3].name == "price")

        return true
      end

      function checkOpenTable()
        return editor.openTable("Products Catalog", "id,title,price\n1,Espresso,2.50\n2,Croissant,3.25\n")
      end

      function runTeardown()
        assert(sqlite.close(h) == true)
        assert(sqlite.isOpen(h) == false)
        return true
      end
    )lua";

    assert(runner->LoadScript("sqlite_test.lua", script));
    assert(runner->CallEntry("runSetup"));
    assert(runner->CallEntry("checkQueries"));
    assert(runner->CallEntry("checkOpenTable"));
    assert(table_opened);
    assert(opened_title == "Products Catalog");
    assert(runner->CallEntry("runTeardown"));

    ScriptHost::RegisterLuaRunner("test_lua_sqlite", {});
    ScriptHost::SetActiveWindow(nullptr, {}, {}, {}, {});
    ScriptHost::SetOpenTableFn(nullptr);
    LuaHostApi::SetActiveRunner({});
  }
}
REGISTER_TEST(test_lua_sqlite_module);

void test_benchmark_harness_registry_and_math()
{
  // 1. Verify BenchmarkState recording and percentiles
  BenchmarkState state(5);
  state.RecordIterationMs(10.0);
  state.RecordIterationMs(20.0);
  state.RecordIterationMs(30.0);
  state.RecordIterationMs(40.0);
  state.RecordIterationMs(50.0);

  BenchmarkResult res = state.ComputeResult("test_math");
  assert(res.name == "test_math");
  assert(res.iterations == 5);
  assert(std::abs(res.total_ms - 150.0) < 0.001);
  assert(std::abs(res.mean_ms - 30.0) < 0.001);
  assert(std::abs(res.min_ms - 10.0) < 0.001);
  assert(std::abs(res.max_ms - 50.0) < 0.001);
  assert(std::abs(res.p50_ms - 30.0) < 0.001);
  assert(res.p95_ms > 45.0 && res.p95_ms <= 50.0);

  // 2. Verify Throughput and Custom Metrics
  state.SetThroughput(1000.0, "items/s");
  state.SetMetric("cache_misses", 42.0);
  BenchmarkResult res2 = state.ComputeResult("test_metrics");
  assert(std::abs(res2.throughput_value - 1000.0) < 0.001);
  assert(res2.throughput_unit == "items/s");
  assert(res2.custom_metrics.count("cache_misses") == 1);
  assert(std::abs(res2.custom_metrics["cache_misses"] - 42.0) < 0.001);

  // 3. Verify Registry lookup
  const auto *bench = BenchmarkRegistry::Instance().Find("Buffer_Insertion_10k_Lines");
  assert(bench != nullptr);
  assert(bench->name == "Buffer_Insertion_10k_Lines");

  // 4. Verify Options filtering
  BenchmarkOptions opts;
  opts.list_only = true;
  opts.filter = "Buffer";
  assert(RunBenchmarks(opts) == 0);
}
REGISTER_TEST(test_benchmark_harness_registry_and_math);

void test_sqlite_extension_manifest()
{
  std::string toml_path = "extensions/sqlite/plugin.toml";
  auto content = FS::ReadRawFileString(toml_path);
  assert(content.has_value());
  auto manifest = ExtHost::ParseManifest(*content);
  assert(manifest.has_value());
  assert(manifest->name == "sqlite");
  assert(manifest->version == "1.0.0");
  assert(manifest->main_script == "main.um");

  // Permissions: sqlite, storage
  assert(manifest->capabilities.Has(Capability::SQLITE));
  assert(manifest->capabilities.Has(Capability::STORAGE));

  // Panels
  assert(manifest->panels.size() == 1);
  assert(manifest->panels[0].id == "explorer");
  assert(manifest->panels[0].title == "SQLite Explorer");
  assert(manifest->panels[0].render_fn == "renderSqlitePanel");
  assert(manifest->panels[0].icon == "sqlite");

  // Commands
  auto find_cmd = [&](const std::string &id) -> const PluginCommand* {
    for (const auto &c : manifest->commands) {
      if (c.id == id) return &c;
    }
    return nullptr;
  };

  assert(find_cmd("sqlite.openDatabase") != nullptr);
  assert(find_cmd("sqlite.newQuery") != nullptr);
  assert(find_cmd("sqlite.runQuery") != nullptr);
  assert(find_cmd("sqlite.refresh") != nullptr);
  assert(find_cmd("sqlite.disconnect") != nullptr);
  assert(find_cmd("sqlite.runQuery")->shortcut == "Ctrl+Enter");
}
REGISTER_TEST(test_sqlite_extension_manifest);

void test_sqlite_extension_apis_and_query_csv()
{
  // Test Umka query and getTableColumns APIs
  UmkaRunner runner;
  runner.plugin_name = "test_sqlite_apis";
  runner.capabilities = CapsOf({"sqlite"}); AllowSqlite();
  ScriptHost::SetActiveRunner(RefCnt<UmkaRunner>::Make());

  std::string script = R"(
    import "sqlite.um"

    var db: int

    fn runTest*(): bool {
      db = sqlite::open(":memory:")
      if db <= 0 { return false }

      // DDL
      res1 := sqlite::execute(db, "CREATE TABLE users (id INTEGER PRIMARY KEY, name TEXT NOT NULL, age INTEGER, role TEXT DEFAULT 'guest');")
      if !res1.success { return false }

      // Inserts
      res2 := sqlite::execute(db, "INSERT INTO users (name, age, role) VALUES ('Alice', 30, 'admin');")
      res3 := sqlite::execute(db, "INSERT INTO users (name, age, role) VALUES ('Bob', 25, 'user');")
      if !res2.success || !res3.success { return false }

      // Introspect columns
      cols := sqlite::getTableColumns(db, "users")
      if len(cols) != 4 { return false }
      if cols[0].name != "id" || cols[0].isPk == 0 { return false }
      if cols[1].name != "name" || cols[1].notNull == 0 { return false }
      if cols[3].name != "role" || cols[3].defaultVal != "'guest'" { return false }

      // Query tabular CSV
      qRes := sqlite::query(db, "SELECT id, name, age FROM users ORDER BY id;")
      if qRes.error != "" || qRes.columns != 3 || qRes.rows != 2 { return false }
      if len(qRes.csv) == 0 { return false }

      // Query convenience queryCsv
      csv := sqlite::queryCsv(db, "SELECT id, name FROM users WHERE id = 1;")
      if len(csv) == 0 { return false }

      // Close
      if !sqlite::close(db) { return false }
      return true
    }
  )";

  assert(runner.Init("main.um", script));
  assert(UmkaHostApi::RegisterAllHostModules(runner));
  assert(runner.Compile());
  assert(runner.CallEntry("runTest"));
  ScriptHost::SetActiveRunner({});
}
REGISTER_TEST(test_sqlite_extension_apis_and_query_csv);

void test_sqlite_extension_full_workflow()
{
  auto runner = RefCnt<UmkaRunner>::Make();
  runner->plugin_name = "sqlite";
  runner->capabilities = CapsOf({"sqlite", "storage"}); AllowSqlite();
  ScriptHost::SetActiveRunner(runner);

  std::string main_script_content = FS::ReadRawFileString("extensions/sqlite/main.um").value_or("");
  assert(!main_script_content.empty());

  assert(runner->Init("extensions/sqlite/main.um", main_script_content));
  assert(UmkaHostApi::RegisterAllHostModules(*runner));
  assert(runner->Compile());

  // Setup mock callbacks
  bool table_opened = false;
  std::string opened_title;
  std::string opened_csv;
  ScriptHost::SetOpenTableFn([&](RedactorWindow *, std::string t, std::string c) {
    table_opened = true;
    opened_title = t;
    opened_csv = c;
    return true;
  });

  bool buffer_created = false;
  std::string buffer_content;

  RedactorWindow *fake_win = (RedactorWindow *)0x1000;
  ScriptHost::SetActiveWindow(fake_win, {}, {}, {}, [&](RedactorWindow *, std::string c) {
    buffer_created = true;
    buffer_content = c;
  });

  std::unordered_map<std::string, std::string> mock_inputs;
  ScriptHost::SetPanelTextAccessors(
    [&](const std::string &, const std::string &id) { return mock_inputs[id]; },
    [&](const std::string &, const std::string &id, const std::string &txt) { mock_inputs[id] = txt; return true; }
  );
  static std::string s_sqlite_wf_root = TestTempDir("sqlite_wf").string();
  ScriptHost::SetProjectRootFn([](RedactorWindow *) { return s_sqlite_wf_root; });

  // 1. Initial panel render (when not connected)
  ScriptHost::SetCurrentPanel("sqlite/explorer");
  assert(runner->CallEntryWithStrArgs("renderSqlitePanel", {"explorer"}));
  DeclarativeWidget root;
  assert(ScriptHost::TakePanelRoot(root));

  // 2. Connect to an in-memory database via panel event
  mock_inputs["db_path"] = ":memory:";
  assert(runner->CallEntryWithStrArgs("onPanelEvent", {"explorer", "btn_connect"}));

  // Re-render panel
  assert(runner->CallEntryWithStrArgs("renderSqlitePanel", {"explorer"}));
  assert(ScriptHost::TakePanelRoot(root));

  // 3. New query editor command
  assert(runner->CallEntry("newQueryEditor"));
  assert(buffer_created);
  assert(buffer_content.find("SELECT * FROM") != std::string::npos);

  // 4. Run query via editor mock text
  std::string active_sql = "CREATE TABLE customers (id INTEGER PRIMARY KEY, name TEXT); INSERT INTO customers (name) VALUES ('Acme Corp'); SELECT * FROM customers;";
  Buffer mock_buffer;
  mock_buffer.Insert({0, 0}, active_sql);
  ScriptHost::SetActiveEditor(&mock_buffer,
    [&]() { return BufferCurs{0, 0}; },
    [&]() { return BufferCurs{0, 0}; },
    nullptr,
    []() { return "query.sql"; },
    []() { return "sql"; },
    []() { return false; },
    []() { return true; },
    nullptr);

  assert(runner->CallEntry("runActiveQuery"));
  assert(table_opened);
  assert(opened_csv.find("Acme Corp") != std::string::npos);

  // 5. Schema refresh
  assert(runner->CallEntry("refreshSchema"));

  // 6. Table action: select 100 on customers
  table_opened = false;
  opened_csv.clear();
  assert(runner->CallEntryWithStrArgs("onPanelEvent", {"explorer", "sel100:customers"}));
  assert(table_opened);
  assert(opened_csv.find("Acme Corp") != std::string::npos);

  // 7. Table action: DDL on customers
  buffer_created = false;
  buffer_content.clear();
  assert(runner->CallEntryWithStrArgs("onPanelEvent", {"explorer", "ddl:customers"}));
  assert(buffer_created);
  assert(buffer_content.find("CREATE TABLE customers") != std::string::npos);

  // 8. Disconnect
  assert(runner->CallEntry("disconnectCurrent"));

  ScriptHost::SetActiveEditor(nullptr, {}, {}, nullptr, {}, {}, {}, {}, nullptr);
  ScriptHost::SetActiveWindow(nullptr, {}, {}, {}, {});
  ScriptHost::SetOpenTableFn(nullptr);
  ScriptHost::SetActiveRunner({});
}
REGISTER_TEST(test_sqlite_extension_full_workflow);

void test_wasm_probe_plugin_edits_the_editor()
{
  std::string probe = (std::filesystem::path(__FILE__).parent_path() / "fixtures" / "wasm" / "redactor_probe.wasm").string();
  WasmRunner runner;
  assert(runner.LoadPlugin(probe, "probe", CapsOf({"editor", "ui"})));
  assert(!runner.LoadPlugin("/no/such/plugin.wasm", "missing", {}));

  Buffer buf;
  buf.Insert({0, 0}, "first\nsecond\nthird");
  TestEditorFixture fx{&buf, {0, 0}, {0, 0}};
  SetActiveTestEditor(fx);

  // editor_get_line_count, then editor_insert_text at the start of line 0.
  assert(runner.CallFunction("probe", "insert_line_count"));
  assert(buf.GetRange(buf.GetWholeRange()) == "3first\nsecond\nthird");

  // editor_get_line(1), then inserted at the start of line 0.
  assert(runner.CallFunction("probe", "copy_line_one_to_top"));
  assert(buf.GetRange(buf.GetWholeRange()) == "second3first\nsecond\nthird");

  // A notification and a WASI write run without an editor.
  assert(runner.CallFunction("probe", "notify_hello"));
  assert(runner.CallFunction("probe", "say_hello"));
  assert(!runner.CallFunction("probe", "no_such_export"));

  ScriptHost::SetActiveEditor(nullptr, {}, {}, {});
}
REGISTER_TEST(test_wasm_probe_plugin_edits_the_editor);

// The WASM imports are held to the manifest: without "editor" the editor_* imports do nothing
// and return their failure value, without "ui" no widget is built.
void test_wasm_imports_need_manifest_capabilities()
{
  std::string probe = (std::filesystem::path(__FILE__).parent_path() / "fixtures" / "wasm" / "redactor_probe.wasm").string();
  WasmRunner runner;
  assert(runner.LoadPlugin(probe, "nothing", {}));
  assert(runner.LoadPlugin(probe, "ui_only", CapsOf({"ui"})));
  assert(runner.LoadPlugin(probe, "editor_only", CapsOf({"editor"})));

  Buffer buf;
  buf.Insert({0, 0}, "first\nsecond\nthird");
  TestEditorFixture fx{&buf, {0, 0}, {0, 0}};
  SetActiveTestEditor(fx);
  const std::string original = "first\nsecond\nthird";

  // The call itself runs; the editor imports inside it are refused, so nothing is inserted.
  assert(runner.CallFunction("nothing", "insert_line_count"));
  assert(runner.CallFunction("ui_only", "insert_line_count"));
  assert(runner.CallFunction("ui_only", "copy_line_one_to_top"));
  assert(buf.GetRange(buf.GetWholeRange()) == original);
  // With "editor" the same export edits.
  assert(runner.CallFunction("editor_only", "insert_line_count"));
  assert(buf.GetRange(buf.GetWholeRange()) == "3" + original);
  ScriptHost::SetActiveEditor(nullptr, {}, {}, {});

  // No "ui": no widgets, so the panel has no root. With it, the panel builds.
  for (const char *plugin : {"nothing", "editor_only"}) {
    ScriptHost::SetCurrentPanel("probe.panel");
    runner.CallFunction(plugin, "build_panel");
    DeclarativeWidget root;
    assert(!ScriptHost::TakePanelRoot(root));
    ScriptHost::SetCurrentPanel("");
  }
  ScriptHost::SetCurrentPanel("probe.panel");
  assert(runner.CallFunction("ui_only", "build_panel"));
  DeclarativeWidget root;
  assert(ScriptHost::TakePanelRoot(root));
  ScriptHost::SetCurrentPanel("");
  assert(root.kind == WidgetKind::COLUMN);
}
REGISTER_TEST(test_wasm_imports_need_manifest_capabilities);

void test_wasm_probe_plugin_builds_a_panel()
{
  std::string probe = (std::filesystem::path(__FILE__).parent_path() / "fixtures" / "wasm" / "redactor_probe.wasm").string();
  WasmRunner runner;
  assert(runner.LoadPlugin(probe, "probe", CapsOf({"editor", "ui"})));

  // The root goes to the panel being rendered.
  ScriptHost::SetCurrentPanel("probe.panel");
  assert(runner.CallFunction("probe", "build_panel"));
  DeclarativeWidget root;
  assert(ScriptHost::TakePanelRoot(root));
  ScriptHost::SetCurrentPanel("");

  assert(root.kind == WidgetKind::COLUMN);
  assert(root.children.size() == 2);
  assert(root.children[0].kind == WidgetKind::TEXT);
  assert(root.children[0].text == "Notes");
  assert(root.children[1].kind == WidgetKind::MARKDOWN);
  assert(root.children[1].text == "# Title\n\nBody with **bold**.");
}
REGISTER_TEST(test_wasm_probe_plugin_builds_a_panel);

void test_wasm_plugin_panel_renders_in_the_sidebar()
{
  namespace fs = std::filesystem;
  fs::path root = fs::temp_directory_path() / "redactor_wasm_panel_test";
  fs::remove_all(root);
  fs::create_directories(root / "probe");
  fs::copy_file(fs::path(__FILE__).parent_path() / "fixtures" / "wasm" / "redactor_probe.wasm",
                root / "probe" / "redactor_probe.wasm");
  std::ofstream(root / "probe" / "plugin.toml") << R"(
[plugin]
name = "probe"
version = "1.0.0"
description = "WASM panel probe"
author = "test"
main = "redactor_probe.wasm"
permissions = ["editor", "ui"]

[[panels]]
id = "preview"
title = "Probe"
render = "build_panel"
)";

  ExtHost host;
  host.LoadDirectory(root.string());
  RedactorWindow *fake_win = reinterpret_cast<RedactorWindow *>(0x1);
  host.PumpPanels(fake_win, "probe/preview");

  auto it = host.panels.find("probe/preview");
  assert(it != host.panels.end());
  assert(it->second.wasm);
  assert(it->second.has_root);
  assert(it->second.root.kind == WidgetKind::COLUMN);
  assert(it->second.root.children.size() == 2);
  assert(it->second.root.children[0].text == "Notes");
  assert(it->second.root.children[1].kind == WidgetKind::MARKDOWN);
  fs::remove_all(root);
}
REGISTER_TEST(test_wasm_plugin_panel_renders_in_the_sidebar);

// A folder of extensions holding the WASM probe as plugin "probe", with its
// panel "preview" rendered by build_panel. Returns the folder.
static std::filesystem::path MakeWasmProbeExtensions(const std::string &dir_name)
{
  namespace fs = std::filesystem;
  fs::path root = fs::temp_directory_path() / dir_name;
  fs::remove_all(root);
  fs::create_directories(root / "probe");
  fs::copy_file(fs::path(__FILE__).parent_path() / "fixtures" / "wasm" / "redactor_probe.wasm",
                root / "probe" / "redactor_probe.wasm");
  std::ofstream(root / "probe" / "plugin.toml") << R"(
[plugin]
name = "probe"
version = "1.0.0"
description = "WASM event and modal probe"
author = "test"
main = "redactor_probe.wasm"
permissions = ["editor", "ui"]

[[panels]]
id = "preview"
title = "Probe"
render = "build_panel"
)";
  return root;
}

void test_wasm_export_calls_take_strings()
{
  std::string probe = (std::filesystem::path(__FILE__).parent_path() / "fixtures" / "wasm" / "redactor_probe.wasm").string();
  WasmRunner runner;
  assert(runner.LoadPlugin(probe, "probe", CapsOf({"editor", "ui"})));
  assert(runner.HasFunction("probe", "on_panel_event"));
  assert(!runner.HasFunction("probe", "no_such_export"));

  // Without an export or a plugin, the call fails and nothing crashes.
  assert(!runner.CallWithStrings("probe", "no_such_export", {"a"}));
  assert(!runner.CallWithStrings("nobody", "on_panel_event", {"a", "b"}));
}
REGISTER_TEST(test_wasm_export_calls_take_strings);

void test_wasm_panel_event_reaches_on_panel_event()
{
  namespace fs = std::filesystem;
  fs::path root = MakeWasmProbeExtensions("redactor_wasm_event_test");
  ExtHost host;
  host.LoadDirectory(root.string());

  LspService service(std::vector<LspLaunch>{});
  HighlightScopes hl;
  ResourcePack res;
  ExtensionRegistry registry;
  Editor ed(service, hl, res, registry);
  ed.buffer.Insert({0, 0}, "first\nsecond");
  host.get_active_editor = [&ed](RedactorWindow *) { return &ed; };
  RedactorWindow *fake_win = reinterpret_cast<RedactorWindow *>(0x1);

  // A click reaches on_panel_event as the panel's id and the event id.
  ScriptHost::QueuePanelEvent("probe/preview", "go");
  host.PumpPanels(fake_win, "probe/preview");
  assert(ed.buffer.GetRange(ed.buffer.GetWholeRange()) == "preview:gofirst\nsecond");

  // An input's Enter arrives as "submit:<input id>".
  ScriptHost::QueuePanelEvent("probe/preview", "submit:msg");
  host.PumpPanels(fake_win, "probe/preview");
  assert(ed.buffer.GetRange(ed.buffer.GetWholeRange()) == "preview:submit:msgpreview:gofirst\nsecond");

  host.get_active_editor = nullptr;
  ScriptHost::SetActiveWindow(nullptr, {}, {}, {}, {});
  fs::remove_all(root);
}
REGISTER_TEST(test_wasm_panel_event_reaches_on_panel_event);

void test_wasm_modal_result_reaches_callback()
{
  namespace fs = std::filesystem;
  fs::path root = MakeWasmProbeExtensions("redactor_wasm_modal_test");
  ExtHost host;
  host.LoadDirectory(root.string());

  LspService service(std::vector<LspLaunch>{});
  HighlightScopes hl;
  ResourcePack res;
  ExtensionRegistry registry;
  Editor ed(service, hl, res, registry);
  ed.buffer.Insert({0, 0}, "text");
  host.get_active_editor = [&ed](RedactorWindow *) { return &ed; };
  RedactorWindow *fake_win = reinterpret_cast<RedactorWindow *>(0x1);

  // ui_show_modal hands the widget and the callback name to the window.
  bool shown = false;
  DeclarativeWidget captured;
  std::string shown_plugin, shown_callback;
  ScriptHost::SetActiveWindow(fake_win, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {},
    [&](RedactorWindow *, DeclarativeWidget widget, std::string plugin, std::string on_result) {
      shown = true;
      captured = std::move(widget);
      shown_plugin = std::move(plugin);
      shown_callback = std::move(on_result);
    });
  assert(host.wasm_runner.CallFunction("probe", "open_modal"));
  assert(shown);
  assert(shown_plugin == "probe");
  assert(shown_callback == "on_modal_result");
  assert(captured.children.size() == 1);
  assert(captured.children[0].kind == WidgetKind::BUTTON);
  assert(captured.children[0].id == "ok");
  assert(captured.children[0].text == "OK");

  // The window calls back with the clicked button's id and label.
  host.DispatchWasmModalResult(fake_win, shown_plugin, shown_callback, "ok", "OK");
  assert(ed.buffer.GetRange(ed.buffer.GetWholeRange()) == "ok|OKtext");

  host.get_active_editor = nullptr;
  ScriptHost::SetActiveWindow(nullptr, {}, {}, {}, {});
  fs::remove_all(root);
}
REGISTER_TEST(test_wasm_modal_result_reaches_callback);

// ---- Capabilities and consent ----

void test_capabilities_parse_once_from_the_manifest()
{
  auto manifest = ExtHost::ParseManifest(
    "[plugin]\nname = \"p\"\npermissions = [\"process\", \"database\", \"git\", \"nonsense\"]\n");
  assert(manifest);
  // The old aliases are the same capabilities; an unknown name is dropped.
  assert(manifest->capabilities == (CapabilitySet{Capability::TASKS, Capability::SQLITE, Capability::GIT}));
  assert(!manifest->capabilities.Has(Capability::GITHUB));
  assert(!ParseCapability("Git") && !ParseCapability(""));
  for (int i = 0; i < (int)Capability::COUNT; i++) {
    assert(ParseCapability(CapabilityName((Capability)i)) == (Capability)i);
  }
}
REGISTER_TEST(test_capabilities_parse_once_from_the_manifest);

void test_tasks_ask_the_user_before_the_first_task()
{
  void *win = reinterpret_cast<void *>(0x1);
  TaskHost host;
  ConsentGate gate;
  host.consent = &gate;
  gate.trusted.insert("shipped");
  std::vector<std::string> asked;
  gate.ask = [&](void *, const std::string &plugin, Capability cap) {
    asked.push_back(plugin + ":" + CapabilityName(cap));
  };
  auto make = [](const char *name, std::vector<std::string> perms) {
    auto runner = RefCnt<UmkaRunner>::Make();
    runner->plugin_name = name;
    runner->capabilities = CapsOf(perms);
    return runner;
  };
  std::map<int, TaskResult> results;
  auto pump = [&] { host.Pump(win, [&](const RefCnt<UmkaRunner> &, const TaskResult &r) { results[r.task_id] = r; }); };
  TaskRequest request;
  request.command = "echo";
  request.args = {"hi"};

  // Not declared: refused outright, the user isn't bothered.
  auto undeclared = make("undeclared", {});
  assert(host.Submit(undeclared, win, request) == 0 && asked.empty());

  // First task of a declared plugin: the user is asked once, and the task waits for the answer.
  auto asker = make("asker", {"tasks"});
  int first = host.Submit(asker, win, request);
  int second = host.Submit(asker, win, request);
  assert(first > 0 && second > 0 && asked == std::vector<std::string>{"asker:tasks"});
  pump();
  assert(results.empty());

  // "Deny": both are answered as refused, and later tasks are refused (no id) without another prompt.
  host.Answer("asker", false);
  assert(host.Submit(asker, win, request) == 0);
  pump();
  assert(results.size() == 2 && asked.size() == 1);
  for (int id : {first, second}) {
    assert(results[id].exit_code == -1 && results[id].output.find("did not allow") != std::string::npos);
  }
  assert(!host.Permitted(*asker));

  // "Allow": what waited runs.
  results.clear();
  auto friendly = make("friendly", {"tasks"});
  int waiting = host.Submit(friendly, win, request);
  assert(asked.size() == 2);
  host.Answer("friendly", true);
  pump();
  assert(results.size() == 1 && results[waiting].exit_code == 0 && results[waiting].output.find("hi") != std::string::npos);

  // A plugin that ships with the app isn't asked.
  results.clear();
  auto shipped_runner = make("shipped", {"process"});
  int shipped = host.Submit(shipped_runner, win, request);
  pump();
  assert(asked.size() == 2 && results[shipped].exit_code == 0);

  // With nobody to show the prompt to, the plugin is refused.
  results.clear();
  gate.ask = [&](void *, const std::string &plugin, Capability) { host.Answer(plugin, false); };
  auto nowhere_runner = make("nowhere", {"tasks"});
  int nowhere = host.Submit(nowhere_runner, win, request);
  pump();
  assert(results[nowhere].exit_code == -1);
}
REGISTER_TEST(test_tasks_ask_the_user_before_the_first_task);

void test_sqlite_asks_the_user_before_the_first_open()
{
  void *win = reinterpret_cast<void *>(0x1);
  ConsentGate gate;
  ConsentGate *previous = SqliteHostApi::consent;
  SqliteHostApi::consent = &gate;
  std::vector<std::string> asked;
  gate.ask = [&](void *, const std::string &plugin, Capability) { asked.push_back(plugin); };

  UmkaRunner undeclared;
  undeclared.plugin_name = "undeclared";
  assert(SqliteHostApi::Authorize(undeclared, win) == SqliteHostApi::Access::REFUSED && asked.empty());

  UmkaRunner db;
  db.plugin_name = "db";
  db.capabilities = CapsOf({"database"});
  // The call is synchronous, so the first one starts the prompt and is turned away.
  assert(SqliteHostApi::Authorize(db, win) == SqliteHostApi::Access::ASKING);
  assert(SqliteHostApi::Authorize(db, win) == SqliteHostApi::Access::ASKING && asked.size() == 1);
  assert(SqliteHostApi::Permitted(db));
  gate.Answer("db", Capability::SQLITE, true);
  assert(SqliteHostApi::Authorize(db, win) == SqliteHostApi::Access::ALLOWED);

  LuaRunner lua;
  lua.plugin_name = "lua-db";
  lua.capabilities = CapsOf({"sqlite"});
  assert(SqliteHostApi::Authorize(lua, win) == SqliteHostApi::Access::ASKING);
  gate.Answer("lua-db", Capability::SQLITE, false);
  assert(SqliteHostApi::Authorize(lua, win) == SqliteHostApi::Access::REFUSED && !SqliteHostApi::Permitted(lua));

  // A window that closed while asking: the next one asks again.
  UmkaRunner late;
  late.plugin_name = "late";
  late.capabilities = CapsOf({"sqlite"});
  assert(SqliteHostApi::Authorize(late, win) == SqliteHostApi::Access::ASKING);
  gate.Withdraw("late", Capability::SQLITE);
  assert(SqliteHostApi::Authorize(late, win) == SqliteHostApi::Access::ASKING && asked.size() == 4);

  SqliteHostApi::consent = nullptr;
  assert(!SqliteHostApi::Permitted(db) && SqliteHostApi::Authorize(db, win) == SqliteHostApi::Access::REFUSED);
  SqliteHostApi::consent = previous;
}
REGISTER_TEST(test_sqlite_asks_the_user_before_the_first_open);
