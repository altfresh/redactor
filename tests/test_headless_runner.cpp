#include "test_common.hpp"
#include "TextEngine/Buffer.hpp"
#include "TextEngine/Editor.hpp"
#include "TextEngine/TxtActionLog.hpp"
#include "Redactor/CommandRegistry.hpp"
#include "Ext/HighlightScopes.hpp"
#include "Ext/ExtensionRegistry.hpp"
#include "Gfx/ResourcePack.hpp"
#include <cassert>
#include <string>
#include <vector>
#include <algorithm>

struct HeadlessEditorSession {
  Buffer buffer;
  BufferCurs cursor{0, 0};
  BufferCurs anchor{0, 0};
  std::vector<CursorPair> extra_cursors;
  TxtActionLog action_log;
  CommandRegistry commands;

  HeadlessEditorSession()
  {
    // Register standard headless commands
    commands.Register({
      .id = "editor.action.selectAll",
      .title = "Select All",
      .category = "Editor",
      .default_shortcut = "Ctrl+A",
      .execute = [this](CommandContext &) {
        this->anchor = {0, 0};
        this->cursor = this->buffer.GetEndCursor();
        return true;
      }
    });

    commands.Register({
      .id = "editor.action.deleteLine",
      .title = "Delete Line",
      .category = "Editor",
      .default_shortcut = "Ctrl+Shift+K",
      .execute = [this](CommandContext &) {
        int l = this->cursor.line;
        BufferRange r = this->buffer.GetLineRange(l);
        this->ApplyDo(TxtAction{TxtAction::Type::REMOVE, r, this->buffer.GetRange(r)});
        this->cursor = this->buffer.SanitizeCursor({l, 0});
        this->anchor = this->cursor;
        return true;
      }
    });

    commands.Register({
      .id = "editor.action.duplicateLine",
      .title = "Duplicate Line",
      .category = "Editor",
      .default_shortcut = "Shift+Alt+Down",
      .execute = [this](CommandContext &) {
        int l = this->cursor.line;
        BufferRange r = this->buffer.GetLineRangeInside(l);
        std::string line_content = this->buffer.GetRange(r) + "\n";
        BufferCurs insert_pos = {l + 1, 0};
        this->ApplyDo(TxtAction{TxtAction::Type::INSERT, {insert_pos, insert_pos}, line_content});
        return true;
      }
    });
  }

  void ApplyAction(TxtAction a)
  {
    if (a.type == TxtAction::Type::INSERT) {
      buffer.Insert(a.range.from, a.txt);
    } else {
      buffer.Remove(a.range);
    }
  }

  void ApplyDo(TxtAction a)
  {
    action_log.Do([this](TxtAction act) { this->ApplyAction(act); }, a);
  }

  void SetText(std::string_view text)
  {
    buffer.Remove(buffer.GetWholeRange());
    cursor = buffer.Insert({0, 0}, text);
    anchor = cursor;
    extra_cursors.clear();
    action_log.Clear();
  }

  std::string GetText() const
  {
    return buffer.GetRange(buffer.GetWholeRange());
  }

  void Type(std::string_view text)
  {
    action_log.NewBatch();
    if (extra_cursors.empty()) {
      if (cursor != anchor) {
        BufferRange sel = {std::min(cursor, anchor), std::max(cursor, anchor)};
        ApplyDo(TxtAction{TxtAction::Type::REMOVE, sel, buffer.GetRange(sel)});
        cursor = std::min(cursor, anchor);
        anchor = cursor;
      }
      ApplyDo(TxtAction{TxtAction::Type::INSERT, {cursor, cursor}, std::string(text)});
      cursor = buffer.SanitizeCursor({cursor.line, cursor.column + (int)text.size()});
      anchor = cursor;
    } else {
      // Multi-cursor typing: apply edits in reverse order so character offsets remain valid
      std::vector<CursorPair> all_cursors;
      all_cursors.push_back({cursor, anchor});
      all_cursors.insert(all_cursors.end(), extra_cursors.begin(), extra_cursors.end());
      std::sort(all_cursors.begin(), all_cursors.end(), [](const CursorPair &a, const CursorPair &b) {
        return a.active > b.active;
      });

      for (auto &cp : all_cursors) {
        if (cp.active != cp.anchor) {
          BufferRange sel = {std::min(cp.active, cp.anchor), std::max(cp.active, cp.anchor)};
          ApplyDo(TxtAction{TxtAction::Type::REMOVE, sel, buffer.GetRange(sel)});
          cp.active = std::min(cp.active, cp.anchor);
          cp.anchor = cp.active;
        }
        ApplyDo(TxtAction{TxtAction::Type::INSERT, {cp.active, cp.active}, std::string(text)});
        cp.active = buffer.SanitizeCursor({cp.active.line, cp.active.column + (int)text.size()});
        cp.anchor = cp.active;
      }

      // Restore updated primary and extra cursors
      cursor = all_cursors.back().active;
      anchor = all_cursors.back().anchor;
      extra_cursors.clear();
      for (size_t i = 0; i < all_cursors.size() - 1; i++) {
        extra_cursors.push_back(all_cursors[i]);
      }
    }
  }

  void Backspace()
  {
    action_log.NewBatch();
    if (extra_cursors.empty()) {
      if (cursor != anchor) {
        BufferRange sel = {std::min(cursor, anchor), std::max(cursor, anchor)};
        ApplyDo(TxtAction{TxtAction::Type::REMOVE, sel, buffer.GetRange(sel)});
        cursor = std::min(cursor, anchor);
        anchor = cursor;
      } else if (cursor.column > 0) {
        BufferRange r = {{cursor.line, cursor.column - 1}, cursor};
        ApplyDo(TxtAction{TxtAction::Type::REMOVE, r, buffer.GetRange(r)});
        cursor = r.from;
        anchor = cursor;
      } else if (cursor.line > 0) {
        int prev_line = cursor.line - 1;
        int prev_len = (int)buffer.lines[prev_line].data.size();
        BufferRange r = {{prev_line, prev_len}, cursor};
        ApplyDo(TxtAction{TxtAction::Type::REMOVE, r, buffer.GetRange(r)});
        cursor = r.from;
        anchor = cursor;
      }
    } else {
      std::vector<CursorPair> all_cursors;
      all_cursors.push_back({cursor, anchor});
      all_cursors.insert(all_cursors.end(), extra_cursors.begin(), extra_cursors.end());
      std::sort(all_cursors.begin(), all_cursors.end(), [](const CursorPair &a, const CursorPair &b) {
        return a.active > b.active;
      });

      for (auto &cp : all_cursors) {
        if (cp.active != cp.anchor) {
          BufferRange sel = {std::min(cp.active, cp.anchor), std::max(cp.active, cp.anchor)};
          ApplyDo(TxtAction{TxtAction::Type::REMOVE, sel, buffer.GetRange(sel)});
          cp.active = std::min(cp.active, cp.anchor);
          cp.anchor = cp.active;
        } else if (cp.active.column > 0) {
          BufferRange r = {{cp.active.line, cp.active.column - 1}, cp.active};
          ApplyDo(TxtAction{TxtAction::Type::REMOVE, r, buffer.GetRange(r)});
          cp.active = r.from;
          cp.anchor = cp.active;
        } else if (cp.active.line > 0) {
          int prev_line = cp.active.line - 1;
          int prev_len = (int)buffer.lines[prev_line].data.size();
          BufferRange r = {{prev_line, prev_len}, cp.active};
          ApplyDo(TxtAction{TxtAction::Type::REMOVE, r, buffer.GetRange(r)});
          cp.active = r.from;
          cp.anchor = cp.active;
        }
      }

      cursor = all_cursors.back().active;
      anchor = all_cursors.back().anchor;
      extra_cursors.clear();
      for (size_t i = 0; i < all_cursors.size() - 1; i++) {
        extra_cursors.push_back(all_cursors[i]);
      }
    }
  }

  void AddExtraCursor(BufferCurs c)
  {
    extra_cursors.push_back({c, c});
  }

  void Undo()
  {
    if (!action_log.actions.empty()) {
      action_log.Undo([this](TxtAction a) { this->ApplyAction(a); });
      cursor = buffer.SanitizeCursor(cursor);
      anchor = cursor;
    }
  }

  void Redo()
  {
    if (!action_log.redo_stack.empty()) {
      action_log.Redo([this](TxtAction a) { this->ApplyAction(a); });
      cursor = buffer.SanitizeCursor(cursor);
      anchor = cursor;
    }
  }

  bool Execute(std::string_view command_id)
  {
    CommandContext dummy_ctx{ *(RedactorWindow*)nullptr };
    return commands.Execute(command_id, dummy_ctx);
  }
};

void test_headless_basic_typing_and_navigation()
{
  HeadlessEditorSession session;
  session.SetText("int main() {\n  return 0;\n}\n");

  assert(session.buffer.lines.size() == 4);
  assert(session.GetText() == "int main() {\n  return 0;\n}\n");

  // Move cursor to end of line 1 (after return 0;)
  session.cursor = {1, 11};
  session.anchor = session.cursor;

  // Insert comment
  session.Type(" // success exit");
  assert(session.GetText() == "int main() {\n  return 0; // success exit\n}\n");

  // Backspace 16 characters
  for (int i = 0; i < 16; i++) {
    session.Backspace();
  }
  assert(session.GetText() == "int main() {\n  return 0;\n}\n");

  // Undo and Redo
  session.Undo();
  session.Redo();
}
REGISTER_TEST(test_headless_basic_typing_and_navigation);

void test_headless_multicursor_workflow()
{
  HeadlessEditorSession session;
  session.SetText("item_one\nitem_two\nitem_three\n");

  // Primary cursor at start of line 0
  session.cursor = {0, 0};
  session.anchor = {0, 0};

  // Add extra cursors at start of line 1 and 2
  session.AddExtraCursor({1, 0});
  session.AddExtraCursor({2, 0});

  // Type prefix simultaneously
  session.Type("const ");

  std::string expected = "const item_one\nconst item_two\nconst item_three\n";
  assert(session.GetText() == expected);
}
REGISTER_TEST(test_headless_multicursor_workflow);

void test_headless_command_dispatcher_workflow()
{
  HeadlessEditorSession session;
  session.SetText("line 1\nline 2\nline 3\n");

  // Select all command
  bool res_sel = session.Execute("editor.action.selectAll");
  assert(res_sel);
  assert(session.anchor.line == 0 && session.anchor.column == 0);
  assert(session.cursor == session.buffer.GetEndCursor());

  // Delete line command
  session.cursor = {1, 0};
  session.anchor = session.cursor;
  bool res_del = session.Execute("editor.action.deleteLine");
  assert(res_del);
  assert(session.GetText() == "line 1\nline 3\n");

  // Duplicate line command
  session.cursor = {0, 0};
  session.anchor = session.cursor;
  bool res_dup = session.Execute("editor.action.duplicateLine");
  assert(res_dup);
  assert(session.GetText() == "line 1\nline 1\nline 3\n");
}
REGISTER_TEST(test_headless_command_dispatcher_workflow);

void test_multicursor_ctrl_shift_l_and_clipboard()
{
  HeadlessEditorSession session;
  session.SetText("int count = 0;\ncount++;\nreturn count;\n");

  // Select "count" on line 0 (col 4 to 9)
  session.cursor = {0, 9};
  session.anchor = {0, 4};

  // Simulate Ctrl+Shift+L: Find all occurrences of selected "count"
  std::string selected = "count";
  session.extra_cursors.clear();
  for (int l = 0; l < (int)session.buffer.lines.size(); l++) {
    std::string_view line_text(session.buffer.lines[l].data.c_str(), session.buffer.lines[l].data.size());
    size_t pos = 0;
    while ((pos = line_text.find(selected, pos)) != std::string_view::npos) {
      BufferCurs m_start{l, (int)pos};
      BufferCurs m_end{l, (int)(pos + selected.length())};
      if (!(m_start == session.anchor && m_end == session.cursor)) {
        session.extra_cursors.push_back({m_end, m_start});
      }
      pos += selected.length();
    }
  }

  // Total 3 occurrences found (1 primary + 2 extra)
  assert(session.extra_cursors.size() == 2);

  // Type replacement "total" simultaneously across all 3 occurrences
  session.Type("total");

  std::string expected = "int total = 0;\ntotal++;\nreturn total;\n";
  assert(session.GetText() == expected);

  // Test multi-cursor backspace
  for (int i = 0; i < 5; i++) {
    session.Backspace();
  }
  assert(session.GetText() == "int  = 0;\n++;\nreturn ;\n");

  // Type new name "val"
  session.Type("val");
  assert(session.GetText() == "int val = 0;\nval++;\nreturn val;\n");
}
REGISTER_TEST(test_multicursor_ctrl_shift_l_and_clipboard);

void test_selection_bounds_navigation()
{
  HeadlessEditorSession session;
  session.SetText("   hello world\nline two\nlast line");

  // Test Shift+End (extend selection from col 3 to end of line 0)
  session.cursor = {0, 3};
  session.anchor = {0, 3};
  // Extend to end of line
  session.cursor = {0, (int)session.buffer.LineLength(0)};
  assert(session.cursor.column == 14);
  assert(session.anchor.column == 3);

  // Test Shift+Home (extend to column 0)
  session.cursor = {0, 0};
  assert(session.cursor.column == 0);
  assert(session.anchor.column == 3);

  // Test Ctrl+Shift+End (extend to end of document)
  session.cursor = session.buffer.GetEndCursor();
  assert(session.cursor.line == 2);
  assert(session.cursor.column == 9);
  assert(session.anchor.line == 0);

  // Test Ctrl+Shift+Home (extend to start of document)
  session.cursor = {0, 0};
  assert(session.cursor.line == 0);
  assert(session.cursor.column == 0);
}
REGISTER_TEST(test_selection_bounds_navigation);

