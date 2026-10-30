// ExtHost::CallScope: what a plugin's host functions see during one call, on
// a real app's windows (see test_app.hpp).
#include "test_app.hpp"
#include "Ext/Extension.hpp"
#include "Ext/LuaHostApi.hpp"
#include "Ext/UmkaHostApi.hpp"

// A call made from inside another (a modal's result handled while a command
// still runs) gets its own window and editor, and the outer call finds its
// own, and the widgets it built, as they were.
void test_ext_call_scope_nests()
{
  TestApp t({{"notes.txt", "hello\n"}}, "notes.txt");
  assert(t.FramesUntil([&] { return t.ActiveEditor() != nullptr; }));
  Editor *editor = t.ActiveEditor();
  RedactorWindow *first = &t.Window(0);
  RedactorWindow *second = t.app->CreateWindow("second", 800, 600);
  t.Frames(2);
  ExtHost &host = t.app->ext_host;

  assert(UmkaHostApi::GetActiveWindow() == nullptr);
  {
    ExtHost::CallScope outer(host, first);
    assert(UmkaHostApi::GetActiveWindow() == first);
    assert(UmkaHostApi::GetActiveBuffer() == &editor->buffer);
    DeclarativeWidget label;
    label.kind = WidgetKind::TEXT;
    label.text = "built by the outer call";
    int handle = UmkaHostApi::PushWidget(label);
    assert(UmkaHostApi::ValidHandle(handle));

    {
      ExtHost::CallScope inner(host, second);
      assert(UmkaHostApi::GetActiveWindow() == second);
      assert(UmkaHostApi::GetActiveBuffer() != &editor->buffer);
      assert(!UmkaHostApi::ValidHandle(handle));  // the inner call's widgets are its own
    }

    assert(UmkaHostApi::GetActiveWindow() == first);
    assert(UmkaHostApi::GetActiveBuffer() == &editor->buffer);
    assert(UmkaHostApi::ValidHandle(handle));
    assert(UmkaHostApi::GetWidget(handle)->text == "built by the outer call");
  }
  // Nothing outlives the outermost call.
  assert(UmkaHostApi::GetActiveWindow() == nullptr);
  assert(UmkaHostApi::GetActiveBuffer() == nullptr);
  assert(!LuaHostApi::GetActiveRunner().Lock());
}
REGISTER_TEST(test_ext_call_scope_nests);

// The git and GitHub hosts a plugin reaches are the ones of the ExtHost the
// call came through, for that call only: none is left pointing at a host
// that's gone.
void test_ext_call_scope_binds_its_hosts()
{
  ExtHost outer_host;
  {
    ExtHost::CallScope outer(outer_host, nullptr);
    assert(UmkaHostApi::GetGitHost() == &outer_host.git);
    {
      ExtHost inner_host;
      ExtHost::CallScope inner(inner_host, nullptr);
      assert(UmkaHostApi::GetGitHost() == &inner_host.git);
    }
    assert(UmkaHostApi::GetGitHost() == &outer_host.git);
  }
  assert(UmkaHostApi::GetGitHost() == nullptr);
  {
    ExtHost made_and_gone;
  }
  assert(UmkaHostApi::GetGitHost() == nullptr);
}
REGISTER_TEST(test_ext_call_scope_binds_its_hosts);

// A Lua panel button's own closure runs while the panel is drawn, not from a
// plugin call: it too sees the window's editor (and can show a modal there).
void test_ext_panel_closure_sees_editor()
{
  TestApp t({{"notes.txt", "hello\n"},
             {"plugins/scope-probe/plugin.toml",
              "[plugin]\nname = \"scope-probe\"\nversion = \"1.0.0\"\nmain = \"main.lua\"\n\n"
              "[[panels]]\nid = \"probe\"\ntitle = \"Probe\"\nrender = \"renderProbe\"\n"},
             {"plugins/scope-probe/main.lua",
              "local ui = require(\"redactor.ui\")\n"
              "local panel = require(\"redactor.panel\")\n"
              "local editor = require(\"redactor.editor\")\n"
              "local window = require(\"redactor.window\")\n"
              "function renderProbe(panelId)\n"
              "  panel.setRoot({ ui.button(\"Probe the editor\", function()\n"
              "    window.setStatusBarItem(\"probe_seen\", \"[\" .. editor.getText() .. \"]\")\n"
              "  end) })\n"
              "end\n"}},
            "notes.txt");
  assert(t.FramesUntil([&] { return t.ActiveEditor() != nullptr; }));
  t.app->ext_host.LoadDirectoryWithRegistry((t.workspace / "plugins").string(), &t.app->commands);

  RedactorWindow &w = t.Window();
  w.layout.show_sidebar = true;
  w.layout.show_sidebar_panel = true;
  w.sidebar_view = SidebarViewKind::PLUGIN_PANEL;
  w.plugin_panel = "scope-probe/probe";
  assert(t.FramesUntil([&] { return t.app->ext_host.panels["scope-probe/probe"].has_root; }));

  // The button is somewhere down the panel: click down it until it reports.
  // Only inside the panel: a click on the title bar can open a menu, and the
  // next one pick something from it.
  Editor *editor = t.ActiveEditor();
  SDL_FRect panel = w.layout.sidebar_panel_rect;
  assert(panel.w > 0 && panel.h > 0);
  for (float y = panel.y + 2; y < panel.y + panel.h && UmkaHostApi::GetStatusBarItem("probe_seen").empty(); y += 6) {
    t.Click(panel.x + 30, y);
  }
  printf("probe_seen = %s\n", UmkaHostApi::GetStatusBarItem("probe_seen").c_str());
  assert(t.ActiveEditor() == editor);
  assert(UmkaHostApi::GetStatusBarItem("probe_seen") == "[hello\n]");
}
REGISTER_TEST(test_ext_panel_closure_sees_editor);

// A plugin whose script doesn't come up is listed as disabled and gets no commands. When
// it is reloaded and the script comes up, it is enabled and its commands are registered.
void test_ext_failed_load_has_no_commands()
{
  TestApp t({{"notes.txt", "x\n"},
             {"plugins/broken-lua/plugin.toml",
              "[plugin]\nname = \"broken-lua\"\nversion = \"1.0.0\"\nmain = \"main.lua\"\n\n"
              "[[commands]]\nid = \"brokenLua.run\"\ntitle = \"Broken Lua\"\nentry = \"run\"\n"},
             {"plugins/broken-lua/main.lua", "function run(\n"},
             {"plugins/broken-umka/plugin.toml",
              "[plugin]\nname = \"broken-umka\"\nversion = \"1.0.0\"\nmain = \"main.um\"\n\n"
              "[[commands]]\nid = \"brokenUmka.run\"\ntitle = \"Broken Umka\"\nentry = \"run\"\n"},
             {"plugins/broken-umka/main.um", "fn run*( {\n"}},
            "notes.txt");
  t.app->ext_host.LoadDirectoryWithRegistry((t.workspace / "plugins").string(), &t.app->commands);

  Ext *lua = nullptr;
  Ext *umka = nullptr;
  for (Ext &ext : t.app->ext_host.extensions) {
    if (ext.name == "broken-lua") lua = &ext;
    if (ext.name == "broken-umka") umka = &ext;
  }
  assert(lua && umka);
  assert(!lua->is_enabled && lua->load_failed);
  assert(!umka->is_enabled && umka->load_failed);
  assert(t.app->commands.Get("brokenLua.run") == nullptr);
  assert(t.app->commands.Get("brokenUmka.run") == nullptr);

  // The recovery a successful reload makes: enabled, with its commands registered.
  t.app->ext_host.ReloadSucceeded(*lua);
  assert(lua->is_enabled && !lua->load_failed);
  assert(t.app->commands.Get("brokenLua.run") != nullptr);
  assert(t.app->commands.Get("brokenUmka.run") == nullptr);
}
REGISTER_TEST(test_ext_failed_load_has_no_commands);
