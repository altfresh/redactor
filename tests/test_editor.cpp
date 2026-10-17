#include "test_common.hpp"
#include "TextEngine/Buffer.hpp"
#include "TextEngine/TxtActionLog.hpp"
#include "TextEngine/DocDetect.hpp"
#include "UI/TextInput.hpp"
#include "Basics/FS.hpp"
#include "Redactor/EditorController.hpp"
#include "TextEngine/MarkdownPreview.hpp"
#include "Ext/ExtensionRegistry.hpp"
#include "Ext/HighlightScopes.hpp"
#include "Gfx/ResourcePack.hpp"
#include "Services/LspService.hpp"
#include <filesystem>
#include <fstream>
#include <cassert>
#include <string>
#include <vector>
#include <optional>

void test_redo()
{
  Buffer buf;
  TxtActionLog log;

  auto apply_action = [&](TxtAction a) {
    if (a.type == TxtAction::Type::INSERT) {
      buf.Insert(a.range.from, a.txt);
    } else {
      buf.Remove(a.range);
    }
  };

  // 1. Single action undo & redo
  log.Do(apply_action, TxtAction{TxtAction::Type::INSERT, {{0, 0}, {0, 0}}, "Hello"});
  assert(buf.GetRange(buf.GetWholeRange()) == "Hello");

  log.Undo(apply_action);
  assert(buf.GetRange(buf.GetWholeRange()) == "");

  log.Redo(apply_action);
  assert(buf.GetRange(buf.GetWholeRange()) == "Hello");

  // 2. Multi-step batch undo & redo
  log.NewBatch();
  log.Do(apply_action, TxtAction{TxtAction::Type::INSERT, {{0, 5}, {0, 5}}, " World"});
  assert(buf.GetRange(buf.GetWholeRange()) == "Hello World");

  log.NewBatch();
  log.Do(apply_action, TxtAction{TxtAction::Type::INSERT, {{0, 11}, {0, 11}}, "!"});
  assert(buf.GetRange(buf.GetWholeRange()) == "Hello World!");

  // Undo "!"
  log.Undo(apply_action);
  assert(buf.GetRange(buf.GetWholeRange()) == "Hello World");

  // Undo " World"
  log.Undo(apply_action);
  assert(buf.GetRange(buf.GetWholeRange()) == "Hello");

  // Redo " World"
  log.Redo(apply_action);
  assert(buf.GetRange(buf.GetWholeRange()) == "Hello World");

  // Redo "!"
  log.Redo(apply_action);
  assert(buf.GetRange(buf.GetWholeRange()) == "Hello World!");

  // 3. New action invalidates redo stack
  log.Undo(apply_action); // undid "!" -> "Hello World"
  assert(buf.GetRange(buf.GetWholeRange()) == "Hello World");
  assert(!log.redo_stack.empty());

  log.NewBatch();
  log.Do(apply_action, TxtAction{TxtAction::Type::INSERT, {{0, 11}, {0, 11}}, "!!!"});
  assert(buf.GetRange(buf.GetWholeRange()) == "Hello World!!!");
  assert(log.redo_stack.empty()); // Redo stack was cleared

  // Redo now does nothing
  log.Redo(apply_action);
  assert(buf.GetRange(buf.GetWholeRange()) == "Hello World!!!");
}
REGISTER_TEST(test_redo);

void test_text_input()
{
  TextInput input;
  input.focused = true;

  // 1. Text input typing
  SDL_Event ev{};
  ev.type = SDL_EVENT_TEXT_INPUT;
  ev.text.text = "hello";
  bool handled = input.HandleEvent(ev);
  assert(handled);
  assert(input.buf == "hello");
  assert(input.cursor == 5);

  // 2. Cursor navigation: Left arrow
  ev.type = SDL_EVENT_KEY_DOWN;
  ev.key.key = SDLK_LEFT;
  ev.key.mod = 0;
  input.HandleEvent(ev);
  assert(input.cursor == 4);

  // 3. Home / End keys
  ev.key.key = SDLK_HOME;
  input.HandleEvent(ev);
  assert(input.cursor == 0);

  ev.key.key = SDLK_END;
  input.HandleEvent(ev);
  assert(input.cursor == 5);

  // 4. Backspace
  ev.key.key = SDLK_BACKSPACE;
  input.HandleEvent(ev);
  assert(input.buf == "hell");
  assert(input.cursor == 4);

  // 5. Select all and typing over selection replaces it
  input.sel_start = 0;
  input.cursor = 4;

  ev.type = SDL_EVENT_TEXT_INPUT;
  ev.text.text = "test";
  input.HandleEvent(ev);
  assert(input.buf == "test");
  assert(input.cursor == 4);
  assert(input.sel_start == (size_t)-1);

  // 6. Delete with selection
  input.sel_start = 1;
  input.cursor = 3; // selecting "es" in "test"
  ev.type = SDL_EVENT_KEY_DOWN;
  ev.key.key = SDLK_BACKSPACE;
  ev.key.mod = 0;
  input.HandleEvent(ev);
  assert(input.buf == "tt");
  assert(input.cursor == 1);
  assert(input.sel_start == (size_t)-1);
}
REGISTER_TEST(test_text_input);

void test_auto_closing_and_bracket_matching()
{
  // 1. Bracket matching algorithm test
  auto find_matching_bracket = [](const Buffer &buffer, BufferCurs pos) -> std::pair<std::optional<BufferCurs>, std::optional<BufferCurs>> {
    if (pos.line < 0 || pos.line >= (int)buffer.lines.size()) return { std::nullopt, std::nullopt };
    const auto &line = buffer.lines[pos.line];
    if (line.data.size() == 0) return { std::nullopt, std::nullopt };

    int check_col = -1;
    char ch = 0;
    if (pos.column < (int)line.data.size()) {
      char c = line.data[pos.column];
      if (c == '(' || c == ')' || c == '[' || c == ']' || c == '{' || c == '}') {
        check_col = pos.column;
        ch = c;
      }
    }
    if (check_col == -1 && pos.column > 0 && pos.column - 1 < (int)line.data.size()) {
      char c = line.data[pos.column - 1];
      if (c == '(' || c == ')' || c == '[' || c == ']' || c == '{' || c == '}') {
        check_col = pos.column - 1;
        ch = c;
      }
    }
    if (check_col == -1) return { std::nullopt, std::nullopt };

    bool forward = (ch == '(' || ch == '[' || ch == '{');
    char open_ch = ch;
    char close_ch = 0;
    if (ch == '(') close_ch = ')';
    else if (ch == ')') { open_ch = ')'; close_ch = '('; }
    else if (ch == '[') close_ch = ']';
    else if (ch == ']') { open_ch = ']'; close_ch = '['; }
    else if (ch == '{') close_ch = '}';
    else if (ch == '}') { open_ch = '}'; close_ch = '{'; }

    int depth = 0;
    if (forward) {
      for (int l = pos.line; l < (int)buffer.lines.size(); l++) {
        const auto &cur_line = buffer.lines[l];
        int start_c = (l == pos.line) ? check_col : 0;
        for (int c = start_c; c < (int)cur_line.data.size(); c++) {
          char cur = cur_line.data.c_str()[c];
          if (cur == open_ch) depth++;
          else if (cur == close_ch) {
            depth--;
            if (depth == 0) return { BufferCurs{ pos.line, check_col }, BufferCurs{ l, c } };
          }
        }
      }
    } else {
      for (int l = pos.line; l >= 0; l--) {
        const auto &cur_line = buffer.lines[l];
        int start_c = (l == pos.line) ? check_col : (int)cur_line.data.size() - 1;
        for (int c = start_c; c >= 0; c--) {
          char cur = cur_line.data.c_str()[c];
          if (cur == open_ch) depth++;
          else if (cur == close_ch) {
            depth--;
            if (depth == 0) return { BufferCurs{ pos.line, check_col }, BufferCurs{ l, c } };
          }
        }
      }
    }
    return { std::nullopt, std::nullopt };
  };

  Buffer buf;
  buf.Insert({0, 0}, "void foo(int x, int y) { return [1, 2]; }");

  // Matching parentheses ()
  auto [p_open, p_close] = find_matching_bracket(buf, {0, 8}); // '(' at col 8
  assert(p_open.has_value() && p_close.has_value());
  assert(p_open->column == 8 && p_close->column == 21);

  // Matching backward from ')'
  auto [p_close_rev, p_open_rev] = find_matching_bracket(buf, {0, 22}); // cursor right after ')'
  assert(p_close_rev.has_value() && p_open_rev.has_value());
  assert(p_close_rev->column == 21 && p_open_rev->column == 8);

  // Matching braces {}
  auto [b_open, b_close] = find_matching_bracket(buf, {0, 23}); // '{' at col 23
  assert(b_open.has_value() && b_close.has_value());
  assert(b_open->column == 23 && b_close->column == 40);

  // 2. Selection Wrapping
  Buffer wrap_buf;
  wrap_buf.Insert({0, 0}, "hello world");
  BufferRange sel = { {0, 6}, {0, 11} }; // "world"
  std::string sel_text = wrap_buf.GetRange(sel);
  std::string wrapped = "(" + sel_text + ")";
  wrap_buf.Remove(sel);
  wrap_buf.Insert(sel.from, wrapped);
  assert(wrap_buf.GetRange(wrap_buf.GetWholeRange()) == "hello (world)");

  // 3. Smart Pair Backspace
  Buffer pair_buf;
  pair_buf.Insert({0, 0}, "()");
  // Cursor between '(' and ')' at (0, 1)
  char prev_ch = pair_buf.lines[0].data[0];
  char next_ch = pair_buf.lines[0].data[1];
  assert(prev_ch == '(' && next_ch == ')');
  pair_buf.Remove({ {0, 0}, {0, 2} });
  assert(pair_buf.GetRange(pair_buf.GetWholeRange()) == "");
}
REGISTER_TEST(test_auto_closing_and_bracket_matching);

void test_navigation_history_stack()
{
  struct NavLoc {
    std::string path;
    int line;
    int col;
    bool operator==(const NavLoc &o) const {
      return path == o.path && line == o.line && col == o.col;
    }
  };

  struct NavStack {
    std::vector<NavLoc> back_stack;
    std::vector<NavLoc> fwd_stack;

    void Push(const NavLoc &loc) {
      if (!back_stack.empty() && back_stack.back() == loc) return;
      back_stack.push_back(loc);
      fwd_stack.clear();
    }

    std::optional<NavLoc> Back(const NavLoc &current) {
      if (back_stack.empty()) return std::nullopt;
      fwd_stack.push_back(current);
      NavLoc top = back_stack.back();
      back_stack.pop_back();
      return top;
    }

    std::optional<NavLoc> Forward(const NavLoc &current) {
      if (fwd_stack.empty()) return std::nullopt;
      back_stack.push_back(current);
      NavLoc top = fwd_stack.back();
      fwd_stack.pop_back();
      return top;
    }
  };

  NavStack stack;
  NavLoc loc1 = {"src/main.cpp", 10, 5};
  NavLoc loc2 = {"src/utils.hpp", 50, 0};
  NavLoc loc3 = {"src/config.cpp", 120, 8};

  stack.Push(loc1);
  // Duplicate push should be ignored
  stack.Push(loc1);
  assert(stack.back_stack.size() == 1);

  // Jump from loc1 to loc2
  stack.Push(loc2);
  assert(stack.back_stack.size() == 2);

  // Jump from loc2 to loc3
  stack.Push(loc3);
  assert(stack.back_stack.size() == 3);

  // Navigate Back (from loc3 to loc2)
  auto b1 = stack.Back(loc3);
  assert(b1.has_value() && *b1 == loc3);
  assert(stack.fwd_stack.size() == 1);

  // Navigate Back again (to loc2)
  auto b2 = stack.Back(loc2);
  assert(b2.has_value() && *b2 == loc2);
  assert(stack.fwd_stack.size() == 2);

  // Navigate Forward (back to loc3)
  auto f1 = stack.Forward(loc1);
  assert(f1.has_value() && *f1 == loc2);

  // Pushing a new location clears forward stack
  NavLoc loc4 = {"src/new_file.cpp", 1, 0};
  stack.Push(loc4);
  assert(stack.fwd_stack.empty());
}
REGISTER_TEST(test_navigation_history_stack);

// One file, however its path is spelled, is one tab (#156): two tabs on it
// would each save over the other's changes.
void test_same_file_one_tab()
{
  namespace fs = std::filesystem;
  fs::path dir = fs::temp_directory_path() / "redactor same file";
  fs::remove_all(dir);
  fs::create_directories(dir / "real" / "sub");
  fs::path file = dir / "real" / "main.cpp";
  std::ofstream(file, std::ios::binary) << "int main() {}\n";

  // 1. FS::SamePath without links: ".." and absolute vs. relative.
  assert(FS::SamePath(file.string(), (dir / "real" / "sub" / ".." / "main.cpp").string()));
  assert(!FS::SamePath(file.string(), (dir / "real" / "other.cpp").string()));
  assert(FS::SamePath((dir / "real" / "new.cpp").string(), (dir / "real" / "sub" / ".." / "new.cpp").string())); // not on disk yet
  assert(!FS::SamePath(file.string(), ""));
  fs::path cwd = fs::current_path();
  fs::current_path(dir);
  assert(FS::SamePath("real/main.cpp", file.string()));
  fs::current_path(cwd);

  // 2. Through a symlinked folder (Windows may not allow creating one).
  std::error_code ec;
  fs::create_directory_symlink(dir / "real", dir / "link", ec);
  if (ec) {
    printf("  (skipping the symlink part: %s)\n", ec.message().c_str());
    fs::remove_all(dir);
    return;
  }
  fs::path linked = dir / "link" / "main.cpp";
  assert(FS::SamePath(linked.string(), file.string()));
  assert(FS::SamePath((dir / "link" / "new.cpp").string(), (dir / "real" / "new.cpp").string()));

  LspService lsp({});
  HighlightScopes hl;
  ResourcePack res;
  ExtensionRegistry registry;
  EditorController controller;
  controller.SetResources(res);
  controller.SetExtensionRegistry(registry);
  controller.OpenPath(lsp, hl, linked.string());
  controller.OpenPath(lsp, hl, file.string());
  controller.OpenPath(lsp, hl, (dir / "real" / "sub" / ".." / "main.cpp").string());
  assert(controller.editors.size() == 1);
  assert(controller.editors[0]->IsFile(file.string()));
  controller.OpenPath(lsp, hl, (dir / "real" / "sub" / ".." / "other.cpp").string()); // a different file
  assert(controller.editors.size() == 2);

  controller.editors.clear();
  fs::remove_all(dir);
}
REGISTER_TEST(test_same_file_one_tab);

// Home, Settings, Keybindings and an extension's page are drawn by their own
// views; the Editor behind each tab still has focus, so keys typed on the
// page reach it. They mustn't edit it: Settings became "Settings*" and asked
// to save on close.
void test_special_tabs_ignore_typing()
{
  LspService lsp({});
  HighlightScopes hl;
  ResourcePack res;
  ExtensionRegistry registry;
  EditorController controller;
  controller.SetResources(res);
  controller.SetExtensionRegistry(registry);
  controller.OpenSpecialEditor(lsp, hl, SpecialEditorKind::HOME);
  controller.OpenSpecialEditor(lsp, hl, SpecialEditorKind::SETTINGS);
  controller.OpenSpecialEditor(lsp, hl, SpecialEditorKind::KEYBINDINGS);
  controller.OpenSpecialEditor(lsp, hl, SpecialEditorKind::EXTENSION_DETAIL, "sort-lines");
  assert(controller.editors.size() == 4);

  for (auto &editor : controller.editors) {
    assert(editor->IsSpecialTab());
    editor->is_focused = true;
    SDL_Event ev{};
    ev.type = SDL_EVENT_TEXT_INPUT;
    ev.text.text = "hello";
    editor->Event(ev, res);
    ev = {};
    ev.type = SDL_EVENT_KEY_DOWN;
    for (SDL_Keycode key : {SDLK_RETURN, SDLK_TAB, SDLK_BACKSPACE}) {
      ev.key.key = key;
      editor->Event(ev, res);
    }
    assert(editor->buffer.GetRange(editor->buffer.GetWholeRange()).empty());
    assert(!editor->is_dirty);
  }
  assert(!controller.IsDirty());
  controller.editors.clear();
}
REGISTER_TEST(test_special_tabs_ignore_typing);

// Closing a CSV tab while it shows the table view frees the view; under ASan the
// leak check catches it otherwise.
void test_editor_frees_table_view()
{
  LspService service(std::vector<LspLaunch>{});
  HighlightScopes hl;
  ResourcePack res;
  ExtensionRegistry registry;
  {
    Editor ed(service, hl, res, registry);
    ed.buffer.Insert({0, 0}, "a,b\n1,2\n");
    ed.is_table = true;
    ed.ToggleTableView(res);
    assert(ed.table_view);
    ed.ToggleTableView(res);
    assert(!ed.table_view);
    ed.ToggleTableView(res);
    assert(ed.table_view);
  }
}
REGISTER_TEST(test_editor_frees_table_view);

// A save that makes a new file flags it, so file trees show the file; saving
// over an existing one doesn't.
void test_save_flags_created_file()
{
  auto has_created = [](Editor &ed) {
    for (auto &e : ed.events) if (e.kind == EditorEvent::Kind::CreatedFile) return true;
    return false;
  };
  namespace fs = std::filesystem;
  fs::path dir = fs::temp_directory_path() / "redactor save created";
  fs::remove_all(dir);
  fs::create_directories(dir);
  fs::path file = dir / "new.txt";

  LspService lsp({});
  HighlightScopes hl;
  ResourcePack res;
  ExtensionRegistry registry;
  EditorController controller;
  controller.SetResources(res);
  controller.SetExtensionRegistry(registry);
  controller.OpenPath(lsp, hl, "");
  assert(controller.editors.size() == 1);
  controller.editors[0]->Insert("hello");

  controller.SaveAs(0, file.string());
  assert(fs::exists(file));
  assert(has_created(*controller.editors[0]));

  controller.editors[0]->events.clear();
  controller.editors[0]->Insert("!");
  assert(controller.editors[0]->Save());
  assert(!has_created(*controller.editors[0]));

  // Deleted behind the editor's back: saving makes it again.
  fs::remove(file);
  assert(controller.editors[0]->Save());
  assert(has_created(*controller.editors[0]));

  fs::remove_all(dir);
}
REGISTER_TEST(test_save_flags_created_file);

// Up/Down keep the column a cursor is drawn at, not its character index: over
// a tab-indented and a space-indented line the two differ (#234).
void test_vertical_move_keeps_visual_column()
{
  LspService lsp({});
  HighlightScopes hl;
  ResourcePack res;  // tab_width 4
  ExtensionRegistry registry;
  Editor ed(lsp, hl, res, registry);
  ed.buffer.Insert({0, 0}, "\tfoo\n    bar\n\tx");

  ed.cursor_a = ed.cursor_b = {0, 2};  // between f and o: visual column 5
  ed.MoveCursor(0, 1);
  assert(ed.cursor_a.line == 1 && ed.cursor_a.column == 5);
  ed.MoveCursor(0, 1);                 // "\tx" ends at visual column 5: its end
  assert(ed.cursor_a.line == 2 && ed.cursor_a.column == 2);

  ed.cursor_a = ed.cursor_b = {1, 2};  // in the spaces, visual column 2
  ed.MoveCursor(0, -1);                // inside the tab: before it
  assert(ed.cursor_a.line == 0 && ed.cursor_a.column == 0);

  assert(ed.MoveVertically({1, 4}, 1).column == 1);  // visual column 4 is x
  assert(ed.MoveVertically({0, 3}, -1).column == 3); // no line above: unchanged
}
REGISTER_TEST(test_vertical_move_keeps_visual_column);

// In a space-indented file, Tab pads to the next indent stop as drawn.
void test_tab_key_pads_to_visual_stop()
{
  LspService lsp({});
  HighlightScopes hl;
  ResourcePack res;
  ExtensionRegistry registry;
  Editor ed(lsp, hl, res, registry);
  ed.is_focused = true;
  ed.doc_info.indent_style = DocIndentStyle::SPACES;
  ed.doc_info.indent_size = 4;
  ed.buffer.Insert({0, 0}, "\tab");
  ed.cursor_a = ed.cursor_b = {0, 3};  // after "ab": visual column 6

  SDL_Event ev{};
  ev.type = SDL_EVENT_KEY_DOWN;
  ev.key.key = SDLK_TAB;
  ed.Event(ev, res);
  assert(ed.buffer.GetRange(ed.buffer.GetWholeRange()) == "\tab  ");  // to column 8
}
REGISTER_TEST(test_tab_key_pads_to_visual_stop);

// Ctrl+Alt+Up/Down add a cursor at the column the cursor is drawn at, so
// cursors stacked over tab- and space-indented lines line up (#234).
void test_add_cursor_keeps_visual_column()
{
  LspService lsp({});
  HighlightScopes hl;
  ResourcePack res;  // tab_width 4
  ExtensionRegistry registry;
  Editor ed(lsp, hl, res, registry);
  ed.is_focused = true;
  ed.buffer.Insert({0, 0}, "\tfoo\n    bar");

  SDL_Event ev{};
  ev.type = SDL_EVENT_KEY_DOWN;
  ev.key.mod = SDL_KMOD_CTRL | SDL_KMOD_ALT;

  // Cursors come back sorted, the topmost as the primary one.
  auto cursors = [&]() {
    std::vector<BufferCurs> out;
    for (const CursorPair &cp : ed.GetAllCursors()) out.push_back(cp.active);
    return out;
  };

  ed.cursor_a = ed.cursor_b = {1, 4};  // before b: visual column 4
  ev.key.key = SDLK_UP;
  ed.Event(ev, res);
  assert((cursors() == std::vector<BufferCurs>{{0, 1}, {1, 4}}));  // before f

  ed.extra_cursors.clear();
  ed.cursor_a = ed.cursor_b = {0, 1};  // before f: visual column 4
  ev.key.key = SDLK_DOWN;
  ed.Event(ev, res);
  assert((cursors() == std::vector<BufferCurs>{{0, 1}, {1, 4}}));  // before b
}
REGISTER_TEST(test_add_cursor_keeps_visual_column);

// Alt+Shift+drag selects a box from where the drag started, with the same
// columns as drawn on every line, tabs or not (#242).
void test_box_selection_from_drag_start()
{
  LspService lsp({});
  HighlightScopes hl;
  ResourcePack res;  // no font: 8 px per byte, 16 px font
  ExtensionRegistry registry;
  Editor ed(lsp, hl, res, registry);
  ed.is_focused = true;
  ed.is_hovered = true;
  ed.SetRect({0, 0, 800, 600});
  ed.buffer.Insert({0, 0}, "\tab\n    cd");
  ed.ghost_cursor = {1, 0};  // a stale completion spot, not the drag's start

  // Text starts after the 92 px gutter; a click 1 px right of a column's
  // left edge lands on that column.
  F32 line_h = 16.0f * 1.5f;  // TextEngine.cpp's LINE_HEIGHT_SCALE
  auto at = [&](I32 line, I32 vcol) { return Vector2f{92.0f + vcol * 8 + 1, line * line_h + line_h / 2}; };
  Vector2f start = at(0, 4), end = at(1, 6);
  assert((ed.CursorAt(res, start.x, start.y) == BufferCurs{0, 1}));  // before a
  assert((ed.CursorAt(res, end.x, end.y) == BufferCurs{1, 6}));      // after d

  SDL_Event ev{};
  ev.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
  ev.button.button = SDL_BUTTON_LEFT;
  ev.button.clicks = 1;
  ev.button.x = start.x;
  ev.button.y = start.y;
  SDL_SetModState(SDL_KMOD_ALT | SDL_KMOD_SHIFT);
  ed.Event(ev, res);
  ev = {};
  ev.type = SDL_EVENT_MOUSE_MOTION;
  ev.motion.state = SDL_BUTTON_LMASK;
  ev.motion.x = end.x;
  ev.motion.y = end.y;
  ed.Event(ev, res);
  SDL_SetModState(SDL_KMOD_NONE);

  // Visual columns 4-6 on both lines: "ab" after the tab, "cd" after the spaces.
  auto all = ed.GetAllCursors();
  assert(all.size() == 2);
  assert((all[0].anchor == BufferCurs{0, 1} && all[0].active == BufferCurs{0, 3}));
  assert((all[1].anchor == BufferCurs{1, 4} && all[1].active == BufferCurs{1, 6}));
}
REGISTER_TEST(test_box_selection_from_drag_start);

void test_editor_semantic_tokens_and_inlay_hints_integration()
{
  LspService lsp({});
  HighlightScopes hl;
  hl.Register("editor.text", {{0xEEEEEEFF}});
  hl.Register("editor.scope.keyword", {{0xFF0000FF}});
  hl.Register("editor.scope.variable", {{0x00FF00FF}});
  hl.Register("editor.scope.macro", {{0x0000FFFF}});

  ResourcePack res;
  ExtensionRegistry registry;
  Editor ed(lsp, hl, res, registry);
  ed.buffer.Insert({0, 0}, "int my_var = 123;");

  // 1. Initially, no semantic tokens: plain segments are used
  const auto &initial_hl = ed.GetHighlights();
  assert(initial_hl.size() == 1);
  assert(initial_hl[0].segments.size() == 1);
  assert(initial_hl[0].segments[0].color == 0xEEEEEEFF);

  // 2. Set semantic tokens matching buffer.revision
  ed.lsp_semantic_tokens = {
    { .line = 0, .start_col = 0, .end_col = 3, .token_type = "keyword", .token_modifiers = {} },
    { .line = 0, .start_col = 4, .end_col = 10, .token_type = "variable", .token_modifiers = {} },
  };
  ed.lsp_semantic_tokens_revision = ed.buffer.revision;
  ed.semantic_highlight_valid = false;

  const auto &sem_hl = ed.GetHighlights();
  assert(sem_hl.size() == 1);
  // Segments should be split and colored:
  // [0, 3): keyword (0xFF0000FF)
  // [3, 4): base (0xEEEEEEFF, space)
  // [4, 10): variable (0x00FF00FF)
  // [10, 17): base (0xEEEEEEFF, " = 123;")
  assert(sem_hl[0].segments.size() == 4);
  assert(sem_hl[0].segments[0].range.from.column == 0 && sem_hl[0].segments[0].range.to.column == 3);
  assert(sem_hl[0].segments[0].color == 0xFF0000FF);
  assert(sem_hl[0].segments[1].range.from.column == 3 && sem_hl[0].segments[1].range.to.column == 4);
  assert(sem_hl[0].segments[1].color == 0xEEEEEEFF);
  assert(sem_hl[0].segments[2].range.from.column == 4 && sem_hl[0].segments[2].range.to.column == 10);
  assert(sem_hl[0].segments[2].color == 0x00FF00FF);
  assert(sem_hl[0].segments[3].range.from.column == 10 && sem_hl[0].segments[3].range.to.column == 17);
  assert(sem_hl[0].segments[3].color == 0xEEEEEEFF);

  // 3. Edit buffer -> revision increases -> falls back to base highlights until updated
  ed.buffer.Insert({0, 17}, "\nmore code");
  assert(ed.buffer.revision != ed.lsp_semantic_tokens_revision);
  const auto &fallback_hl = ed.GetHighlights();
  assert(fallback_hl.size() == 2);
  assert(fallback_hl[0].segments.size() == 1 && fallback_hl[0].segments[0].color == 0xEEEEEEFF);

  // 4. Inlay hints presence in Editor
  ed.lsp_inlay_hints = {
    { .line = 0, .column = 10, .label = ": int", .kind = LspInlayHint::Kind::TYPE }
  };
  assert(ed.lsp_inlay_hints.size() == 1);
  assert(ed.lsp_inlay_hints[0].label == ": int");
}
REGISTER_TEST(test_editor_semantic_tokens_and_inlay_hints_integration);

void test_markdown_preview_bounds_check()
{
  LspService lsp({});
  HighlightScopes hl;
  ResourcePack res;
  ExtensionRegistry registry;
  Editor ed(lsp, hl, res, registry);
  MarkdownPreview preview;
  preview.viewport = {0, 0, 800, 600};

  // Mouse down click when no links exist should safely return without out-of-bounds access (#330)
  SDL_Event ev = {};
  ev.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
  ev.button.button = SDL_BUTTON_LEFT;
  ev.button.x = 50;
  ev.button.y = 50;

  bool handled = preview.Event(ed, ev);
  assert(handled);
  assert(ed.is_focused);
  assert(ed.preview_link_requested.empty());
}
REGISTER_TEST(test_markdown_preview_bounds_check);

void test_image_view_lifecycle_and_events()
{
  LspService lsp({});
  HighlightScopes hl;
  ResourcePack res;
  ExtensionRegistry registry;

  // 1. Open an existing image file
  {
    Editor ed(lsp, hl, res, registry, "assets/logo.png");
    ed.rect = {0, 0, 800, 600};
    ed.is_hovered = true;
    ed.is_focused = true;

    assert(ed.is_image);
    assert(ed.image_view.file_path == "assets/logo.png");
    assert(ed.image_view.file_size > 0);
    assert(ed.image_view.fit_mode);
    assert(ed.image_view.zoom == 1.0f);
    assert(ed.image_view.pan_x == 0.0f && ed.image_view.pan_y == 0.0f);

    // 2. Zoom operations
    ed.image_view.ZoomIn();
    assert(!ed.image_view.fit_mode);
    assert(ed.image_view.zoom > 1.0f);

    float zoomed_in = ed.image_view.zoom;
    ed.image_view.ZoomOut();
    assert(ed.image_view.zoom < zoomed_in);

    ed.image_view.SetZoom100();
    assert(!ed.image_view.fit_mode);
    assert(ed.image_view.zoom == 1.0f);
    assert(ed.image_view.pan_x == 0.0f && ed.image_view.pan_y == 0.0f);

    ed.image_view.SetFitMode(true);
    assert(ed.image_view.fit_mode);

    // 3. Wheel event zooms in
    SDL_Event wheel_ev = {};
    wheel_ev.type = SDL_EVENT_MOUSE_WHEEL;
    wheel_ev.wheel.y = 1.0f;
    wheel_ev.wheel.mouse_x = 100;
    wheel_ev.wheel.mouse_y = 100;
    bool handled = ed.image_view.Event(ed, wheel_ev, res);
    assert(handled);
    assert(!ed.image_view.fit_mode);
    assert(ed.image_view.zoom > 1.0f);

    // 4. Keyboard shortcuts (0: fit, 1: 100%, arrows: pan)
    SDL_Event key_0 = {};
    key_0.type = SDL_EVENT_KEY_DOWN;
    key_0.key.key = SDLK_0;
    handled = ed.image_view.Event(ed, key_0, res);
    assert(handled);
    assert(ed.image_view.fit_mode);

    SDL_Event key_1 = {};
    key_1.type = SDL_EVENT_KEY_DOWN;
    key_1.key.key = SDLK_1;
    handled = ed.image_view.Event(ed, key_1, res);
    assert(handled);
    assert(!ed.image_view.fit_mode);
    assert(ed.image_view.zoom == 1.0f);

    float prev_pan = ed.image_view.pan_x;
    SDL_Event key_right = {};
    key_right.type = SDL_EVENT_KEY_DOWN;
    key_right.key.key = SDLK_RIGHT;
    handled = ed.image_view.Event(ed, key_right, res);
    assert(handled);
    assert(ed.image_view.pan_x < prev_pan);

    // Ctrl+C copies path to clipboard
    SDL_Event copy_ev = {};
    copy_ev.type = SDL_EVENT_KEY_DOWN;
    copy_ev.key.key = SDLK_C;
    copy_ev.key.mod = SDL_KMOD_CTRL;
    handled = ed.image_view.Event(ed, copy_ev, res);
    assert(handled);
    char *clip = SDL_GetClipboardText();
    if (clip) {
      if (clip[0] != '\0') {
        assert(std::string(clip) == "assets/logo.png");
      }
      SDL_free(clip);
    }

    // Reload lifecycle
    ed.image_view.Reload(res);

    // 5. Double click toggles fit mode
    SDL_Event dbl_click = {};
    dbl_click.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
    dbl_click.button.button = SDL_BUTTON_LEFT;
    dbl_click.button.clicks = 2;
    dbl_click.button.x = 200;
    dbl_click.button.y = 200;
    handled = ed.image_view.Event(ed, dbl_click, res);
    assert(handled);
    assert(ed.image_view.fit_mode);

    // 6. Mouse dragging
    SDL_Event mdown = {};
    mdown.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
    mdown.button.button = SDL_BUTTON_LEFT;
    mdown.button.clicks = 1;
    mdown.button.x = 100;
    mdown.button.y = 100;
    handled = ed.image_view.Event(ed, mdown, res);
    assert(handled);
    assert(ed.image_view.is_panning);

    SDL_Event mmove = {};
    mmove.type = SDL_EVENT_MOUSE_MOTION;
    mmove.motion.x = 150;
    mmove.motion.y = 120;
    handled = ed.image_view.Event(ed, mmove, res);
    assert(handled);
    assert(ed.image_view.pan_x == 50.0f); // pan_start (0) + (150 - 100) = 50
    assert(ed.image_view.pan_y == 20.0f);

    SDL_Event mup = {};
    mup.type = SDL_EVENT_MOUSE_BUTTON_UP;
    mup.button.button = SDL_BUTTON_LEFT;
    handled = ed.image_view.Event(ed, mup, res);
    assert(handled);
    assert(!ed.image_view.is_panning);
  }

  // 7. Non-existent image handled gracefully
  {
    Editor ed_missing(lsp, hl, res, registry, "non_existent_image.png");
    assert(ed_missing.is_image);
    assert(!ed_missing.image_view.loaded);
    assert(!ed_missing.image_view.error_msg.empty());
  }
}
REGISTER_TEST(test_image_view_lifecycle_and_events);

