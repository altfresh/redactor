#include "test_app.hpp"

// The layout and zoom commands, run by id as the keyboard shortcuts and the
// command palette run them.

static bool _Run(TestApp &t, const char *id)
{
  CommandContext ctx(t.Window());
  return t.app->commands.Execute(id, ctx);
}

static bool _Near(F32 a, F32 b) { return a > b - 0.001f && a < b + 0.001f; }

// Toggles flip on the first run and back on the second.
void test_app_layout_commands_toggle()
{
  TestApp t;
  RedactorWindow &w = t.Window();

  bool sidebar = w.layout.show_sidebar;
  assert(_Run(t, "workbench.action.toggleSidebar"));
  assert(w.layout.show_sidebar == !sidebar);
  assert(_Run(t, "workbench.action.toggleSidebar"));
  assert(w.layout.show_sidebar == sidebar);

  bool term = w.layout.show_term;
  assert(_Run(t, "workbench.action.toggleTerminal"));
  assert(w.layout.show_term == !term);
  assert(_Run(t, "workbench.action.toggleTerminal"));
  assert(w.layout.show_term == term);

  bool minimap = w.minimap.show;
  assert(_Run(t, "workbench.action.toggleMinimap"));
  assert(w.minimap.show == !minimap);
  assert(_Run(t, "workbench.action.toggleMinimap"));
  assert(w.minimap.show == minimap);
}
REGISTER_TEST(test_app_layout_commands_toggle);

// Outline focus opens the sidebar on the outline view, even from hidden.
void test_app_layout_commands_outline_focus()
{
  TestApp t;
  RedactorWindow &w = t.Window();
  w.layout.show_sidebar = false;
  w.layout.show_sidebar_panel = false;
  assert(_Run(t, "outline.focus"));
  assert(w.layout.show_sidebar && w.layout.show_sidebar_panel);
  assert(w.sidebar_view == SidebarViewKind::OUTLINE);
}
REGISTER_TEST(test_app_layout_commands_outline_focus);

// The file switcher lists the project's files and opens fresh each time; the
// command palette and it shut each other.
void test_app_layout_commands_switcher_and_palette()
{
  TestApp t({{"alpha.txt", "a\n"}, {"sub/beta.txt", "b\n"}});
  RedactorWindow &w = t.Window();
  assert(t.FramesUntil([&] { return w.file_tree.has_value() && w.file_tree->nodes.size() >= 3; }));

  assert(_Run(t, "workbench.action.toggleFuzzySwitcher"));
  assert(w.file_switcher.open && w.file_switcher.search.focused);
  assert(w.file_switcher.selected == 0 && !w.file_switcher.execute);
  bool has_alpha = false, has_beta = false, has_dir = false;
  for (const std::string &path : w.file_switcher.indexed_files) {
    if (path == (t.workspace / "alpha.txt").string()) has_alpha = true;
    if (path == (t.workspace / "sub" / "beta.txt").string()) has_beta = true;
    if (path == (t.workspace / "sub").string()) has_dir = true;
  }
  assert(has_alpha && has_beta && !has_dir);  // files only

  // The palette takes over from the switcher.
  assert(_Run(t, "workbench.action.commandPalette"));
  assert(w.action_menu.open && !w.file_switcher.open);
  assert(w.action_menu.search.buf.empty() && w.action_menu.search.focused);
  // And the switcher back from the palette.
  assert(_Run(t, "workbench.action.toggleFuzzySwitcher"));
  assert(w.file_switcher.open && !w.action_menu.open);

  // Run again, each closes.
  assert(_Run(t, "workbench.action.toggleFuzzySwitcher"));
  assert(!w.file_switcher.open);
  assert(_Run(t, "workbench.action.commandPalette"));
  assert(_Run(t, "workbench.action.commandPalette"));
  assert(!w.action_menu.open);
}
REGISTER_TEST(test_app_layout_commands_switcher_and_palette);

// The symbol pickers open, one for the file and one for the workspace.
void test_app_layout_commands_symbol_pickers()
{
  TestApp t({{"a.txt", "text\n"}}, "a.txt");
  RedactorWindow &w = t.Window();
  assert(_Run(t, "workbench.action.gotoSymbol"));
  assert(w.symbol_picker.open);
  w.symbol_picker.open = false;
  assert(_Run(t, "workbench.action.showAllSymbols"));
  assert(w.symbol_picker.open);
}
REGISTER_TEST(test_app_layout_commands_symbol_pickers);

// Insert Color needs an editor; it opens the picker.
void test_app_layout_commands_insert_color()
{
  TestApp t({{"a.txt", "text\n"}}, "a.txt");
  RedactorWindow &w = t.Window();
  assert(t.FramesUntil([&] { return w.GetEditor() != nullptr; }));
  assert(!w.color_picker.open);
  assert(_Run(t, "editor.action.insertColor"));
  assert(w.color_picker.open);
}
REGISTER_TEST(test_app_layout_commands_insert_color);

// UI zoom steps by a tenth within the Settings range, and resets to 1.
void test_app_layout_commands_ui_zoom()
{
  TestApp t;
  RedactorWindow &w = t.Window();
  assert(_Run(t, "workbench.action.zoomReset"));
  assert(_Near(t.app->config.ui_scale, 1.0f));
  assert(_Run(t, "workbench.action.zoomIn"));
  assert(_Near(t.app->config.ui_scale, 1.1f));
  assert(_Run(t, "workbench.action.zoomOut"));
  assert(_Run(t, "workbench.action.zoomOut"));
  assert(_Near(t.app->config.ui_scale, 0.9f));
  assert(_Near(w.scale, 0.9f * w.pixel_ratio));

  for (int i = 0; i < 40; i++) assert(_Run(t, "workbench.action.zoomOut"));
  assert(_Near(t.app->config.ui_scale, 0.5f));
  for (int i = 0; i < 40; i++) assert(_Run(t, "workbench.action.zoomIn"));
  assert(_Near(t.app->config.ui_scale, 3.0f));
  assert(_Run(t, "workbench.action.zoomReset"));
  assert(_Near(t.app->config.ui_scale, 1.0f));
}
REGISTER_TEST(test_app_layout_commands_ui_zoom);

// Editor and terminal text zoom step by a tenth, stay within 0.25..4, and reset.
void test_app_layout_commands_text_zoom()
{
  TestApp t;
  RedactorWindow &w = t.Window();
  struct Case { const char *in, *out, *reset; F32 RedactorWindow::*scale; };
  for (const Case &c : {Case{"editor.action.fontZoomIn", "editor.action.fontZoomOut", "editor.action.fontZoomReset",
                             &RedactorWindow::font_scale},
                        Case{"terminal.action.zoomIn", "terminal.action.zoomOut", "terminal.action.zoomReset",
                             &RedactorWindow::terminal_font_scale}}) {
    F32 &scale = w.*c.scale;
    assert(_Run(t, c.in));
    assert(_Near(scale, 1.1f));
    assert(_Run(t, c.out));
    assert(_Run(t, c.out));
    assert(_Near(scale, 0.9f));
    for (int i = 0; i < 60; i++) assert(_Run(t, c.out));
    assert(_Near(scale, 0.25f));
    for (int i = 0; i < 60; i++) assert(_Run(t, c.in));
    assert(_Near(scale, 4.0f));
    assert(_Run(t, c.reset));
    assert(_Near(scale, 1.0f));
  }
}
REGISTER_TEST(test_app_layout_commands_text_zoom);

// File tree zoom is the tree's; the sidebar's zoom belongs to whichever view
// is showing.
void test_app_layout_commands_sidebar_zoom()
{
  TestApp t;
  RedactorWindow &w = t.Window();
  const SidebarViewKind tree = SidebarViewKind::FILE_TREE;
  assert(_Run(t, "fileTree.action.zoomReset"));
  assert(_Near(w.GetSidebarZoom(tree), 1.0f));
  assert(_Run(t, "fileTree.action.zoomIn"));
  assert(_Near(w.GetSidebarZoom(tree), 1.1f));
  assert(_Run(t, "fileTree.action.zoomOut"));
  assert(_Run(t, "fileTree.action.zoomOut"));
  assert(_Near(w.GetSidebarZoom(tree), 0.9f));
  assert(_Run(t, "fileTree.action.zoomReset"));
  assert(_Near(w.GetSidebarZoom(tree), 1.0f));

  // The generic sidebar commands act on the current view, not the tree.
  w.sidebar_view = SidebarViewKind::OUTLINE;
  assert(_Run(t, "sidebar.action.zoomIn"));
  assert(_Near(w.GetSidebarZoom(SidebarViewKind::OUTLINE), 1.1f));
  assert(_Near(w.GetSidebarZoom(tree), 1.0f));
  assert(_Run(t, "sidebar.action.zoomOut"));
  assert(_Run(t, "sidebar.action.zoomOut"));
  assert(_Near(w.GetSidebarZoom(SidebarViewKind::OUTLINE), 0.9f));
  assert(_Run(t, "sidebar.action.zoomReset"));
  assert(_Near(w.GetSidebarZoom(SidebarViewKind::OUTLINE), 1.0f));
}
REGISTER_TEST(test_app_layout_commands_sidebar_zoom);
