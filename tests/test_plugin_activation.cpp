// ExtHost::ActivatePlugin: the one way a plugin comes up, at load and at reload, in
// every language a main script can be in (WASM, Umka, Lua, JavaScript).
#include "test_common.hpp"
#include "Ext/Extension.hpp"
#include "Ext/UmkaHostApi.hpp"
#include "Services/CommandRegistry.hpp"
#include "TextEngine/Buffer.hpp"
#include <cassert>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace {

// One language: a script whose command `<plugin>.run` puts `tag` at the start of the
// active buffer, and one that doesn't come up.
struct RuntimeCase
{
  std::string plugin;
  std::string main;  // the main script's file name
  std::string label; // ExtHost::PluginRuntimeName
  std::string entry;
  std::string good;
  std::string bad;
  std::string tag;
};

std::string ReadWasmProbe()
{
  std::ifstream in(fs::path(__FILE__).parent_path() / "fixtures" / "wasm" / "redactor_probe.wasm", std::ios::binary);
  return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

std::vector<RuntimeCase> RuntimeCases()
{
  return {
    // insert_line_count puts the buffer's line count (1 here) at its start.
    {"act-wasm", "main.wasm", "WASM", "insert_line_count", ReadWasmProbe(), "not a wasm module", "1"},
    {"act-umka", "main.um", "Umka", "run",
     "import \"editor.um\"\nfn run*() { editor::insertText(0, 0, \"umka\") }\n", "fn run*( {\n", "umka"},
    {"act-lua", "main.lua", "Lua", "run",
     "local editor = require(\"redactor.editor\")\nfunction run() editor.insertText(0, 0, \"lua\") end\n",
     "function run(\n", "lua"},
#if REDACTOR_QUICKJS
    {"act-js", "main.js", "JavaScript", "run",
     "function run() { redactor.editor.insertText(0, 0, \"js\"); }\n", "function run( {\n", "js"},
#endif
  };
}

void WriteManifest(const fs::path &root, const RuntimeCase &c)
{
  fs::create_directories(root / c.plugin);
  std::ofstream(root / c.plugin / "plugin.toml") <<
    "[plugin]\nname = \"" << c.plugin << "\"\nversion = \"1.0.0\"\nmain = \"" << c.main << "\"\n"
    // The WASM probe edits the editor and builds a panel: its imports need these.
    << (c.label == "WASM" ? "permissions = [\"editor\", \"ui\"]\n" : "") << "\n"
    "[[commands]]\nid = \"" << c.plugin << ".run\"\ntitle = \"Run\"\nentry = \"" << c.entry << "\"\n\n"
    "[[configuration]]\nname = \"greeting\"\ntype = \"string\"\ndefault = \"hi\"\n";
  // The WASM probe has a panel to show: build_panel.
  if (c.label == "WASM") {
    std::ofstream(root / c.plugin / "plugin.toml", std::ios::app) <<
      "\n[[panels]]\nid = \"preview\"\ntitle = \"Probe\"\nrender = \"build_panel\"\n";
  }
}

// The script, dated `seconds` from now so a reload sees it as changed.
void WriteScript(const fs::path &root, const RuntimeCase &c, const std::string &text, int seconds)
{
  fs::path path = root / c.plugin / c.main;
  {
    std::ofstream out(path, std::ios::binary);
    out << text;
  }
  fs::last_write_time(path, fs::file_time_type::clock::now() + std::chrono::seconds(seconds));
}

const Ext *FindExt(const ExtHost &host, const std::string &name)
{
  for (const Ext &ext : host.extensions) {
    if (ext.name == name) return &ext;
  }
  return nullptr;
}

// Runs `<plugin>.run` on a one-line buffer; the buffer's text after it.
std::string RunOnBuffer(ExtHost &host, const std::string &plugin)
{
  Buffer buf;
  buf.Insert({0, 0}, "x");
  BufferCurs cur{0, 0};
  ScriptHost::SetActiveEditor(&buf,
      [&] { return cur; },
      [&] { return cur; },
      [&](std::vector<ScriptHost::BufferEdit> edits) {
        for (auto &e : edits) {
          BufferCurs at = Buffer::CursorsEqual(e.from, e.to) ? e.from : buf.Remove({e.from, e.to});
          cur = buf.Insert(at, e.new_text);
        }
      });
  bool ok = host.ExecuteCommand(plugin + ".run");
  ScriptHost::SetActiveEditor(nullptr, {}, {}, {});
  return ok ? buf.GetRange(buf.GetWholeRange()) : "<failed>";
}

// What a plugin that came up has, the same in every language.
void AssertActive(ExtHost &host, const CommandRegistry &registry, const RuntimeCase &c)
{
  const Ext *ext = FindExt(host, c.plugin);
  assert(ext);
  assert(ext->is_enabled && !ext->load_failed);
  assert(registry.Get(c.plugin + ".run") != nullptr);
  assert(host.script_bindings.count(c.plugin + ".run") == 1);
  assert(ScriptHost::GetManifestConfigDefault(c.plugin, "greeting") == "hi");
  assert(RunOnBuffer(host, c.plugin) == c.tag + "x");
}

} // namespace

// Each runtime is picked by the main script's extension, through one table.
void test_plugin_runtime_is_picked_by_extension()
{
  for (const RuntimeCase &c : RuntimeCases()) {
    PluginManifest manifest;
    manifest.main_script = c.main;
    assert(ExtHost::PluginRuntimeName(manifest) == c.label);
  }
  PluginManifest none;
  assert(ExtHost::PluginRuntimeName(none).empty());
  none.main_script = "main.py";
  assert(ExtHost::PluginRuntimeName(none).empty());
}
REGISTER_TEST(test_plugin_runtime_is_picked_by_extension);

// Every language comes up the same way: enabled, its command registered and bound,
// its manifest config defaults set. A good reload rebinds the command to the new
// script; a bad one leaves the running version as it was.
void test_each_runtime_activates_through_one_path()
{
  fs::path root = TestTempDir("redactor_plugin_activation");
  std::vector<RuntimeCase> cases = RuntimeCases();
  for (const RuntimeCase &c : cases) {
    WriteManifest(root, c);
    WriteScript(root, c, c.good, 0);
  }
  // A plugin without a script loads with nothing to run, and isn't a failure.
  fs::create_directories(root / "act-none");
  std::ofstream(root / "act-none" / "plugin.toml") << "[plugin]\nname = \"act-none\"\n";

  ExtHost host;
  CommandRegistry registry;
  host.LoadDirectoryWithRegistry(root.string(), &registry);
  assert(host.extensions.size() == cases.size() + 1);
  for (const RuntimeCase &c : cases) AssertActive(host, registry, c);
  const Ext *none = FindExt(host, "act-none");
  assert(none && none->is_enabled && !none->load_failed);

  // A good reload: the same script again, dated later.
  for (const RuntimeCase &c : cases) WriteScript(root, c, c.good, 2);
  host.PollForChanges();
  for (const RuntimeCase &c : cases) AssertActive(host, registry, c);

  // A bad reload keeps the running version.
  for (const RuntimeCase &c : cases) WriteScript(root, c, c.bad, 4);
  host.PollForChanges();
  for (const RuntimeCase &c : cases) AssertActive(host, registry, c);

  host.Destroy();
  fs::remove_all(root);
}
REGISTER_TEST(test_each_runtime_activates_through_one_path);

// In every language, a script that doesn't come up leaves its plugin listed but
// disabled, with no command registered or bound.
void test_each_runtime_failed_load_is_disabled()
{
  fs::path root = TestTempDir("redactor_plugin_activation_bad");
  std::vector<RuntimeCase> cases = RuntimeCases();
  for (const RuntimeCase &c : cases) {
    WriteManifest(root, c);
    WriteScript(root, c, c.bad, 0);
  }

  ExtHost host;
  CommandRegistry registry;
  host.LoadDirectoryWithRegistry(root.string(), &registry);
  assert(host.extensions.size() == cases.size());
  for (const RuntimeCase &c : cases) {
    const Ext *ext = FindExt(host, c.plugin);
    assert(ext);
    assert(!ext->is_enabled && ext->load_failed);
    assert(registry.Get(c.plugin + ".run") == nullptr);
    assert(host.script_bindings.count(c.plugin + ".run") == 0);
  }

  host.Destroy();
  fs::remove_all(root);
}
REGISTER_TEST(test_each_runtime_failed_load_is_disabled);

// In every language, a plugin whose script failed at load and is then fixed comes up on
// the reload as if it had loaded well: enabled, its command registered and bound to the
// new script, its panels there. WASM plugins used to get no command bindings (and no
// panels) here, so their commands were listed and did nothing.
void test_each_runtime_failed_then_fixed_plugin_works_after_reload()
{
  fs::path root = TestTempDir("redactor_plugin_activation_fixed");
  std::vector<RuntimeCase> cases = RuntimeCases();
  for (const RuntimeCase &c : cases) {
    WriteManifest(root, c);
    WriteScript(root, c, c.bad, 0);
  }

  ExtHost host;
  CommandRegistry registry;
  host.LoadDirectoryWithRegistry(root.string(), &registry);
  for (const RuntimeCase &c : cases) assert(FindExt(host, c.plugin)->load_failed);
  assert(host.panels.count("act-wasm/preview") == 0);

  for (const RuntimeCase &c : cases) WriteScript(root, c, c.good, 2);
  host.PollForChanges();
  for (const RuntimeCase &c : cases) AssertActive(host, registry, c);
  auto panel = host.panels.find("act-wasm/preview");
  assert(panel != host.panels.end() && panel->second.wasm);

  host.Destroy();
  fs::remove_all(root);
}
REGISTER_TEST(test_each_runtime_failed_then_fixed_plugin_works_after_reload);
