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

// Go to Line (Ctrl+G) opens the file switcher in line mode: a number, with an
// optional :column, moves the cursor there and closes it. Past the end goes to
// the last line; without a number there is nothing to run (#459).
void test_app_layout_commands_go_to_line()
{
  std::string text;
  for (int i = 1; i <= 100; i++) text += "line " + std::to_string(i) + "\n";
  TestApp t({{"a.txt", text}}, "a.txt");
  RedactorWindow &w = t.Window();
  assert(t.FramesUntil([&] { return w.GetEditor() != nullptr; }));
  Editor *ed = w.GetEditor();

  t.Key(SDLK_G, SDL_KMOD_CTRL);
  assert(w.file_switcher.open);
  assert(w.file_switcher.search.buf == ":");

  t.Key(SDLK_LSHIFT);  // a key press that is no shortcut: text after a shortcut is dropped
  t.Type("42");
  t.Key(SDLK_RETURN);
  t.Frames(2);
  assert(!w.file_switcher.open);
  assert(ed->cursor_a.line == 41 && ed->cursor_a.column == 0);
  assert(ed->cursor_a.line == ed->cursor_b.line);

  // A column after a second colon.
  assert(t.Command("workbench.action.gotoLine"));
  t.Type("7:3");
  t.Key(SDLK_RETURN);
  t.Frames(2);
  assert(!w.file_switcher.open);
  assert(ed->cursor_a.line == 6 && ed->cursor_a.column == 2);

  // Past the end: the last line (the empty one after the final newline).
  const int last = (int)ed->buffer.lines.size() - 1;
  assert(t.Command("workbench.action.gotoLine"));
  t.Type("9999");
  t.Key(SDLK_RETURN);
  t.Frames(2);
  assert(ed->cursor_a.line == last);

  // No number yet: Enter does nothing and the box stays.
  assert(t.Command("workbench.action.gotoLine"));
  t.Key(SDLK_RETURN);
  t.Frames(2);
  assert(w.file_switcher.open);
  assert(ed->cursor_a.line == last);

  // Ctrl+G again closes it, as the switcher's own key does.
  assert(t.Command("workbench.action.gotoLine"));
  assert(!w.file_switcher.open);

  // Back goes to where the cursor was before the jump.
  ed->cursor_a = ed->cursor_b = {3, 0};
  assert(t.Command("workbench.action.gotoLine"));
  t.Type("50");
  t.Key(SDLK_RETURN);
  t.Frames(2);
  assert(ed->cursor_a.line == 49);
  assert(t.Command("workbench.action.navigateBack"));
  assert(w.GetEditor()->cursor_a.line == 3);
}
REGISTER_TEST(test_app_layout_commands_go_to_line);
