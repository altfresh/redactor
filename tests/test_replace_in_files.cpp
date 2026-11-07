// Replace in Files: the plan, its guards, and applying it to files on disk and
// to files open in an editor (#461).
#include "test_app.hpp"
#include "Redactor/ReplaceInFiles.hpp"
#include <unistd.h>

namespace {

std::string _Read(const std::filesystem::path &p) { return TestApp::ReadFile(p); }

void _Write(const std::filesystem::path &p, const std::string &text)
{
  std::filesystem::create_directories(p.parent_path());
  std::ofstream(p, std::ios::binary) << text;
}

OpenTextFn _NothingOpen()
{
  return [](const std::string &, std::string &, U64 &) { return false; };
}

std::string _Rel(const TestApp &t, const std::string &path)
{
  return std::filesystem::path(path).lexically_relative(t.workspace).generic_string();
}

} // namespace

// The plan covers the files the Search panel searches, in order, with each
// changed line shown before and after.
void test_replace_plan_finds_matches_and_previews_them()
{
  TestApp t({{"a.txt", "Foo foo\nbar\nFOO\n"}, {"sub/b.txt", "nofoo"}, {"c.txt", "bar\n"},
             {".git/x.txt", "foo"}, {"build/y.txt", "foo"}, {"build-asan/z.txt", "foo"}});
  // A binary file, a symlink to a file with a match, and a file with none.
  _Write(t.workspace / "bin.dat", std::string("foo\0foo", 7));
  std::filesystem::create_symlink(t.workspace / "a.txt", t.workspace / "link.txt");

  ReplacePlan plan = BuildReplacePlan(t.workspace.string(), "foo", "bar", _NothingOpen());
  assert(plan.matches == 4 && !plan.truncated);
  assert(plan.files.size() == 2);
  assert(_Rel(t, plan.files[0].path) == "a.txt" && _Rel(t, plan.files[1].path) == "sub/b.txt");

  const FileReplace &a = plan.files[0];
  assert(a.edits.size() == 3 && !a.from_editor);
  assert(a.edits[0].line == 0 && a.edits[0].column == 0 && a.edits[0].length == 3);
  assert(a.edits[1].line == 0 && a.edits[1].column == 4);
  assert(a.edits[2].line == 2 && a.edits[2].column == 0);
  assert(a.preview.size() == 2);
  assert(a.preview[0].line == 1 && a.preview[0].before == "Foo foo" && a.preview[0].after == "bar bar");
  assert(a.preview[1].line == 3 && a.preview[1].before == "FOO" && a.preview[1].after == "bar");
  assert(a.original == "Foo foo\nbar\nFOO\n");

  // Nothing to find, or nowhere to look.
  assert(BuildReplacePlan(t.workspace.string(), "", "x", _NothingOpen()).files.empty());
  assert(BuildReplacePlan(t.workspace.string(), "zzz", "x", _NothingOpen()).files.empty());
  assert(BuildReplacePlan("", "foo", "x", _NothingOpen()).files.empty());
  // One file as the root.
  ReplacePlan one = BuildReplacePlan((t.workspace / "c.txt").string(), "bar", "baz", _NothingOpen());
  assert(one.files.size() == 1 && one.matches == 1);
}
REGISTER_TEST(test_replace_plan_finds_matches_and_previews_them);

// Limits keep a huge replace in check, and say so.
void test_replace_plan_limits()
{
  TestApp t({{"a.txt", "x x x x\n"}, {"b.txt", "x x\n"}, {"c.txt", "x\n"}});
  ReplaceLimits few;
  few.max_matches = 5;
  ReplacePlan plan = BuildReplacePlan(t.workspace.string(), "x", "y", _NothingOpen(), few);
  assert(plan.truncated && plan.matches <= 5 && plan.matches >= 4);
  ReplaceLimits one_file;
  one_file.max_files = 1;
  plan = BuildReplacePlan(t.workspace.string(), "x", "y", _NothingOpen(), one_file);
  assert(plan.truncated && plan.files.size() == 1);
  ReplaceLimits tiny;
  tiny.max_file_bytes = 3;
  plan = BuildReplacePlan(t.workspace.string(), "x", "y", _NothingOpen(), tiny);
  assert(plan.files.size() == 1 && _Rel(t, plan.files[0].path) == "c.txt");  // the others are too big
}
REGISTER_TEST(test_replace_plan_limits);

// Applied to files on disk: the replacement goes in once (even when it holds
// the query), line endings and everything else stay, and a file that changed
// since the preview is left alone and reported.
void test_replace_apply_writes_files_and_guards_changes()
{
  TestApp t({{"a.txt", "foo and foo\n"}, {"dos.txt", "x\r\nfoo\r\nlast foo"}, {"b.txt", "foo\n"}, {"keep.txt", "no match\n"}});
  ReplacePlan plan = BuildReplacePlan(t.workspace.string(), "foo", "foofoo", _NothingOpen());
  assert(plan.files.size() == 3 && plan.matches == 5);

  // b.txt is changed by someone else before the plan is applied.
  _Write(t.workspace / "b.txt", "foo, edited elsewhere\n");
  ReplaceOutcome outcome = ApplyReplacePlan(plan, [](const std::string &) -> Editor * { return nullptr; });
  assert(outcome.files == 2 && outcome.matches == 4);
  assert(outcome.skipped.size() == 1 && _Rel(t, outcome.skipped[0]) == "b.txt");
  assert(_Read(t.workspace / "a.txt") == "foofoo and foofoo\n");
  assert(_Read(t.workspace / "dos.txt") == "x\r\nfoofoo\r\nlast foofoo");
  assert(_Read(t.workspace / "b.txt") == "foo, edited elsewhere\n");
  assert(_Read(t.workspace / "keep.txt") == "no match\n");

  // Replacing with nothing.
  ReplacePlan cut = BuildReplacePlan(t.workspace.string(), "and ", "", _NothingOpen());
  outcome = ApplyReplacePlan(cut, [](const std::string &) -> Editor * { return nullptr; });
  assert(outcome.files == 1 && _Read(t.workspace / "a.txt") == "foofoo foofoo\n");
}
REGISTER_TEST(test_replace_apply_writes_files_and_guards_changes);

// A file open in an editor is planned from its buffer (unsaved text and all),
// changed there as one undo step, and left unsaved; it is not replaced if the
// buffer changed after the preview.
void test_replace_apply_changes_open_editors()
{
  TestApp t({{"a.txt", "foo one\n"}, {"b.txt", "foo two\n"}, {"c.txt", "foo three\n"}}, "a.txt");
  assert(t.FramesUntil([&] { return t.ActiveEditor() != nullptr; }));
  Editor *a = t.ActiveEditor();
  a->ReplaceLines(0, (I32)a->buffer.lines.size(), "foo unsaved\nfoo again\n");  // not on disk
  OpenFile(t.Window(), (t.workspace / "b.txt").string());
  assert(t.FramesUntil([&] { return t.ActiveEditor() && t.ActiveEditor()->file_target.filename == (t.workspace / "b.txt").string(); }));
  Editor *b = t.ActiveEditor();

  auto editor_for = [&](const std::string &path) -> Editor * {
    for (auto &editor : t.app->editor_controller.editors) {
      if (editor->file_target.filename == path) return editor.get();
    }
    return nullptr;
  };
  OpenTextFn open_text = [&](const std::string &path, std::string &text, U64 &revision) {
    Editor *editor = editor_for(path);
    if (!editor) return false;
    text = editor->buffer.GetRange(editor->buffer.GetWholeRange());
    revision = editor->buffer.revision;
    return true;
  };

  ReplacePlan plan = BuildReplacePlan(t.workspace.string(), "foo", "bar", open_text);
  assert(plan.files.size() == 3 && plan.matches == 4);
  assert(plan.files[0].from_editor && plan.files[0].original == "foo unsaved\nfoo again\n");
  assert(plan.files[0].edits.size() == 2 && !plan.files[2].from_editor);

  // b.txt is edited after the preview; a.txt and c.txt are as planned.
  b->cursor_a = b->cursor_b = {0, 0};
  b->Insert("changed ");
  ReplaceOutcome outcome = ApplyReplacePlan(plan, editor_for);
  assert(outcome.files == 2 && outcome.matches == 3);
  assert(outcome.skipped.size() == 1 && _Rel(t, outcome.skipped[0]) == "b.txt");

  // a.txt: in the editor, unsaved, the disk as it was; c.txt: on disk.
  assert(TestApp::Text(*a) == "bar unsaved\nbar again\n");
  assert(a->is_dirty);
  assert(_Read(t.workspace / "a.txt") == "foo one\n");
  assert(_Read(t.workspace / "c.txt") == "bar three\n");
  assert(TestApp::Text(*b) == "changed foo two\n");

  // One undo brings a.txt back.
  OpenFile(t.Window(), (t.workspace / "a.txt").string());
  assert(t.FramesUntil([&] { return t.ActiveEditor() == a; }));
  assert(t.Command("editor.action.undo"));
  assert(TestApp::Text(*a) == "foo unsaved\nfoo again\n");
}
REGISTER_TEST(test_replace_apply_changes_open_editors);

// The Search panel's flow: search a folder, preview the replacement, change
// nothing or apply it; changing the query, folder or replacement drops a
// preview, and a search with nothing to replace says so.
void test_replace_in_files_panel_flow()
{
  TestApp t({{"a.txt", "foo one\nfoo two\n"}, {"sub/b.txt", "a foo\n"}, {"c.txt", "other\n"}});
  RedactorWindow &w = t.Window();
  assert(t.Command("workbench.action.searchInFiles"));
  SearchView &sv = w.search_view;
  auto open_text = [](const std::string &, std::string &, U64 &) { return false; };
  auto editor_for = [](const std::string &) -> Editor * { return nullptr; };
  // The window's search view works on the job pool: wait for the searches and previews to land.
  auto settle = [&] { assert(t.FramesUntil([&] { return !sv.searching && !sv.preview_pending; }, 1000)); };

  // No folder (current-file search): nothing to preview. The command had
  // filled in the project folder.
  assert(sv.path_input.buf == t.workspace.string());
  sv.path_input.buf.clear();
  sv.query_input.buf = "foo";
  sv.replace_input.buf = "bar";
  sv.PreviewReplace(open_text);
  settle();
  assert(!sv.previewing);
  sv.path_input.buf = t.workspace.string();
  sv.Execute(nullptr);
  settle();
  assert(sv.results.size() == 3);

  sv.PreviewReplace(open_text);
  settle();
  assert(sv.previewing && sv.replace_plan.matches == 3 && sv.replace_plan.files.size() == 2);
  t.Frames(2);
  assert(sv.previewing);  // drawn with its inputs unchanged: stays

  // A different replacement, query or folder is a different preview.
  sv.replace_input.buf = "baz";
  t.Frames(2);
  assert(!sv.previewing && sv.replace_plan.files.empty());
  sv.PreviewReplace(open_text);
  settle();
  assert(sv.previewing);
  sv.query_input.buf = "fo";
  t.Frames(2);
  assert(!sv.previewing);

  // Apply: the files change, the search runs again, and the status says what happened.
  sv.query_input.buf = "foo";
  sv.replace_input.buf = "bar";
  sv.Execute(nullptr);
  settle();
  sv.PreviewReplace(open_text);
  settle();
  assert(sv.previewing);
  sv.ApplyReplace(editor_for, nullptr);
  assert(!sv.previewing && sv.results.empty());
  assert(sv.replace_status == "Replaced 3 matches in 2 files.");
  assert(_Read(t.workspace / "a.txt") == "bar one\nbar two\n");
  assert(_Read(t.workspace / "sub" / "b.txt") == "a bar\n");
  assert(_Read(t.workspace / "c.txt") == "other\n");

  // Nothing found: a status, no preview. A new search clears the status.
  sv.query_input.buf = "zzz";
  sv.PreviewReplace(open_text);
  settle();
  assert(!sv.previewing && sv.replace_status == "Nothing to replace.");
  sv.Execute(nullptr);
  settle();
  assert(sv.replace_status.empty());

  // Applying with no preview does nothing.
  sv.ApplyReplace(editor_for, nullptr);
  assert(sv.replace_status.empty());
}
REGISTER_TEST(test_replace_in_files_panel_flow);

// A write that cannot create its temporary file (read-only directory) fails and
// leaves the original byte-identical; ApplyReplacePlan reports it as failed, and
// the files that can be written still are.
void test_replace_write_is_atomic_and_failure_is_reported()
{
  namespace fs = std::filesystem;
  TestApp t({{"ok/a.txt", "foo a\n"}, {"locked/b.txt", "foo b\n"}});
  fs::path locked = t.workspace / "locked";
  const std::string original = "foo b\n";

  ReplacePlan plan = BuildReplacePlan(t.workspace.string(), "foo", "bar", _NothingOpen());
  assert(plan.files.size() == 2);

  fs::permissions(locked, fs::perms::owner_read | fs::perms::owner_exec, fs::perm_options::replace);
  bool can_still_write = ::access(locked.c_str(), W_OK) == 0; // running as root
  if (!can_still_write) {
    std::string text = "new content";
    bool ok = FS::WriteRawFile((locked / "b.txt").string(), {(const U8 *)text.data(), text.size()});
    assert(!ok);
    assert(_Read(locked / "b.txt") == original);

    ReplaceOutcome outcome = ApplyReplacePlan(plan, nullptr);
    assert(outcome.files == 1 && outcome.matches == 1);
    assert(outcome.failed.size() == 1 && _Rel(t, outcome.failed[0]) == "locked/b.txt");
    assert(outcome.skipped.size() == 1);
    assert(_Read(locked / "b.txt") == original);
    assert(_Read(t.workspace / "ok" / "a.txt") == "bar a\n");
  }
  fs::permissions(locked, fs::perms::owner_all, fs::perm_options::replace);

  // Success: content replaced, no temporary files left, permissions kept.
  fs::path target = t.workspace / "ok" / "a.txt";
  fs::permissions(target, fs::perms::owner_read | fs::perms::owner_write | fs::perms::owner_exec,
                  fs::perm_options::replace);
  std::string text = "replaced";
  assert(FS::WriteRawFile(target.string(), {(const U8 *)text.data(), text.size()}));
  assert(_Read(target) == "replaced");
  assert((fs::status(target).permissions() & fs::perms::owner_exec) != fs::perms::none);
  size_t entries = 0;
  for (auto &e : fs::directory_iterator(t.workspace / "ok")) { (void)e; entries++; }
  assert(entries == 1);
}
REGISTER_TEST(test_replace_write_is_atomic_and_failure_is_reported);
