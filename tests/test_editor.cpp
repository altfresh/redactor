#include "test_common.hpp"
#include "TextEngine/Buffer.hpp"
#include "TextEngine/TxtActionLog.hpp"
#include "TextEngine/DocDetect.hpp"
#include "UI/TextInput.hpp"
#include "Basics/FS.hpp"
#include "Basics/Clipboard.hpp"
#include "Redactor/EditorController.hpp"
#include "Ext/ExtensionRegistry.hpp"
#include "Ext/HighlightScopes.hpp"
#include "Gfx/ResourcePack.hpp"
#include "Services/LspService.hpp"
#include <filesystem>
#include <fstream>
#include <iterator>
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
    ed.SetCanShowTable(true);
    ed.ToggleTableView(res);
    assert(ed.IsTableShown());
    ed.ToggleTableView(res);
    assert(!ed.IsTableShown());
    ed.ToggleTableView(res);
    assert(ed.IsTableShown());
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
  ed.ghost.cursor = {1, 0};  // a stale completion spot, not the drag's start

  // Text starts after the 92 px gutter; a click 1 px right of a column's
  // left edge lands on that column.
  F32 line_h = 16.0f * 1.5f;  // TextEngine.cpp's LINE_HEIGHT_SCALE
  F32 top = ed.TextRect().y;  // below the breadcrumb bar
  auto at = [&](I32 line, I32 vcol) { return Vector2f{92.0f + vcol * 8 + 1, top + line * line_h + line_h / 2}; };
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

// A scope's weight/shape (bold/italic) flows through to the painted segment's
// style byte — the second axis the renderer turns into a bold/italic face. Checks
// the semantic-token path end to end, and that base runs stay the regular style.
void test_editor_segment_weight_and_shape()
{
  LspService lsp({});
  HighlightScopes hl;
  hl.Register("editor.text", {{0xEEEEEEFF}});
  hl.Register("editor.scope.keyword", {{0xFF0000FF}});
  hl.Register("editor.scope.comment", {{0x888888FF}});
  hl.SetStyle("editor.scope.keyword", /*bold*/ true, /*italic*/ false);
  hl.SetStyle("editor.scope.comment", /*bold*/ false, /*italic*/ true);

  ResourcePack res;
  ExtensionRegistry registry;
  Editor ed(lsp, hl, res, registry);
  ed.buffer.Insert({0, 0}, "int x; // note");  // "int"=[0,3), "// note"=[7,14)

  ed.lsp_semantic_tokens = {
    { .line = 0, .start_col = 0,  .end_col = 3,  .token_type = "keyword", .token_modifiers = {} },
    { .line = 0, .start_col = 7,  .end_col = 14, .token_type = "comment", .token_modifiers = {} },
  };
  ed.lsp_semantic_tokens_revision = ed.buffer.revision;
  ed.semantic_highlight_valid = false;

  const auto &lines = ed.GetHighlights();
  assert(lines.size() == 1);
  bool saw_bold = false, saw_italic = false;
  for (const TextSeg &s : lines[0].segments) {
    if (s.range.from.column == 0 && s.range.to.column == 3) {
      assert(s.style == kSegStyleBold);  // keyword -> bold, not italic
      saw_bold = true;
    } else if (s.range.from.column == 7) {
      assert(s.style == kSegStyleItalic);  // comment -> italic, not bold
      saw_italic = true;
    } else {
      assert(s.style == 0);  // base text stays the regular face
    }
  }
  assert(saw_bold && saw_italic);
}
REGISTER_TEST(test_editor_segment_weight_and_shape);

// Canonical buffer representation of a string (so a test's baseline matches what
// the editor's buffer would hold for the same bytes — trailing newline and all).
static std::string _Canon(const std::string &s)
{
  Buffer b;
  b.Insert({0, 0}, s);
  return b.GetRange(b.GetWholeRange());
}

// A fresh editor whose buffer holds `current` and whose git baseline is `baseline`.
static void _SetupGitRevert(Editor &ed, const std::string &baseline, const std::string &current)
{
  ed.buffer = Buffer();
  ed.buffer.Insert({0, 0}, current);
  ed.git_baseline_text = RefCnt<const std::string>::Make(_Canon(baseline));
  ed.has_git_baseline = true;
}

static std::string _BufText(Editor &ed) { return ed.buffer.GetRange(ed.buffer.GetWholeRange()); }

// Revert-hunk restores one uncommitted change back to the git baseline, leaving
// the rest of the file alone — across modify / add / delete, at the edges, and
// with several hunks present.
void test_editor_revert_git_hunk()
{
  LspService lsp({});
  HighlightScopes hl;
  ResourcePack res;
  ExtensionRegistry registry;

  const std::string base = "line1\nline2\nline3\n";

  {  // modify: line 2 changed -> reverts to baseline
    Editor ed(lsp, hl, res, registry);
    _SetupGitRevert(ed, base, "line1\nCHANGED\nline3\n");
    ed.cursor_a = ed.cursor_b = {1, 0};
    assert(ed.RevertGitHunkAtCursor());
    assert(_BufText(ed) == _Canon(base));
  }
  {  // add: an inserted line -> reverting removes it
    Editor ed(lsp, hl, res, registry);
    _SetupGitRevert(ed, base, "line1\nline2\nNEW\nline3\n");
    ed.cursor_a = ed.cursor_b = {2, 0};  // on the inserted "NEW"
    assert(ed.RevertGitHunkAtCursor());
    assert(_BufText(ed) == _Canon(base));
  }
  {  // delete: a removed line -> reverting brings it back
    Editor ed(lsp, hl, res, registry);
    _SetupGitRevert(ed, base, "line1\nline3\n");  // line2 gone
    ed.cursor_a = ed.cursor_b = {1, 0};  // now "line3", adjacent to the gap
    assert(ed.RevertGitHunkAtCursor());
    assert(_BufText(ed) == _Canon(base));
  }
  {  // add at the very start
    Editor ed(lsp, hl, res, registry);
    _SetupGitRevert(ed, base, "NEW\nline1\nline2\nline3\n");
    ed.cursor_a = ed.cursor_b = {0, 0};
    assert(ed.RevertGitHunkAtCursor());
    assert(_BufText(ed) == _Canon(base));
  }
  {  // delete at the end
    Editor ed(lsp, hl, res, registry);
    _SetupGitRevert(ed, base, "line1\nline2\n");  // line3 gone
    ed.cursor_a = ed.cursor_b = {1, 0};
    assert(ed.RevertGitHunkAtCursor());
    assert(_BufText(ed) == _Canon(base));
  }
  {  // two hunks: reverting one leaves the other
    Editor ed(lsp, hl, res, registry);
    const std::string b2 = "a\nb\nc\nd\n";
    _SetupGitRevert(ed, b2, "a\nX\nc\nY\n");  // b->X, d->Y
    ed.cursor_a = ed.cursor_b = {1, 0};        // on X (first hunk)
    assert(ed.RevertGitHunkAtCursor());
    assert(_BufText(ed) == _Canon("a\nb\nc\nY\n"));  // only first hunk reverted
    // Undo puts the whole file back to its edited state (revert is one edit).
    ed.Undo();
    assert(_BufText(ed) == _Canon("a\nX\nc\nY\n"));
  }
  {  // cursor not on any change -> no-op, returns false
    Editor ed(lsp, hl, res, registry);
    _SetupGitRevert(ed, base, "line1\nCHANGED\nline3\n");
    ed.cursor_a = ed.cursor_b = {0, 0};  // on the unchanged "line1"
    assert(!ed.RevertGitHunkAtCursor());
    assert(_BufText(ed) == _Canon("line1\nCHANGED\nline3\n"));
  }
  {  // navigation wraps across the uncommitted hunks
    Editor ed(lsp, hl, res, registry);
    const std::string b2 = "a\nb\nc\nd\ne\n";
    _SetupGitRevert(ed, b2, "a\nX\nc\nY\ne\n");  // hunks at lines 1 and 3
    ed.cursor_a = ed.cursor_b = {0, 0};
    assert(ed.JumpToGitHunk(true) && ed.cursor_a.line == 1);
    assert(ed.JumpToGitHunk(true) && ed.cursor_a.line == 3);
    assert(ed.JumpToGitHunk(true) && ed.cursor_a.line == 1);  // wrapped
    assert(ed.JumpToGitHunk(false) && ed.cursor_a.line == 3); // wrapped back
  }
}
REGISTER_TEST(test_editor_revert_git_hunk);

// Clicking the change strip (just left of the text) on a changed line reverts
// that hunk; clicking the gutter on an unchanged line does not.
void test_editor_revert_git_hunk_gutter_click()
{
  LspService lsp({});
  HighlightScopes hl;
  ResourcePack res;  // no font: 8 px/byte, 16 px font
  ExtensionRegistry registry;
  Editor ed(lsp, hl, res, registry);
  ed.is_focused = true;
  ed.is_hovered = true;
  ed.SetRect({0, 0, 800, 600});

  const std::string base = "line1\nline2\nline3\n";
  _SetupGitRevert(ed, base, "line1\nCHANGED\nline3\n");
  ed.UpdateGutterDiff();
  assert(ed.gutter_diffs.size() >= 2 && ed.gutter_diffs[1] == GutterDiffKind::MODIFIED);

  // The 92 px gutter puts the change strip at roughly x 78..92; click it on line 1.
  const F32 line_h = 16.0f * 1.5f;  // LINE_HEIGHT_SCALE, no-font path
  const F32 top = ed.TextRect().y;
  const F32 click_x = 85.0f;
  const F32 click_y = top + 1 * line_h + line_h / 2;

  I32 hit_line = -1;
  assert(ed.HitTestGitStrip(res, click_x, click_y, &hit_line) && hit_line == 1);
  // A click on an unchanged line's gutter is not a strip hit (stays a breakpoint).
  assert(!ed.HitTestGitStrip(res, click_x, top + 0 * line_h + line_h / 2, nullptr));

  SDL_Event ev{};
  ev.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
  ev.button.button = SDL_BUTTON_LEFT;
  ev.button.clicks = 1;
  ev.button.x = click_x;
  ev.button.y = click_y;
  ed.Event(ev, res);

  assert(_BufText(ed) == _Canon(base));           // the hunk was reverted
  assert(ed.breakpoints.empty());                  // and no breakpoint was toggled
}
REGISTER_TEST(test_editor_revert_git_hunk_gutter_click);

// Go to Next/Previous Problem: the cursor steps through this file's diagnostics
// in order, wraps at the ends, and can be filtered to errors only.
void test_editor_jump_to_diagnostic()
{
  LspService lsp({});
  HighlightScopes hl;
  ResourcePack res;
  ExtensionRegistry registry;
  Editor ed(lsp, hl, res, registry);
  ed.SetRect({0, 0, 800, 600});
  ed.buffer.Insert({0, 0}, "l0\nl1\nl2\nl3\nl4\nl5\n");

  // Empty: nothing to jump to.
  assert(!ed.HasDiagnostics());
  assert(!ed.JumpToDiagnostic(true));

  auto diag = [](UZ line, UZ col, int sev) {
    LspDiagnostic d; d.line_start = line; d.col_start = col; d.severity = sev; return d;
  };
  // Out of document order on purpose; severities: 2=warning, 1=error.
  ed.SetPluginDiagnostics({
    diag(5, 0, 2),  // warning
    diag(1, 2, 1),  // error
    diag(3, 0, 2),  // warning
  });

  assert(ed.HasDiagnostics());
  assert(ed.HasDiagnostics(1));  // there is an error

  // Forward from the top walks 1 -> 3 -> 5 -> wrap to 1.
  ed.cursor_a = ed.cursor_b = {0, 0};
  assert(ed.JumpToDiagnostic(true) && ed.cursor_a.line == 1 && ed.cursor_a.column == 2);
  assert(ed.JumpToDiagnostic(true) && ed.cursor_a.line == 3);
  assert(ed.JumpToDiagnostic(true) && ed.cursor_a.line == 5);
  assert(ed.JumpToDiagnostic(true) && ed.cursor_a.line == 1);  // wrapped

  // Backward from line 1 wraps to the last one (line 5).
  assert(ed.JumpToDiagnostic(false) && ed.cursor_a.line == 5);
  assert(ed.JumpToDiagnostic(false) && ed.cursor_a.line == 3);

  // Errors only (min_severity 1): just line 1, both directions wrap to it.
  ed.cursor_a = ed.cursor_b = {0, 0};
  assert(ed.JumpToDiagnostic(true, 1) && ed.cursor_a.line == 1);
  assert(ed.JumpToDiagnostic(true, 1) && ed.cursor_a.line == 1);   // only one, wraps to itself
  assert(ed.JumpToDiagnostic(false, 1) && ed.cursor_a.line == 1);

  // A stale diagnostic past EOF is clamped into the buffer, not a crash.
  ed.SetPluginDiagnostics({ diag(999, 999, 1) });
  ed.cursor_a = ed.cursor_b = {0, 0};
  assert(ed.JumpToDiagnostic(true));
  assert(ed.cursor_a.line == (I32)ed.buffer.lines.size() - 1);
  assert(ed.cursor_a.column <= (I32)ed.buffer.lines[ed.cursor_a.line].data.size());
}
REGISTER_TEST(test_editor_jump_to_diagnostic);

// The quick-fix lightbulb: it shows only when a non-empty preview was fetched
// for the current line, a click in its gutter column opens the menu, and a
// click elsewhere does not.
void test_editor_code_action_lightbulb()
{
  LspService lsp({});
  HighlightScopes hl;
  ResourcePack res;  // no font: 8 px/byte, 16 px font
  ExtensionRegistry registry;
  Editor ed(lsp, hl, res, registry);
  ed.is_focused = true;
  ed.is_hovered = true;
  ed.SetRect({0, 0, 800, 600});
  ed.buffer.Insert({0, 0}, "l0\nl1\nl2\nl3\n");

  LspCodeAction fix; fix.title = "Fix it";

  // No preview -> no bulb.
  assert(!ed.HasCodeActionLightbulb());

  // A preview fetched for the cursor's line -> bulb; a different line -> none.
  ed.cursor_a = ed.cursor_b = {2, 0};
  ed.lsp_code_action_preview = std::vector<LspCodeAction>{fix};
  ed.code_action_preview_line = 2;
  assert(ed.HasCodeActionLightbulb());
  ed.code_action_preview_line = 1;                 // preview was for another line
  assert(!ed.HasCodeActionLightbulb());
  ed.code_action_preview_line = 2;
  ed.lsp_code_action_preview = std::vector<LspCodeAction>{};  // empty preview
  assert(!ed.HasCodeActionLightbulb());
  ed.lsp_code_action_preview = std::vector<LspCodeAction>{fix};
  assert(ed.HasCodeActionLightbulb());

  // The bulb is in the breakpoint column (x [0,14)) of the cursor line (2).
  const F32 line_h = 16.0f * 1.5f;
  const F32 top = ed.TextRect().y;
  F32 bulb_y = top + 2 * line_h + line_h / 2;
  assert(ed.HitTestLightbulb(res, 6.0f, bulb_y));          // on the bulb
  assert(!ed.HitTestLightbulb(res, 40.0f, bulb_y));        // right of the column
  assert(!ed.HitTestLightbulb(res, 6.0f, top + line_h / 2)); // a different line

  // Clicking the bulb hands the preview to the code-action menu channel.
  assert(!ed.lsp_code_actions.has_value());
  SDL_Event ev{};
  ev.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
  ev.button.button = SDL_BUTTON_LEFT;
  ev.button.clicks = 1;
  ev.button.x = 6.0f;
  ev.button.y = bulb_y;
  ed.Event(ev, res);
  assert(ed.lsp_code_actions.has_value() && ed.lsp_code_actions->size() == 1);
  assert(ed.breakpoints.empty());  // not a breakpoint toggle

  // OpenCodeActionsFromPreview is a no-op without a live bulb.
  ed.lsp_code_actions = std::nullopt;
  ed.ClearCodeActionPreview();
  assert(!ed.OpenCodeActionsFromPreview());
  assert(!ed.lsp_code_actions.has_value());
}
REGISTER_TEST(test_editor_code_action_lightbulb);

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

    assert(ed.IsImage());
    assert(ed.Image()->file_path == "assets/logo.png");
    assert(ed.Image()->file_size > 0);
    assert(ed.Image()->fit_mode);
    assert(ed.Image()->zoom == 1.0f);
    assert(ed.Image()->pan_x == 0.0f && ed.Image()->pan_y == 0.0f);

    // 2. Zoom operations
    ed.Image()->ZoomIn();
    assert(!ed.Image()->fit_mode);
    assert(ed.Image()->zoom > 1.0f);

    float zoomed_in = ed.Image()->zoom;
    ed.Image()->ZoomOut();
    assert(ed.Image()->zoom < zoomed_in);

    ed.Image()->SetZoom100();
    assert(!ed.Image()->fit_mode);
    assert(ed.Image()->zoom == 1.0f);
    assert(ed.Image()->pan_x == 0.0f && ed.Image()->pan_y == 0.0f);

    ed.Image()->SetFitMode(true);
    assert(ed.Image()->fit_mode);

    // 3. Wheel event zooms in
    SDL_Event wheel_ev = {};
    wheel_ev.type = SDL_EVENT_MOUSE_WHEEL;
    wheel_ev.wheel.y = 1.0f;
    wheel_ev.wheel.mouse_x = 100;
    wheel_ev.wheel.mouse_y = 100;
    bool handled = ed.Image()->Event(ed, wheel_ev, res);
    assert(handled);
    assert(!ed.Image()->fit_mode);
    assert(ed.Image()->zoom > 1.0f);

    // 4. Keyboard shortcuts (0: fit, 1: 100%, arrows: pan)
    SDL_Event key_0 = {};
    key_0.type = SDL_EVENT_KEY_DOWN;
    key_0.key.key = SDLK_0;
    handled = ed.Image()->Event(ed, key_0, res);
    assert(handled);
    assert(ed.Image()->fit_mode);

    SDL_Event key_1 = {};
    key_1.type = SDL_EVENT_KEY_DOWN;
    key_1.key.key = SDLK_1;
    handled = ed.Image()->Event(ed, key_1, res);
    assert(handled);
    assert(!ed.Image()->fit_mode);
    assert(ed.Image()->zoom == 1.0f);

    float prev_pan = ed.Image()->pan_x;
    SDL_Event key_right = {};
    key_right.type = SDL_EVENT_KEY_DOWN;
    key_right.key.key = SDLK_RIGHT;
    handled = ed.Image()->Event(ed, key_right, res);
    assert(handled);
    assert(ed.Image()->pan_x < prev_pan);

    // Ctrl+C copies path to clipboard
    SDL_Event copy_ev = {};
    copy_ev.type = SDL_EVENT_KEY_DOWN;
    copy_ev.key.key = SDLK_C;
    copy_ev.key.mod = SDL_KMOD_CTRL;
    handled = ed.Image()->Event(ed, copy_ev, res);
    assert(handled);
    char *clip = SDL_GetClipboardText();
    if (clip) {
      if (clip[0] != '\0') {
        assert(std::string(clip) == "assets/logo.png");
      }
      SDL_free(clip);
    }

    // Reload lifecycle
    ed.Image()->Reload(res);

    // 5. Double click toggles fit mode
    SDL_Event dbl_click = {};
    dbl_click.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
    dbl_click.button.button = SDL_BUTTON_LEFT;
    dbl_click.button.clicks = 2;
    dbl_click.button.x = 200;
    dbl_click.button.y = 200;
    handled = ed.Image()->Event(ed, dbl_click, res);
    assert(handled);
    assert(ed.Image()->fit_mode);

    // 6. Mouse dragging
    SDL_Event mdown = {};
    mdown.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
    mdown.button.button = SDL_BUTTON_LEFT;
    mdown.button.clicks = 1;
    mdown.button.x = 100;
    mdown.button.y = 100;
    handled = ed.Image()->Event(ed, mdown, res);
    assert(handled);
    assert(ed.Image()->is_panning);

    SDL_Event mmove = {};
    mmove.type = SDL_EVENT_MOUSE_MOTION;
    mmove.motion.x = 150;
    mmove.motion.y = 120;
    handled = ed.Image()->Event(ed, mmove, res);
    assert(handled);
    assert(ed.Image()->pan_x == 50.0f); // pan_start (0) + (150 - 100) = 50
    assert(ed.Image()->pan_y == 20.0f);

    SDL_Event mup = {};
    mup.type = SDL_EVENT_MOUSE_BUTTON_UP;
    mup.button.button = SDL_BUTTON_LEFT;
    handled = ed.Image()->Event(ed, mup, res);
    assert(handled);
    assert(!ed.Image()->is_panning);
  }

  // 7. Non-existent image handled gracefully
  {
    Editor ed_missing(lsp, hl, res, registry, "non_existent_image.png");
    assert(ed_missing.IsImage());
    assert(!ed_missing.Image()->loaded);
    assert(!ed_missing.Image()->error_msg.empty());
  }
}
REGISTER_TEST(test_image_view_lifecycle_and_events);

// A file with an image extension whose bytes don't decode still opens as an
// image: the view stays, with no texture and the decode error to show.
void test_image_view_undecodable_file_shows_error()
{
  LspService lsp({});
  HighlightScopes hl;
  ResourcePack res;  // no renderer: nothing decodes, so every file fails here
  ExtensionRegistry registry;

  std::filesystem::path dir = std::filesystem::temp_directory_path() / "redactor_image_view_test";
  std::filesystem::create_directories(dir);
  std::filesystem::path bad = dir / "not_really.png";
  {
    std::ofstream out(bad, std::ios::binary);
    out << "this is not a png";
  }

  {
    Editor ed(lsp, hl, res, registry, bad.string());
    assert(ed.IsImage());
    assert(ed.Image() != nullptr);
    assert(!ed.Image()->loaded);
    assert(ed.Image()->error_msg == "Could not decode image file");
    assert(!ed.is_dirty);
    assert(!ed.TracksDisk());
  }

  std::filesystem::remove_all(dir);
}
REGISTER_TEST(test_image_view_undecodable_file_shows_error);


void test_typing_fires_document_change()
{
  LspService lsp({});
  HighlightScopes hl;
  ResourcePack res;
  ExtensionRegistry registry;
  Editor ed(lsp, hl, res, registry);
  ed.file_target.is_file = true;
  ed.file_target.filename = "scratch.txt";

  int changes = 0;
  ed.on_document_changed = [&changes](const std::string &path) {
    assert(path == "scratch.txt");
    changes++;
  };

  ed.Insert("a");
  assert(changes == 1);
  ed.Insert("bc");
  assert(changes == 2);
}
REGISTER_TEST(test_typing_fires_document_change);

// Keys and text go through Event() as the window sends them.
static void EditorKey(Editor &ed, ResourcePack &res, SDL_Keycode key, SDL_Keymod mod = SDL_KMOD_NONE)
{
  SDL_Event ev{};
  ev.type = SDL_EVENT_KEY_DOWN;
  ev.key.key = key;
  ev.key.mod = mod;
  ed.Event(ev, res);
}

static void EditorType(Editor &ed, ResourcePack &res, const char *text)
{
  SDL_Event ev{};
  ev.type = SDL_EVENT_TEXT_INPUT;
  ev.text.text = text;
  ed.Event(ev, res);
}

static std::string EditorText(Editor &ed)
{
  return ed.buffer.GetRange(ed.buffer.GetWholeRange());
}

// Replaces the whole text and puts the cursor at the start, as a fresh tab has it.
static void ResetText(Editor &ed, const char *text)
{
  ed.buffer.Remove(ed.buffer.GetWholeRange());
  ed.buffer.Insert({0, 0}, text);
  ed.cursor_a = ed.cursor_b = {0, 0};
  ed.extra_cursors.clear();
}

static std::string ReadWholeFile(const std::filesystem::path &path)
{
  std::ifstream in(path, std::ios::binary);
  return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

static std::string ClipboardText()
{
  char *text = SDL_GetClipboardText();
  std::string out = text ? text : "";
  SDL_free(text);
  return out;
}

// Copy and paste tests need a working clipboard; some hosts have none.
static bool ClipboardWorks()
{
  if (!Clipboard::SetText("probe")) return false;
  if (ClipboardText() == "probe") return true;
  printf("  (skipping: the clipboard does not hold text here)\n");
  return false;
}

// Ctrl+D selects the word under the cursor, then each press adds the next
// occurrence as a cursor; typing replaces every selection at once.
void test_ctrl_d_adds_next_occurrence()
{
  LspService lsp({});
  HighlightScopes hl;
  ResourcePack res;
  ExtensionRegistry registry;
  Editor ed(lsp, hl, res, registry);
  ed.is_focused = true;
  ed.buffer.Insert({0, 0}, "foo bar foo baz foo");

  EditorKey(ed, res, SDLK_D, SDL_KMOD_CTRL);
  assert((ed.cursor_b == BufferCurs{0, 0} && ed.cursor_a == BufferCurs{0, 3}));
  assert(ed.extra_cursors.empty());
  EditorKey(ed, res, SDLK_D, SDL_KMOD_CTRL);
  EditorKey(ed, res, SDLK_D, SDL_KMOD_CTRL);
  assert(ed.extra_cursors.size() == 2);
  assert((ed.extra_cursors[0].anchor == BufferCurs{0, 8} && ed.extra_cursors[0].active == BufferCurs{0, 11}));
  assert((ed.extra_cursors[1].anchor == BufferCurs{0, 16} && ed.extra_cursors[1].active == BufferCurs{0, 19}));

  // A fourth press has no occurrence left: nothing is added.
  EditorKey(ed, res, SDLK_D, SDL_KMOD_CTRL);
  assert(ed.extra_cursors.size() == 2);

  EditorType(ed, res, "X");
  assert(EditorText(ed) == "X bar X baz X");
}
REGISTER_TEST(test_ctrl_d_adds_next_occurrence);

// Ctrl+Shift+L puts a cursor on every occurrence of the selected word, the
// selection itself included as the primary cursor.
void test_ctrl_shift_l_selects_all_occurrences()
{
  LspService lsp({});
  HighlightScopes hl;
  ResourcePack res;
  ExtensionRegistry registry;
  Editor ed(lsp, hl, res, registry);
  ed.is_focused = true;
  ed.buffer.Insert({0, 0}, "foo bar foo\nfoo");

  EditorKey(ed, res, SDLK_L, SDL_KMOD_CTRL | SDL_KMOD_SHIFT);
  assert(ed.extra_cursors.size() == 2);
  assert((ed.cursor_b == BufferCurs{0, 0} && ed.cursor_a == BufferCurs{0, 3}));
  assert((ed.GetAllCursors()[1].active == BufferCurs{0, 11}));
  assert((ed.GetAllCursors()[2].active == BufferCurs{1, 3}));

  EditorType(ed, res, "y");
  assert(EditorText(ed) == "y bar y\ny");
}
REGISTER_TEST(test_ctrl_shift_l_selects_all_occurrences);

// Ctrl+L grows the selection a line at a time; the last line ends at its end.
void test_ctrl_l_extends_line_selection()
{
  LspService lsp({});
  HighlightScopes hl;
  ResourcePack res;
  ExtensionRegistry registry;
  Editor ed(lsp, hl, res, registry);
  ed.is_focused = true;
  ed.buffer.Insert({0, 0}, "one\ntwo\nthree");

  ed.cursor_a = ed.cursor_b = {0, 1};
  EditorKey(ed, res, SDLK_L, SDL_KMOD_CTRL);
  assert((ed.cursor_b == BufferCurs{0, 0} && ed.cursor_a == BufferCurs{1, 0}));
  EditorKey(ed, res, SDLK_L, SDL_KMOD_CTRL);
  assert((ed.cursor_b == BufferCurs{0, 0} && ed.cursor_a == BufferCurs{2, 0}));
  EditorKey(ed, res, SDLK_L, SDL_KMOD_CTRL);
  assert((ed.cursor_b == BufferCurs{0, 0} && ed.cursor_a == BufferCurs{2, 5}));

  EditorKey(ed, res, SDLK_BACKSPACE);
  assert(EditorText(ed).empty());
}
REGISTER_TEST(test_ctrl_l_extends_line_selection);

// Ctrl+Left/Right skip words at every cursor when several are placed.
void test_ctrl_word_moves_all_cursors()
{
  LspService lsp({});
  HighlightScopes hl;
  ResourcePack res;
  ExtensionRegistry registry;
  Editor ed(lsp, hl, res, registry);
  ed.is_focused = true;
  ed.buffer.Insert({0, 0}, "ab cd\nef gh");

  ed.cursor_a = ed.cursor_b = {0, 5};
  ed.extra_cursors = {{{1, 5}, {1, 5}}};
  EditorKey(ed, res, SDLK_LEFT, SDL_KMOD_CTRL);
  assert((ed.GetAllCursors()[0].active == BufferCurs{0, 3}));
  assert((ed.GetAllCursors()[1].active == BufferCurs{1, 3}));

  EditorKey(ed, res, SDLK_RIGHT, SDL_KMOD_CTRL);
  assert((ed.GetAllCursors()[0].active == BufferCurs{0, 5}));
  assert((ed.GetAllCursors()[1].active == BufferCurs{1, 5}));
  assert(ed.extra_cursors.size() == 1);
}
REGISTER_TEST(test_ctrl_word_moves_all_cursors);

// Ctrl+Up/Down jump between blank lines (paragraphs), stopping at the first
// and last line.
void test_ctrl_up_down_jump_paragraphs()
{
  LspService lsp({});
  HighlightScopes hl;
  ResourcePack res;
  ExtensionRegistry registry;
  Editor ed(lsp, hl, res, registry);
  ed.is_focused = true;
  ed.buffer.Insert({0, 0}, "a\nb\n\nc\nd\n\ne");

  EditorKey(ed, res, SDLK_DOWN, SDL_KMOD_CTRL);
  assert((ed.cursor_a == BufferCurs{2, 0} && ed.cursor_b == BufferCurs{2, 0}));
  EditorKey(ed, res, SDLK_DOWN, SDL_KMOD_CTRL);
  assert((ed.cursor_a == BufferCurs{5, 0}));
  EditorKey(ed, res, SDLK_UP, SDL_KMOD_CTRL);
  assert((ed.cursor_a == BufferCurs{2, 0}));
  EditorKey(ed, res, SDLK_UP, SDL_KMOD_CTRL);
  assert((ed.cursor_a == BufferCurs{0, 0}));
}
REGISTER_TEST(test_ctrl_up_down_jump_paragraphs);

// Home goes to the first non-blank character, then to column 0; with several
// cursors every one of them does it. End goes to the end of each line.
void test_home_end_with_cursors()
{
  LspService lsp({});
  HighlightScopes hl;
  ResourcePack res;
  ExtensionRegistry registry;
  Editor ed(lsp, hl, res, registry);
  ed.is_focused = true;
  ed.buffer.Insert({0, 0}, "  ab\n  cd");

  ed.cursor_a = ed.cursor_b = {0, 4};
  EditorKey(ed, res, SDLK_HOME);
  assert((ed.cursor_a == BufferCurs{0, 2}));
  EditorKey(ed, res, SDLK_HOME);
  assert((ed.cursor_a == BufferCurs{0, 0}));
  EditorKey(ed, res, SDLK_HOME);
  assert((ed.cursor_a == BufferCurs{0, 2}));

  // Each cursor goes to its own first non-blank: (0,0) is already there, so
  // the second press sends it to column 0 and the other one to column 2.
  ed.extra_cursors = {{{1, 4}, {1, 4}}};
  EditorKey(ed, res, SDLK_HOME);
  assert((ed.GetAllCursors()[0].active == BufferCurs{0, 0}));
  assert((ed.GetAllCursors()[1].active == BufferCurs{1, 2}));
  assert(ed.extra_cursors.size() == 1);

  EditorKey(ed, res, SDLK_END);
  assert((ed.GetAllCursors()[0].active == BufferCurs{0, 4}));
  assert((ed.GetAllCursors()[1].active == BufferCurs{1, 4}));
}
REGISTER_TEST(test_home_end_with_cursors);

// Backspace and typing act at every cursor; the cursors come back in order.
void test_backspace_at_every_cursor()
{
  LspService lsp({});
  HighlightScopes hl;
  ResourcePack res;
  ExtensionRegistry registry;
  Editor ed(lsp, hl, res, registry);
  ed.is_focused = true;
  ed.buffer.Insert({0, 0}, "abc\nabc\nabc");

  ed.cursor_a = ed.cursor_b = {0, 1};
  ed.extra_cursors = {{{1, 1}, {1, 1}}, {{2, 1}, {2, 1}}};
  EditorKey(ed, res, SDLK_BACKSPACE);
  assert(EditorText(ed) == "bc\nbc\nbc");
  assert((ed.GetAllCursors()[0].active == BufferCurs{0, 0}));
  assert((ed.GetAllCursors()[2].active == BufferCurs{2, 0}));
  assert(ed.extra_cursors.size() == 2);
}
REGISTER_TEST(test_backspace_at_every_cursor);

// Delete removes the character after the cursor, or the selection.
void test_delete_key_removes_forward()
{
  LspService lsp({});
  HighlightScopes hl;
  ResourcePack res;
  ExtensionRegistry registry;
  Editor ed(lsp, hl, res, registry);
  ed.is_focused = true;
  ed.buffer.Insert({0, 0}, "abcd");

  ed.cursor_a = ed.cursor_b = {0, 1};
  EditorKey(ed, res, SDLK_DELETE);
  assert(EditorText(ed) == "acd");
  assert((ed.cursor_a == BufferCurs{0, 1}));

  ed.cursor_b = {0, 0};
  ed.cursor_a = {0, 2};
  EditorKey(ed, res, SDLK_DELETE);
  assert(EditorText(ed) == "d");
}
REGISTER_TEST(test_delete_key_removes_forward);

// Backspace between an empty pair removes both characters; between other
// characters it removes one.
void test_backspace_removes_empty_pair()
{
  LspService lsp({});
  HighlightScopes hl;
  ResourcePack res;
  ExtensionRegistry registry;
  Editor ed(lsp, hl, res, registry);
  ed.is_focused = true;

  ResetText(ed, "f()");
  ed.cursor_a = ed.cursor_b = {0, 2};
  EditorKey(ed, res, SDLK_BACKSPACE);
  assert(EditorText(ed) == "f");

  ResetText(ed, "f\"\"");
  ed.cursor_a = ed.cursor_b = {0, 2};
  EditorKey(ed, res, SDLK_BACKSPACE);
  assert(EditorText(ed) == "f");

  ResetText(ed, "[``]");
  ed.cursor_a = ed.cursor_b = {0, 2};
  EditorKey(ed, res, SDLK_BACKSPACE);
  assert(EditorText(ed) == "[]");

  // Not a pair: only the character before the cursor goes.
  ResetText(ed, "[`x`]");
  ed.cursor_a = ed.cursor_b = {0, 2};
  EditorKey(ed, res, SDLK_BACKSPACE);
  assert(EditorText(ed) == "[x`]");
}
REGISTER_TEST(test_backspace_removes_empty_pair);

// Typing an opener inserts its closer, wraps a selection, and typing a closer
// that's already there steps over it. Apostrophes aren't paired in text files.
void test_typing_pairs_and_wraps()
{
  LspService lsp({});
  HighlightScopes hl;
  ResourcePack res;
  ExtensionRegistry registry;
  Editor ed(lsp, hl, res, registry);
  ed.is_focused = true;

  EditorType(ed, res, "(");
  assert(EditorText(ed) == "()");
  assert((ed.cursor_a == BufferCurs{0, 1} && ed.cursor_b == BufferCurs{0, 1}));
  EditorType(ed, res, "x");
  EditorType(ed, res, ")");
  assert(EditorText(ed) == "(x)");
  assert((ed.cursor_a == BufferCurs{0, 3}));

  // Selection: wrap it instead of replacing it.
  ResetText(ed, "hello world");
  ed.cursor_b = {0, 6};
  ed.cursor_a = {0, 11};
  EditorType(ed, res, "[");
  assert(EditorText(ed) == "hello [world]");

  // Quotes wrap a selection and pair up on their own; apostrophes don't pair.
  ResetText(ed, "say");
  ed.cursor_b = {0, 0};
  ed.cursor_a = {0, 3};
  EditorType(ed, res, "\"");
  assert(EditorText(ed) == "\"say\"");
  ResetText(ed, "");
  EditorType(ed, res, "\"");
  assert(EditorText(ed) == "\"\"");
  assert((ed.cursor_a == BufferCurs{0, 1}));
  EditorType(ed, res, "'");
  assert(EditorText(ed) == "\"'\"");
  assert((ed.cursor_a == BufferCurs{0, 2}));
  ResetText(ed, "");
  EditorType(ed, res, "'");
  assert(EditorText(ed) == "'");

  // A closer typed where the same closer already is steps over it.
  ResetText(ed, "{}");
  ed.cursor_a = ed.cursor_b = {0, 1};
  EditorType(ed, res, "}");
  assert(EditorText(ed) == "{}");
  assert((ed.cursor_a == BufferCurs{0, 2}));

  // With auto-closing off, brackets are plain text.
  ResetText(ed, "");
  ed.auto_close_pairs = false;
  EditorType(ed, res, "(");
  assert(EditorText(ed) == "(");
}
REGISTER_TEST(test_typing_pairs_and_wraps);

// Text input is ignored when the editor isn't focused, or with Ctrl or Cmd held
// (those are shortcuts).
void test_text_input_ignored_without_focus_or_shortcut_mod()
{
  LspService lsp({});
  HighlightScopes hl;
  ResourcePack res;
  ExtensionRegistry registry;
  Editor ed(lsp, hl, res, registry);

  ed.is_focused = false;
  EditorType(ed, res, "a");
  assert(EditorText(ed).empty());

  ed.is_focused = true;
  SDL_SetModState(SDL_KMOD_CTRL);
  EditorType(ed, res, "a");
  SDL_SetModState(SDL_KMOD_NONE);
  assert(EditorText(ed).empty());

  EditorType(ed, res, "a");
  assert(EditorText(ed) == "a");
}
REGISTER_TEST(test_text_input_ignored_without_focus_or_shortcut_mod);

// Tab indents the selected lines a level (not replacing them), and Shift+Tab
// takes one level off; the lines stay selected so the keys can repeat.
void test_tab_and_untab_selected_lines()
{
  LspService lsp({});
  HighlightScopes hl;
  ResourcePack res;
  ExtensionRegistry registry;
  Editor ed(lsp, hl, res, registry);
  ed.is_focused = true;
  ed.doc_info.indent_style = DocIndentStyle::SPACES;
  ed.doc_info.indent_size = 2;
  ed.buffer.Insert({0, 0}, "a\nb\nc");

  ed.cursor_b = {0, 0};
  ed.cursor_a = {1, 1};
  EditorKey(ed, res, SDLK_TAB);
  assert(EditorText(ed) == "  a\n  b\nc");
  assert((ed.cursor_b == BufferCurs{0, 0} && ed.cursor_a == BufferCurs{2, 0}));

  EditorKey(ed, res, SDLK_TAB, SDL_KMOD_SHIFT);
  assert(EditorText(ed) == "a\nb\nc");
  assert((ed.cursor_b == BufferCurs{0, 0} && ed.cursor_a == BufferCurs{2, 0}));

  // Tab-indented documents get a tab per level.
  ed.doc_info.indent_style = DocIndentStyle::TABS;
  ed.cursor_b = {0, 0};
  ed.cursor_a = {1, 1};
  EditorKey(ed, res, SDLK_TAB);
  assert(EditorText(ed) == "\ta\n\tb\nc");
}
REGISTER_TEST(test_tab_and_untab_selected_lines);

// Shift+Tab without a selection removes one indent from the cursor's line and
// moves the cursor back with the text it was on.
void test_untab_without_selection_moves_cursor()
{
  LspService lsp({});
  HighlightScopes hl;
  ResourcePack res;
  ExtensionRegistry registry;
  Editor ed(lsp, hl, res, registry);
  ed.is_focused = true;
  ed.doc_info.indent_style = DocIndentStyle::SPACES;
  ed.doc_info.indent_size = 4;
  ed.buffer.Insert({0, 0}, "    foo\n\tbar");

  ed.cursor_a = ed.cursor_b = {0, 6};
  EditorKey(ed, res, SDLK_TAB, SDL_KMOD_SHIFT);
  assert(EditorText(ed) == "foo\n\tbar");
  assert((ed.cursor_a == BufferCurs{0, 2} && ed.cursor_b == BufferCurs{0, 2}));

  ed.cursor_a = ed.cursor_b = {1, 2};
  EditorKey(ed, res, SDLK_TAB, SDL_KMOD_SHIFT);
  assert(EditorText(ed) == "foo\nbar");
  assert((ed.cursor_a == BufferCurs{1, 1}));

  // Nothing to remove: the text is left alone.
  ed.cursor_a = ed.cursor_b = {0, 1};
  EditorKey(ed, res, SDLK_TAB, SDL_KMOD_SHIFT);
  assert(EditorText(ed) == "foo\nbar");
  assert((ed.cursor_a == BufferCurs{0, 1}));
}
REGISTER_TEST(test_untab_without_selection_moves_cursor);

// Ghost text (a suggestion shown after the cursor) is accepted with Tab or
// Right at its spot, dismissed with Escape, and Ctrl+Right takes one word.
void test_ghost_text_keys()
{
  LspService lsp({});
  HighlightScopes hl;
  ResourcePack res;
  ExtensionRegistry registry;
  Editor ed(lsp, hl, res, registry);
  ed.is_focused = true;

  ed.buffer.Insert({0, 0}, "foo");
  ed.cursor_a = ed.cursor_b = {0, 3};
  ed.ghost.text = "bar";
  ed.ghost.cursor = {0, 3};
  EditorKey(ed, res, SDLK_TAB);
  assert(EditorText(ed) == "foobar");
  assert(ed.ghost.text.empty());

  ed.ghost.text = "baz";
  ed.ghost.cursor = {0, 6};
  EditorKey(ed, res, SDLK_ESCAPE);
  assert(EditorText(ed) == "foobar");
  assert(ed.ghost.text.empty());

  // Right arrow accepts only at the spot the suggestion was made for.
  ed.ghost.text = "qux";
  ed.ghost.cursor = {0, 6};
  ed.cursor_a = ed.cursor_b = {0, 5};
  EditorKey(ed, res, SDLK_RIGHT);
  assert((ed.cursor_a == BufferCurs{0, 6}));
  assert(ed.ghost.text == "qux");
  EditorKey(ed, res, SDLK_RIGHT);
  assert(EditorText(ed) == "foobarqux");
  assert(ed.ghost.text.empty());

  // Word by word: spaces and the word that follows, then the rest.
  ed.buffer.Remove(ed.buffer.GetWholeRange());
  ed.buffer.Insert({0, 0}, "x");
  ed.cursor_a = ed.cursor_b = {0, 1};
  ed.ghost.text = "  foo bar";
  assert(ed.AcceptGhostTextWord());
  assert(EditorText(ed) == "x  foo");
  assert(ed.ghost.text == " bar");
  assert(ed.AcceptGhostTextWord());
  assert(EditorText(ed) == "x  foo bar");
  assert(ed.ghost.text.empty());
  assert(!ed.AcceptGhostTextWord());

  // Punctuation is taken one character at a time.
  ed.ghost.text = "(x";
  assert(ed.AcceptGhostTextWord());
  assert(EditorText(ed) == "x  foo bar(");
  assert(ed.ghost.text == "x");
}
REGISTER_TEST(test_ghost_text_keys);

// Ctrl+Space asks for a suggestion right away.
void test_ctrl_space_requests_ghost_text()
{
  LspService lsp({});
  HighlightScopes hl;
  ResourcePack res;
  ExtensionRegistry registry;
  Editor ed(lsp, hl, res, registry);
  ed.is_focused = true;
  ed.ghost.pending = false;
  ed.last_edit_time = 12345;

  EditorKey(ed, res, SDLK_SPACE, SDL_KMOD_CTRL);
  assert(ed.ghost.pending);
  assert(ed.last_edit_time == 0);
}
REGISTER_TEST(test_ctrl_space_requests_ghost_text);

// Select line, then the cursor's line is the selection: first to the line
// after, and the extra cursors go.
void test_select_line_drops_extra_cursors()
{
  LspService lsp({});
  HighlightScopes hl;
  ResourcePack res;
  ExtensionRegistry registry;
  Editor ed(lsp, hl, res, registry);
  ed.buffer.Insert({0, 0}, "aa\nbb\ncc");

  ed.cursor_a = ed.cursor_b = {1, 1};
  ed.extra_cursors = {{{0, 0}, {0, 0}}};
  ed.SelectLine();
  assert(ed.extra_cursors.empty());
  assert((ed.cursor_b == BufferCurs{1, 0} && ed.cursor_a == BufferCurs{2, 0}));

  // On the last line the selection runs to its end.
  ed.cursor_a = ed.cursor_b = {2, 0};
  ed.SelectLine();
  assert((ed.cursor_b == BufferCurs{2, 0} && ed.cursor_a == BufferCurs{2, 2}));
}
REGISTER_TEST(test_select_line_drops_extra_cursors);

// Moving the cursor with arrow keys moves every cursor, and cursors that land
// on the same spot merge.
void test_arrow_keys_move_every_cursor()
{
  LspService lsp({});
  HighlightScopes hl;
  ResourcePack res;
  ExtensionRegistry registry;
  Editor ed(lsp, hl, res, registry);
  ed.is_focused = true;
  ed.buffer.Insert({0, 0}, "ab\ncd");

  ed.cursor_a = ed.cursor_b = {0, 0};
  ed.extra_cursors = {{{1, 0}, {1, 0}}};
  EditorKey(ed, res, SDLK_RIGHT);
  assert((ed.GetAllCursors()[0].active == BufferCurs{0, 1}));
  assert((ed.GetAllCursors()[1].active == BufferCurs{1, 1}));
  EditorKey(ed, res, SDLK_LEFT);
  assert((ed.GetAllCursors()[0].active == BufferCurs{0, 0}));
  assert((ed.GetAllCursors()[1].active == BufferCurs{1, 0}));

  // Cursors that land on the same spot merge into one.
  ed.cursor_a = ed.cursor_b = {0, 1};
  ed.extra_cursors = {{{0, 0}, {0, 0}}};
  EditorKey(ed, res, SDLK_LEFT);
  assert(ed.extra_cursors.empty());
  assert((ed.cursor_a == BufferCurs{0, 0}));
}
REGISTER_TEST(test_arrow_keys_move_every_cursor);

// Overlapping cursor selections become one; the primary keeps the outer ends.
void test_merge_overlapping_cursors()
{
  LspService lsp({});
  HighlightScopes hl;
  ResourcePack res;
  ExtensionRegistry registry;
  Editor ed(lsp, hl, res, registry);
  ed.buffer.Insert({0, 0}, "abcdefghij");

  ed.cursor_b = {0, 0};
  ed.cursor_a = {0, 5};
  ed.extra_cursors = {{{0, 8}, {0, 3}}, {{0, 9}, {0, 9}}};
  ed.MergeCursors();
  assert((ed.cursor_b == BufferCurs{0, 0} && ed.cursor_a == BufferCurs{0, 8}));
  assert(ed.extra_cursors.size() == 1);
  assert((ed.extra_cursors[0].active == BufferCurs{0, 9}));
}
REGISTER_TEST(test_merge_overlapping_cursors);

// Multi-cursor paste: one clipboard line per cursor when the counts match,
// the whole text at each cursor when they don't.
void test_paste_with_multiple_cursors()
{
  LspService lsp({});
  HighlightScopes hl;
  ResourcePack res;
  ExtensionRegistry registry;
  Editor ed(lsp, hl, res, registry);
  ed.is_focused = true;
  ed.buffer.Insert({0, 0}, "x\ny");
  if (!ClipboardWorks()) return;

  ed.cursor_a = ed.cursor_b = {0, 0};
  ed.extra_cursors = {{{1, 0}, {1, 0}}};
  SDL_SetClipboardText("1\n2");
  EditorKey(ed, res, SDLK_V, SDL_KMOD_CTRL);
  assert(EditorText(ed) == "1x\n2y");
  assert(ed.extra_cursors.size() == 1);

  SDL_SetClipboardText("n");
  ed.cursor_a = ed.cursor_b = {0, 0};
  ed.extra_cursors = {{{1, 0}, {1, 0}}};
  EditorKey(ed, res, SDLK_V, SDL_KMOD_CTRL);
  assert(EditorText(ed) == "n1x\nn2y");  // one line for two cursors: the whole text at each
}
REGISTER_TEST(test_paste_with_multiple_cursors);

// Copy and cut with several selections take them in document order, one line
// each; cut then removes them.
void test_copy_cut_multiple_selections()
{
  LspService lsp({});
  HighlightScopes hl;
  ResourcePack res;
  ExtensionRegistry registry;
  Editor ed(lsp, hl, res, registry);
  ed.is_focused = true;
  ed.buffer.Insert({0, 0}, "ab cd\nef gh");
  if (!ClipboardWorks()) return;

  ed.cursor_b = {0, 0};
  ed.cursor_a = {0, 2};
  ed.extra_cursors = {{{1, 2}, {1, 0}}};
  EditorKey(ed, res, SDLK_C, SDL_KMOD_CTRL);
  assert(ClipboardText() == "ab\nef");

  EditorKey(ed, res, SDLK_X, SDL_KMOD_CTRL);
  assert(ClipboardText() == "ab\nef");
  assert(EditorText(ed) == " cd\n gh");
}
REGISTER_TEST(test_copy_cut_multiple_selections);

// A single-cursor cut is its own undo step: undo puts the cut text back where
// it was, and a second undo takes back the typing before it.
void test_cut_is_undoable()
{
  LspService lsp({});
  HighlightScopes hl;
  ResourcePack res;
  ExtensionRegistry registry;
  Editor ed(lsp, hl, res, registry);
  ed.is_focused = true;
  ed.buffer.Insert({0, 0}, "one two\nthree");
  ed.cursor_a = ed.cursor_b = {1, 5};
  EditorType(ed, res, "!");
  assert(EditorText(ed) == "one two\nthree!");

  ed.cursor_b = {0, 4};
  ed.cursor_a = {0, 7};
  EditorKey(ed, res, SDLK_X, SDL_KMOD_CTRL);
  assert(EditorText(ed) == "one \nthree!");

  ed.Undo();
  assert(EditorText(ed) == "one two\nthree!");
  ed.Undo();
  assert(EditorText(ed) == "one two\nthree");

  // A whole-line cut (nothing selected) too.
  ed.cursor_a = ed.cursor_b = {0, 1};
  EditorKey(ed, res, SDLK_X, SDL_KMOD_CTRL);
  assert(EditorText(ed) == "three");
  ed.Undo();
  assert(EditorText(ed) == "one two\nthree");
}
REGISTER_TEST(test_cut_is_undoable);

// Multi-cursor edits run last cursor first; the cursors before it on the
// same line still end up right after their own edit.
void test_multi_cursor_positions_after_multichar_insert()
{
  LspService lsp({});
  HighlightScopes hl;
  ResourcePack res;
  ExtensionRegistry registry;
  Editor ed(lsp, hl, res, registry);
  ed.is_focused = true;
  ed.buffer.Insert({0, 0}, "foo bar foo baz foo");

  EditorKey(ed, res, SDLK_D, SDL_KMOD_CTRL);
  EditorKey(ed, res, SDLK_D, SDL_KMOD_CTRL);
  EditorKey(ed, res, SDLK_D, SDL_KMOD_CTRL);
  assert(ed.extra_cursors.size() == 2);

  ed.Insert("XY");
  assert(EditorText(ed) == "XY bar XY baz XY");
  auto all = ed.GetAllCursors();
  assert(all.size() == 3);
  assert((all[0].active == BufferCurs{0, 2} && all[0].anchor == BufferCurs{0, 2}));
  assert((all[1].active == BufferCurs{0, 9} && all[1].anchor == BufferCurs{0, 9}));
  assert((all[2].active == BufferCurs{0, 16} && all[2].anchor == BufferCurs{0, 16}));

  // Typing again lands after each XY.
  ed.Insert("z");
  assert(EditorText(ed) == "XYz bar XYz baz XYz");

  // A line break at several cursors on one line.
  ResetText(ed, "a b c");
  ed.cursor_a = ed.cursor_b = {0, 1};
  ed.extra_cursors = {{{0, 3}, {0, 3}}, {{0, 5}, {0, 5}}};
  ed.Insert("\n");
  assert(EditorText(ed) == "a\n b\n c\n");
  all = ed.GetAllCursors();
  assert((all[0].active == BufferCurs{1, 0}));
  assert((all[1].active == BufferCurs{2, 0}));
  assert((all[2].active == BufferCurs{3, 0}));
  ed.Insert("-");
  assert(EditorText(ed) == "a\n- b\n- c\n-");
}
REGISTER_TEST(test_multi_cursor_positions_after_multichar_insert);

// Backspace with several cursors on one line: each cursor stays where its
// removed character was.
void test_multi_cursor_positions_after_remove()
{
  LspService lsp({});
  HighlightScopes hl;
  ResourcePack res;
  ExtensionRegistry registry;
  Editor ed(lsp, hl, res, registry);
  ed.is_focused = true;
  ed.buffer.Insert({0, 0}, "ab cd ef");
  ed.cursor_a = ed.cursor_b = {0, 2};
  ed.extra_cursors = {{{0, 5}, {0, 5}}, {{0, 8}, {0, 8}}};

  ed.Remove();
  assert(EditorText(ed) == "a c e");
  auto all = ed.GetAllCursors();
  assert((all[0].active == BufferCurs{0, 1}));
  assert((all[1].active == BufferCurs{0, 3}));
  assert((all[2].active == BufferCurs{0, 5}));
  ed.Insert("!");
  assert(EditorText(ed) == "a! c! e!");

  // Selections, two on one line and one on the next.
  ResetText(ed, "xx1yy\nzz2");
  ed.cursor_b = {0, 0}; ed.cursor_a = {0, 2};
  ed.extra_cursors = {{{0, 5}, {0, 3}}, {{1, 2}, {1, 0}}};
  ed.Remove();
  assert(EditorText(ed) == "1\n2");
  all = ed.GetAllCursors();
  assert((all[0].active == BufferCurs{0, 0}));
  assert((all[1].active == BufferCurs{0, 1}));
  assert((all[2].active == BufferCurs{1, 0}));

  // Backspace at line starts joins lines: the later cursors move up.
  ResetText(ed, "a\nb\nc");
  ed.cursor_a = ed.cursor_b = {1, 0};
  ed.extra_cursors = {{{2, 0}, {2, 0}}};
  ed.Remove();
  assert(EditorText(ed) == "abc");
  all = ed.GetAllCursors();
  assert((all[0].active == BufferCurs{0, 1}));
  assert((all[1].active == BufferCurs{0, 2}));
}
REGISTER_TEST(test_multi_cursor_positions_after_remove);

// Plugin diagnostics and decorations are kept until cleared; with no LSP
// client, the editor's own diagnostics are the plugin's.
void test_plugin_diagnostics_and_decorations()
{
  LspService lsp({});
  HighlightScopes hl;
  ResourcePack res;
  ExtensionRegistry registry;
  Editor ed(lsp, hl, res, registry);
  assert(ed.GetDiagnostics() == nullptr);
  assert(ed.GetPluginDecorations() == nullptr);

  ed.SetPluginDiagnostics({ LspDiagnostic{ .msg = "plugin says no", .line_start = 0 } });
  assert(ed.GetDiagnostics() != nullptr && ed.GetDiagnostics()->size() == 1);
  assert((*ed.GetDiagnostics())[0].msg == "plugin says no");
  ed.ClearPluginDiagnostics();
  assert(ed.GetDiagnostics() == nullptr);

  ed.SetPluginDecorations({ Decoration{} });
  assert(ed.GetPluginDecorations() != nullptr && ed.GetPluginDecorations()->size() == 1);
  ed.ClearPluginDecorations();
  assert(ed.GetPluginDecorations() == nullptr);
}
REGISTER_TEST(test_plugin_diagnostics_and_decorations);

// A click in the breakpoint column toggles a breakpoint on that line (1-based),
// and tells the listener the new list.
void test_gutter_click_toggles_breakpoint()
{
  LspService lsp({});
  HighlightScopes hl;
  ResourcePack res;
  ExtensionRegistry registry;
  Editor ed(lsp, hl, res, registry);
  ed.is_hovered = true;
  ed.SetRect({0, 0, 800, 600});
  ed.buffer.Insert({0, 0}, "a\nb\nc");

  std::vector<int> reported;
  ed.on_breakpoints_changed = [&](const std::string &, const std::vector<int> &bps) { reported = bps; };

  SDL_Event ev{};
  ev.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
  ev.button.button = SDL_BUTTON_LEFT;
  ev.button.clicks = 1;
  ev.button.x = 5;   // inside the breakpoint column
  ev.button.y = ed.TextRect().y + 36;  // line 2 (0-based 1) at 24 px lines, below the breadcrumb bar
  ed.Event(ev, res);
  assert((ed.breakpoints == std::vector<int>{2}));
  assert((reported == std::vector<int>{2}));

  ed.Event(ev, res);
  assert(ed.breakpoints.empty());
  assert(reported.empty());
}
REGISTER_TEST(test_gutter_click_toggles_breakpoint);

// Clicks in the text: double-click selects a word, triple-click a line, drag
// selects, Shift+click extends, Alt+click adds a cursor.
void test_mouse_text_selection_modes()
{
  LspService lsp({});
  HighlightScopes hl;
  ResourcePack res;
  ExtensionRegistry registry;
  Editor ed(lsp, hl, res, registry);
  ed.is_focused = true;
  ed.is_hovered = true;
  ed.SetRect({0, 0, 800, 600});
  ed.buffer.Insert({0, 0}, "hello world\nsecond\nthird");

  // Text starts after the 92 px gutter and below the breadcrumb bar, 8 px a
  // column, 24 px a line (no font).
  F32 top = ed.TextRect().y;
  auto at = [&](I32 line, I32 col) { return Vector2f{92.0f + col * 8 + 1, top + line * 24.0f + 12}; };
  auto click = [&](Vector2f p, I32 clicks) {
    SDL_Event ev{};
    ev.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
    ev.button.button = SDL_BUTTON_LEFT;
    ev.button.clicks = clicks;
    ev.button.x = p.x;
    ev.button.y = p.y;
    ed.Event(ev, res);
  };

  Vector2f on_world = at(0, 7);
  click(on_world, 2);
  assert((ed.cursor_b == BufferCurs{0, 6} && ed.cursor_a == BufferCurs{0, 11}));

  click(at(1, 2), 3);
  assert((ed.cursor_b == BufferCurs{1, 0} && ed.cursor_a == BufferCurs{2, 0}));

  click(at(2, 1), 3);  // last line: selects to its end
  assert((ed.cursor_b == BufferCurs{2, 0} && ed.cursor_a == BufferCurs{2, 5}));

  click(at(0, 1), 1);
  assert((ed.cursor_a == BufferCurs{0, 1} && ed.cursor_b == BufferCurs{0, 1}));
  SDL_SetModState(SDL_KMOD_SHIFT);
  click(at(0, 4), 1);
  SDL_SetModState(SDL_KMOD_NONE);
  assert((ed.cursor_b == BufferCurs{0, 1} && ed.cursor_a == BufferCurs{0, 4}));

  click(at(0, 0), 1);
  SDL_SetModState(SDL_KMOD_ALT);
  click(at(1, 2), 1);
  SDL_SetModState(SDL_KMOD_NONE);
  assert(ed.extra_cursors.size() == 1);
  assert((ed.extra_cursors[0].active == BufferCurs{1, 2}));

  // Dragging with the left button selects from where the press was.
  click(at(0, 1), 1);
  SDL_Event motion{};
  motion.type = SDL_EVENT_MOUSE_MOTION;
  motion.motion.state = SDL_BUTTON_LMASK;
  motion.motion.x = at(0, 3).x;
  motion.motion.y = at(0, 3).y;
  ed.Event(motion, res);
  assert((ed.cursor_b == BufferCurs{0, 1} && ed.cursor_a == BufferCurs{0, 3}));
}
REGISTER_TEST(test_mouse_text_selection_modes);

// A file that holds NUL bytes isn't shown as text: it opens as hex, with an
// empty buffer, and saving it writes nothing (#468).
void test_binary_file_opens_as_hex()
{
  namespace fs = std::filesystem;
  fs::path dir = fs::temp_directory_path() / "redactor binary file";
  fs::remove_all(dir);
  fs::create_directories(dir);
  fs::path file = dir / "blob.bin";
  std::ofstream(file, std::ios::binary) << std::string("\x00\x01\x02\x03", 4);

  LspService lsp({});
  HighlightScopes hl;
  ResourcePack res;
  ExtensionRegistry registry;
  {
    Editor ed(lsp, hl, res, registry, file.string());
    assert(ed.IsHex() && !ed.is_dirty);
    assert(ed.buffer.GetRange(ed.buffer.GetWholeRange()).empty());
    assert(!ed.Save());
  }
  std::ifstream in(file, std::ios::binary);
  assert(std::string(std::istreambuf_iterator<char>(in), {}) == std::string("\x00\x01\x02\x03", 4));
  in.close();
  fs::remove_all(dir);
}
REGISTER_TEST(test_binary_file_opens_as_hex);

// Save writes the buffer to its file and clears dirty; a path that can't be
// written fails and stays dirty. Save is refused for a tab with no file.
void test_save_failure_and_unnamed_tab()
{
  namespace fs = std::filesystem;
  fs::path dir = fs::temp_directory_path() / "redactor save failure";
  fs::remove_all(dir);
  fs::create_directories(dir);

  LspService lsp({});
  HighlightScopes hl;
  ResourcePack res;
  ExtensionRegistry registry;

  Editor unnamed(lsp, hl, res, registry);
  unnamed.Insert("text");
  assert(!unnamed.Save());
  assert(unnamed.is_dirty);

  // The directory doesn't exist, so the write fails.
  Editor ed(lsp, hl, res, registry, (dir / "missing" / "out.txt").string());
  ed.Insert("text");
  assert(!ed.Save());
  assert(ed.is_dirty);
  fs::remove_all(dir);
}
REGISTER_TEST(test_save_failure_and_unnamed_tab);

// Reload takes the file's current text; it does nothing for a file that's gone.
void test_reload_from_file()
{
  namespace fs = std::filesystem;
  fs::path dir = fs::temp_directory_path() / "redactor reload";
  fs::remove_all(dir);
  fs::create_directories(dir);
  fs::path file = dir / "notes.txt";
  std::ofstream(file, std::ios::binary) << "one\n";

  LspService lsp({});
  HighlightScopes hl;
  ResourcePack res;
  ExtensionRegistry registry;
  Editor ed(lsp, hl, res, registry, file.string());
  assert(EditorText(ed) == "one\n");

  std::ofstream(file, std::ios::binary | std::ios::trunc) << "two\nlines\n";
  assert(ed.ReloadFromFile());
  assert(EditorText(ed) == "two\nlines\n");
  assert(!ed.is_dirty);

  fs::remove(file);
  assert(!ed.ReloadFromFile());
  assert(EditorText(ed) == "two\nlines\n");

  Editor scratch(lsp, hl, res, registry);
  assert(!scratch.ReloadFromFile());
  fs::remove_all(dir);
}
REGISTER_TEST(test_reload_from_file);

// ReplaceFileText writes the given text to the file. A clean buffer takes it
// as its own text; a dirty one keeps its unsaved text and only the file changes.
void test_replace_file_text()
{
  namespace fs = std::filesystem;
  fs::path dir = fs::temp_directory_path() / "redactor replace file text";
  fs::remove_all(dir);
  fs::create_directories(dir);
  fs::path file = dir / "a.txt";
  std::ofstream(file, std::ios::binary) << "old\n";

  LspService lsp({});
  HighlightScopes hl;
  ResourcePack res;
  ExtensionRegistry registry;
  Editor ed(lsp, hl, res, registry, file.string());
  assert(ed.ReplaceFileText("new\n"));
  assert(EditorText(ed) == "new\n");
  assert(!ed.is_dirty);

  ed.cursor_a = ed.cursor_b = {0, 0};
  ed.Insert("unsaved ");
  assert(ed.is_dirty);
  assert(ed.ReplaceFileText("disk\n"));
  assert(EditorText(ed) == "unsaved new\n");
  assert(ReadWholeFile(file) == "disk\n");
  fs::remove_all(dir);
}
REGISTER_TEST(test_replace_file_text);

// A .diff file opens as a read-only rendering of the diff.
void test_diff_file_opens_as_diff_view()
{
  namespace fs = std::filesystem;
  fs::path dir = fs::temp_directory_path() / "redactor diff view";
  fs::remove_all(dir);
  fs::create_directories(dir);
  fs::path file = dir / "change.diff";
  std::ofstream(file, std::ios::binary) << "--- a/x.txt\n+++ b/x.txt\n@@ -1 +1 @@\n-old line\n+new line\n";

  LspService lsp({});
  HighlightScopes hl;
  ResourcePack res;
  ExtensionRegistry registry;
  Editor ed(lsp, hl, res, registry, file.string());
  assert(ed.is_diff);
  assert(EditorText(ed).find("new line") != std::string::npos);

  // Line moves are refused in a diff.
  ed.cursor_a = ed.cursor_b = {0, 0};
  ed.MoveLineDown();
  assert(EditorText(ed).find("new line") != std::string::npos);
  fs::remove_all(dir);
}
REGISTER_TEST(test_diff_file_opens_as_diff_view);

// Review: a proposed change opens as hunks. Each hunk is kept or replaced,
// Save writes what remains, Discard reports the rejection and writes nothing.
void test_review_resolves_hunks()
{
  LspService lsp({});
  HighlightScopes hl;
  ResourcePack res;
  ExtensionRegistry registry;
  Editor ed(lsp, hl, res, registry);
  ed.rect = {0, 0, 800, 600};

  ed.StartReview("review target.txt", "Review", nullptr, "a\nb\nc\n", "a\nB\nc\nd\n");
  assert(ed.review.has_value());
  assert(ed.is_dirty == false);
  assert(!ed.file_target.is_file);
  assert(ed.Hunks().size() == 2);
  assert(ed.cursor_a.line == ed.Hunks().front().Start());

  // Jump to the next hunk, wrapping from the last back to the first.
  assert(ed.JumpToHunk(true));
  assert(ed.cursor_a.line == ed.Hunks().back().Start());
  assert(ed.JumpToHunk(true));
  assert(ed.cursor_a.line == ed.Hunks().front().Start());

  ed.review->write_file = false;
  std::string final_text;
  ReviewOutcome outcome = ReviewOutcome::CLOSED;
  int calls = 0;
  ed.review->on_finish = [&](ReviewOutcome o, const std::string &t) {
    outcome = o;
    final_text = t;
    calls++;
  };

  assert(ed.ResolveHunkAt(0, HunkChoice::INCOMING));
  assert(ed.Hunks().size() == 1);
  assert(!ed.ResolveHunkAt(5, HunkChoice::INCOMING));
  assert(ed.FinishReview(true));
  assert(ed.review->finished);
  assert(calls == 1 && outcome == ReviewOutcome::SAVED);
  assert(final_text == "a\nB\nc\nd\n");  // the remaining hunk keeps the proposed side
  assert(!ed.FinishReview(true));  // finished once
  assert(calls == 1);
}
REGISTER_TEST(test_review_resolves_hunks);

// Discarding a review reports REJECTED and leaves the file alone; resolving
// all hunks at once accepts the same side of each.
void test_review_discard_and_resolve_all()
{
  namespace fs = std::filesystem;
  fs::path dir = fs::temp_directory_path() / "redactor review discard";
  fs::remove_all(dir);
  fs::create_directories(dir);
  fs::path target = dir / "target.txt";
  std::ofstream(target, std::ios::binary) << "keep me\n";

  LspService lsp({});
  HighlightScopes hl;
  ResourcePack res;
  ExtensionRegistry registry;
  {
    Editor ed(lsp, hl, res, registry);
    ed.StartReview(target.string(), "Review", nullptr, "keep me\n", "changed\n");
    ReviewOutcome outcome = ReviewOutcome::SAVED;
    ed.review->on_finish = [&](ReviewOutcome o, const std::string &) { outcome = o; };
    assert(ed.Hunks().size() == 1);
    assert(ed.FinishReview(false));
    assert(outcome == ReviewOutcome::REJECTED);
  }
  assert(ReadWholeFile(target) == "keep me\n");

  {
    Editor ed(lsp, hl, res, registry);
    ed.StartReview(target.string(), "Review", nullptr, "keep me\n", "changed\n");
    std::string final_text;
    ed.review->on_finish = [&](ReviewOutcome, const std::string &t) { final_text = t; };
    assert(ed.ResolveAllHunks(HunkChoice::INCOMING));
    assert(ed.Hunks().empty());
    assert(!ed.ResolveAllHunks(HunkChoice::INCOMING));
    assert(ed.FinishReview(true));
    assert(final_text == "changed\n");
  }
  assert(ReadWholeFile(target) == "changed\n");
  fs::remove_all(dir);
}
REGISTER_TEST(test_review_discard_and_resolve_all);

// Closing a tab that still has an unfinished review reports CLOSED, once.
void test_review_closed_with_tab()
{
  LspService lsp({});
  HighlightScopes hl;
  ResourcePack res;
  ExtensionRegistry registry;
  int calls = 0;
  ReviewOutcome outcome = ReviewOutcome::SAVED;
  {
    Editor ed(lsp, hl, res, registry);
    ed.StartReview("gone.txt", "Review", nullptr, "a\n", "b\n");
    ed.review->on_finish = [&](ReviewOutcome o, const std::string &) {
      outcome = o;
      calls++;
    };
  }
  assert(calls == 1 && outcome == ReviewOutcome::CLOSED);
}
REGISTER_TEST(test_review_closed_with_tab);

// Review hits are the clickable controls drawn last frame; a click inside one
// runs its action and the hit list is cleared.
void test_review_hit_click_runs_action()
{
  LspService lsp({});
  HighlightScopes hl;
  ResourcePack res;
  ExtensionRegistry registry;
  Editor ed(lsp, hl, res, registry);
  ed.is_hovered = true;
  ed.rect = {0, 0, 800, 600};
  ed.StartReview("hit.txt", "Review", nullptr, "a\n", "b\n");
  ed.review->write_file = false;
  ReviewOutcome outcome = ReviewOutcome::CLOSED;
  ed.review->on_finish = [&](ReviewOutcome o, const std::string &) { outcome = o; };
  ed.review_hits = { ReviewHit{ .rect = {100, 100, 50, 20}, .action = ReviewAction::SAVE } };

  SDL_Event ev{};
  ev.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
  ev.button.button = SDL_BUTTON_LEFT;
  ev.button.clicks = 1;
  ev.button.x = 120;
  ev.button.y = 110;
  ed.Event(ev, res);
  assert(outcome == ReviewOutcome::SAVED);
  assert(ed.review_hits.empty());
}
REGISTER_TEST(test_review_hit_click_runs_action);

// Conflict markers in a file are hunks too: resolve one under the cursor,
// then all of them. The merge view opens on a file with conflicts.
void test_conflict_hunks_resolve()
{
  LspService lsp({});
  HighlightScopes hl;
  ResourcePack res;
  ExtensionRegistry registry;
  Editor ed(lsp, hl, res, registry);
  ed.rect = {0, 0, 800, 600};
  // Hunks are refreshed by non-typing edits, so this goes in as a replace.
  ed.ReplaceLines(0, 0, "top\n<<<<<<< HEAD\nours\n=======\ntheirs\n>>>>>>> branch\nmid\n<<<<<<< HEAD\nx\n=======\ny\n>>>>>>> b\nbottom\n");
  assert(ed.Hunks().size() == 2);

  ed.cursor_a = ed.cursor_b = {2, 0};  // inside "ours"
  assert(ed.ResolveHunkAtCursor(HunkChoice::CURRENT));
  assert(ed.Hunks().size() == 1);
  assert(EditorText(ed).find("<<<<<<<") != std::string::npos);

  assert(ed.OpenMergeView(registry));
  assert(ed.merge_view);
  assert(!ed.OpenMergeView(registry));  // already open
  ed.CloseMergeView();
  assert(!ed.merge_view);

  assert(ed.ResolveAllHunks(HunkChoice::INCOMING));
  assert(ed.Hunks().empty());
  assert(!ed.ResolveHunkAtCursor(HunkChoice::BOTH));
  assert(EditorText(ed) == "top\nours\nmid\ny\nbottom\n");
}
REGISTER_TEST(test_conflict_hunks_resolve);

// Typing a line above a conflict moves it: the hunk follows, so resolving at
// the cursor still acts on the right block (#440).
void test_conflict_hunks_follow_edits_above()
{
  LspService lsp({});
  HighlightScopes hl;
  ResourcePack res;
  ExtensionRegistry registry;
  Editor ed(lsp, hl, res, registry);
  ed.rect = {0, 0, 800, 600};
  ed.ReplaceLines(0, 0, "top\n<<<<<<< HEAD\nours\n=======\ntheirs\n>>>>>>> branch\nbottom\n");
  assert(ed.Hunks().size() == 1);
  assert(ed.Hunks()[0].Start() == 1);

  ed.cursor_a = ed.cursor_b = {0, 0};
  ed.Insert("new\n");
  assert(ed.Hunks().size() == 1);
  assert(ed.Hunks()[0].Start() == 2);
  assert(ed.conflict_blocks.size() == 1 && ed.conflict_blocks[0].start_line == 2);

  ed.cursor_a = ed.cursor_b = {3, 0};  // inside "ours"
  assert(ed.ResolveHunkAtCursor(HunkChoice::CURRENT));
  assert(EditorText(ed) == "new\ntop\nours\nbottom\n");
}
REGISTER_TEST(test_conflict_hunks_follow_edits_above);

// ReplaceLines swaps whole lines [from, to) for `text`, and a read-only tab
// (one loaded from an extension) refuses it.
void test_replace_lines_and_read_only()
{
  LspService lsp({});
  HighlightScopes hl;
  ResourcePack res;
  ExtensionRegistry registry;
  Editor ed(lsp, hl, res, registry);
  ed.buffer.Insert({0, 0}, "1\n2\n3\n4");

  ed.ReplaceLines(1, 3, "X\nY\n");
  assert(EditorText(ed) == "1\nX\nY\n4");
  assert((ed.cursor_a == BufferCurs{1, 0} && ed.cursor_b == BufferCurs{1, 0}));

  ed.LoadReadOnly(nullptr, "Docs", "read only text");
  assert(ed.read_only);
  assert(EditorText(ed) == "read only text");
  ed.ReplaceLines(0, 1, "nope");
  assert(EditorText(ed) == "read only text");
  assert(!ed.ResolveAllHunks(HunkChoice::CURRENT));
  assert(!ed.Save());
}
REGISTER_TEST(test_replace_lines_and_read_only);

// IsEditable() (not a diff, not read-only) gates every line edit alike.
void test_is_editable_gates_line_edits()
{
  LspService lsp({});
  HighlightScopes hl;
  ResourcePack res;
  ExtensionRegistry registry;
  Editor ed(lsp, hl, res, registry);
  assert(ed.IsEditable());

  auto run_edits = [](Editor &e) {
    e.cursor_a = e.cursor_b = {0, 0};
    e.DuplicateLines(true);
    e.InsertLine(true);
    e.IndentLines();
    e.OutdentLines();
    e.JoinLines();
    e.DeleteLines();
  };

  // Editable: the edits change the text.
  ed.buffer.Insert({0, 0}, "a\nb");
  run_edits(ed);
  assert(EditorText(ed) != "a\nb");

  // Read-only: the same calls leave it alone.
  ed.LoadReadOnly(nullptr, "Docs", "a\nb");
  assert(!ed.IsEditable());
  run_edits(ed);
  assert(EditorText(ed) == "a\nb");

  // A diff view is not editable either.
  Editor diff(lsp, hl, res, registry);
  diff.buffer.Insert({0, 0}, "a\nb");
  diff.is_diff = true;
  assert(!diff.IsEditable());
  run_edits(diff);
  assert(EditorText(diff) == "a\nb");
}
REGISTER_TEST(test_is_editable_gates_line_edits);

// Scrolling a freshly laid-out tab that was asked to centre on its cursor.
void test_set_rect_centers_pending_cursor()
{
  LspService lsp({});
  HighlightScopes hl;
  ResourcePack res;
  ExtensionRegistry registry;
  Editor ed(lsp, hl, res, registry);
  std::string many;
  for (int i = 0; i < 200; i++) many += "line\n";
  ed.buffer.Insert({0, 0}, many);

  ed.center_on_layout = true;
  ed.cursor_a = ed.cursor_b = {100, 0};
  ed.SetRect({0, 0, 800, 600});
  assert(!ed.center_on_layout);
  assert(ed.target_scroll > 0);
}
REGISTER_TEST(test_set_rect_centers_pending_cursor);
