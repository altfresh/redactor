#include "test_common.hpp"
#include "TextEngine/DiskSync.hpp"
#include "TextEngine/Editor.hpp"
#include "Ext/ExtensionRegistry.hpp"
#include "Ext/HighlightScopes.hpp"
#include "Gfx/ResourcePack.hpp"
#include "Services/LspService.hpp"
#include <cassert>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

namespace fs = std::filesystem;

static const FS::FileStamp STAMP_A = {.mtime = 1000, .size = 10};
static const FS::FileStamp STAMP_B = {.mtime = 2000, .size = 10};

void test_disk_sync_decide_unchanged()
{
  DiskRecord rec = {.stamp = STAMP_A, .hash = 7};
  // Same stamp: nothing to read, whatever the buffer holds.
  assert(DiskSyncDecide(rec, {.stamp = STAMP_A}, false) == DiskAction::NONE);
  assert(DiskSyncDecide(rec, {.stamp = STAMP_A}, true) == DiskAction::NONE);
  // Never there, still not there.
  assert(DiskSyncDecide({}, {}, false) == DiskAction::NONE);
  assert(DiskSyncDecide({}, {}, true) == DiskAction::NONE);
}
REGISTER_TEST(test_disk_sync_decide_unchanged);

void test_disk_sync_decide_changed_stamp()
{
  DiskRecord rec = {.stamp = STAMP_A, .hash = 7};
  // A new stamp: the bytes decide.
  assert(DiskSyncDecide(rec, {.stamp = STAMP_B}, false) == DiskAction::READ);
  assert(DiskSyncDecide(rec, {.stamp = STAMP_B}, true) == DiskAction::READ);
  // Touched: same bytes.
  assert(DiskSyncDecide(rec, {.stamp = STAMP_B, .hash = 7}, false) == DiskAction::RECORD);
  assert(DiskSyncDecide(rec, {.stamp = STAMP_B, .hash = 7}, true) == DiskAction::RECORD);
  // Different bytes.
  assert(DiskSyncDecide(rec, {.stamp = STAMP_B, .hash = 8}, false) == DiskAction::RELOAD);
  assert(DiskSyncDecide(rec, {.stamp = STAMP_B, .hash = 8}, true) == DiskAction::CONFLICT);
  // ...that are the unsaved text itself.
  assert(DiskSyncDecide(rec, {.stamp = STAMP_B, .hash = 8, .matches_buffer = true}, true) == DiskAction::ADOPT);
}
REGISTER_TEST(test_disk_sync_decide_changed_stamp);

void test_disk_sync_decide_racy_stamp()
{
  // Recorded right after a write: an equal stamp may hide a second write.
  DiskRecord rec = {.stamp = STAMP_A, .hash = 7, .racy = true};
  assert(DiskSyncDecide(rec, {.stamp = STAMP_A}, false) == DiskAction::READ);
  assert(DiskSyncDecide(rec, {.stamp = STAMP_A, .hash = 7}, false) == DiskAction::RECORD);
  assert(DiskSyncDecide(rec, {.stamp = STAMP_A, .hash = 8}, false) == DiskAction::RELOAD);
  assert(DiskSyncDecide(rec, {.stamp = STAMP_A, .hash = 8}, true) == DiskAction::CONFLICT);

  assert(DiskStampRacy({.mtime = 10'000'000'000}, 10'500'000'000));
  assert(!DiskStampRacy({.mtime = 10'000'000'000}, 10'000'000'000 + DISK_RACY_NS + 1));
}
REGISTER_TEST(test_disk_sync_decide_racy_stamp);

// A version already flagged (a conflict, or text that wouldn't load) isn't
// read again while its stamp stays; a new write is.
void test_disk_sync_decide_seen_version()
{
  DiskRecord rec = {.stamp = STAMP_A, .hash = 7, .seen_stamp = STAMP_B, .seen_hash = 8};
  assert(DiskSyncDecide(rec, {.stamp = STAMP_B}, true) == DiskAction::NONE);
  assert(DiskSyncDecide(rec, {.stamp = STAMP_B}, false) == DiskAction::NONE);

  // Another write: decided afresh.
  FS::FileStamp stamp_c = {.mtime = 3000, .size = 10};
  assert(DiskSyncDecide(rec, {.stamp = stamp_c}, true) == DiskAction::READ);
  assert(DiskSyncDecide(rec, {.stamp = stamp_c, .hash = 9}, true) == DiskAction::CONFLICT);
  // ...rewritten as the flagged version was: nothing new.
  assert(DiskSyncDecide(rec, {.stamp = stamp_c, .hash = 8}, true) == DiskAction::SEEN);
  // ...or as the recorded one: settled.
  assert(DiskSyncDecide(rec, {.stamp = stamp_c, .hash = 7}, true) == DiskAction::RECORD);

  // Flagged right after the write: an equal stamp may hide a second one.
  rec.seen_racy = true;
  assert(DiskSyncDecide(rec, {.stamp = STAMP_B}, true) == DiskAction::READ);
  assert(DiskSyncDecide(rec, {.stamp = STAMP_B, .hash = 8}, true) == DiskAction::SEEN);
  assert(DiskSyncDecide(rec, {.stamp = STAMP_B, .hash = 9}, true) == DiskAction::CONFLICT);
}
REGISTER_TEST(test_disk_sync_decide_seen_version);

void test_disk_sync_decide_deleted_and_created()
{
  DiskRecord rec = {.stamp = STAMP_A, .hash = 7};
  assert(DiskSyncDecide(rec, {}, false) == DiskAction::DELETED);
  assert(DiskSyncDecide(rec, {}, true) == DiskAction::DELETED);

  // A file appearing where there was none: whatever its bytes, they're news
  // (the recorded hash means nothing without a file).
  DiskRecord none = {.hash = 7};
  assert(DiskSyncDecide(none, {.stamp = STAMP_B}, false) == DiskAction::READ);
  assert(DiskSyncDecide(none, {.stamp = STAMP_B, .hash = 7}, false) == DiskAction::RELOAD);
  assert(DiskSyncDecide(none, {.stamp = STAMP_B, .hash = 7}, true) == DiskAction::CONFLICT);
  assert(DiskSyncDecide(none, {.stamp = STAMP_B, .hash = 7, .matches_buffer = true}, true) == DiskAction::ADOPT);
}
REGISTER_TEST(test_disk_sync_decide_deleted_and_created);

// --- Editors against a real file ---

static std::string _Read(const fs::path &path)
{
  std::ifstream in(path, std::ios::binary);
  std::stringstream ss;
  ss << in.rdbuf();
  return ss.str();
}

static void _Write(const fs::path &path, const std::string &text)
{
  std::ofstream(path, std::ios::binary | std::ios::trunc) << text;
}

static std::string _Text(Editor &ed)
{
  return ed.buffer.GetRange(ed.buffer.GetWholeRange());
}

struct DiskSyncFixture
{
  fs::path dir;
  fs::path file;
  LspService lsp{{}};
  HighlightScopes hl;
  ResourcePack res;
  ExtensionRegistry registry;

  DiskSyncFixture(const char *name, const std::string &text)
  {
    this->dir = fs::temp_directory_path() / ("redactor disk sync " + std::string(name));
    fs::remove_all(this->dir);
    fs::create_directories(this->dir);
    this->file = this->dir / "a.txt";
    _Write(this->file, text);
  }
  ~DiskSyncFixture() { fs::remove_all(this->dir); }
};

// No unsaved changes: the tab takes what was written, even at the same size
// in the same clock tick, keeping the cursor's place; one undo brings back
// the text before.
void test_disk_sync_clean_buffer_reloads()
{
  DiskSyncFixture fx("clean", "one\ntwo\nthree\nfour\n");
  Editor ed(fx.lsp, fx.hl, fx.res, fx.registry, fx.file.string());
  ed.cursor_a = ed.cursor_b = {3, 2};

  _Write(fx.file, "ONE\nTWO\nthree\nfour\n"); // same size
  assert(ed.CheckDisk() == DiskAction::RELOAD);
  assert(_Text(ed) == "ONE\nTWO\nthree\nfour\n");
  assert(!ed.is_dirty);
  assert(ed.disk_notice == Editor::DiskNotice::NONE);
  assert(ed.cursor_a.line == 3 && ed.cursor_a.column == 2);

  _Write(fx.file, "zero\nONE\nTWO\nthree\nfour\n"); // a line above the cursor
  assert(ed.CheckDisk() == DiskAction::RELOAD);
  assert(ed.cursor_a.line == 4 && ed.cursor_a.column == 2);

  ed.Undo();
  assert(_Text(ed) == "ONE\nTWO\nthree\nfour\n");
  ed.Undo();
  assert(_Text(ed) == "one\ntwo\nthree\nfour\n");
  assert(ed.is_dirty); // differs from the disk now
}
REGISTER_TEST(test_disk_sync_clean_buffer_reloads);

// The reload edits only the lines between the common first and last ones:
// whatever the two texts, it ends at the disk's, and undoes back.
void test_disk_sync_reload_edits_any_texts()
{
  const char *texts[] = {
    "", "\n", "a", "a\n", "a\nb", "a\nb\n", "a\nb\nc\n", "x\na\nb\nc\n", "a\nb\nc\nx\n",
    "a\nx\nc\n", "a\nb\nc", "a\n\n\nb\n", "b\nc\n", "a\nc\n", "\ta\n  b\n",
  };
  for (const char *before : texts) {
    for (const char *after : texts) {
      DiskSyncFixture fx("any", before);
      Editor ed(fx.lsp, fx.hl, fx.res, fx.registry, fx.file.string());
      assert(_Text(ed) == before);
      _Write(fx.file, after);
      ed.ReloadFromFile();
      assert(_Text(ed) == after);
      assert(!ed.is_dirty);
      if (std::string(before) != after) {
        ed.Undo();
        assert(_Text(ed) == before);
      }
    }
  }
}
REGISTER_TEST(test_disk_sync_reload_edits_any_texts);

// Unsaved changes: the buffer is left alone and flagged; saving would
// overwrite the other version until "Keep mine" says it was seen.
void test_disk_sync_dirty_buffer_conflicts()
{
  DiskSyncFixture fx("dirty", "hello\n");
  Editor ed(fx.lsp, fx.hl, fx.res, fx.registry, fx.file.string());
  ed.cursor_a = ed.cursor_b = {0, 5};
  ed.Insert(" mine");
  assert(ed.is_dirty);

  _Write(fx.file, "hello agent\n");
  assert(ed.CheckDisk() == DiskAction::CONFLICT);
  assert(_Text(ed) == "hello mine\n");
  assert(ed.is_dirty);
  assert(ed.disk_notice == Editor::DiskNotice::CHANGED);
  assert(ed.SaveWouldOverwrite());
  // Asking again finds nothing new (and, once the stamp isn't racy, doesn't
  // read the file); another write is a conflict again.
  DiskAction again = ed.CheckDisk();
  assert(again == DiskAction::SEEN || again == DiskAction::NONE);
  assert(ed.disk.seen_stamp.has_value());
  assert(_Text(ed) == "hello mine\n");
  assert(ed.SaveWouldOverwrite()); // flagged isn't settled
  _Write(fx.file, "hello agent, again\n");
  assert(ed.CheckDisk() == DiskAction::CONFLICT);
  assert(ed.disk_notice == Editor::DiskNotice::CHANGED);

  ed.KeepMine();
  assert(ed.disk_notice == Editor::DiskNotice::NONE);
  assert(!ed.SaveWouldOverwrite());
  assert(ed.CheckDisk() != DiskAction::CONFLICT);
  assert(ed.disk_notice == Editor::DiskNotice::NONE);
  assert(ed.Save());
  assert(_Read(fx.file) == "hello mine\n");
  assert(ed.CheckDisk() == DiskAction::NONE || ed.CheckDisk() == DiskAction::RECORD);
}
REGISTER_TEST(test_disk_sync_dirty_buffer_conflicts);

// A clean buffer whose file changed but wasn't looked at yet: a save would
// put the old text back over the new.
void test_disk_sync_save_over_unseen_change()
{
  DiskSyncFixture fx("unseen", "old\n");
  Editor ed(fx.lsp, fx.hl, fx.res, fx.registry, fx.file.string());
  _Write(fx.file, "new\n");
  assert(ed.SaveWouldOverwrite());
}
REGISTER_TEST(test_disk_sync_save_over_unseen_change);

// Our own saves, and rewrites of the same bytes, aren't changes.
void test_disk_sync_own_save_and_touch()
{
  DiskSyncFixture fx("own", "a\n");
  Editor ed(fx.lsp, fx.hl, fx.res, fx.registry, fx.file.string());
  ed.Insert("x");
  assert(ed.Save());
  DiskAction after_save = ed.CheckDisk();
  assert(after_save == DiskAction::NONE || after_save == DiskAction::RECORD);
  assert(!ed.SaveWouldOverwrite());

  ed.Insert("y");
  std::string on_disk = _Read(fx.file);
  _Write(fx.file, on_disk); // touched
  DiskAction after_touch = ed.CheckDisk();
  assert(after_touch == DiskAction::NONE || after_touch == DiskAction::RECORD);
  assert(ed.is_dirty);
  assert(ed.disk_notice == Editor::DiskNotice::NONE);
}
REGISTER_TEST(test_disk_sync_own_save_and_touch);

// Unsaved changes that someone else wrote out as they are: nothing unsaved.
void test_disk_sync_disk_matches_unsaved_text()
{
  DiskSyncFixture fx("adopt", "a\n");
  Editor ed(fx.lsp, fx.hl, fx.res, fx.registry, fx.file.string());
  ed.Insert("b");
  _Write(fx.file, _Text(ed));
  assert(ed.CheckDisk() == DiskAction::ADOPT);
  assert(!ed.is_dirty);
  assert(ed.disk_notice == Editor::DiskNotice::NONE);
}
REGISTER_TEST(test_disk_sync_disk_matches_unsaved_text);

// A deleted file keeps its tab and text, flagged; saving writes it back.
void test_disk_sync_deleted_file()
{
  DiskSyncFixture fx("deleted", "keep me\n");
  Editor ed(fx.lsp, fx.hl, fx.res, fx.registry, fx.file.string());
  fs::remove(fx.file);
  assert(ed.CheckDisk() == DiskAction::DELETED);
  assert(_Text(ed) == "keep me\n");
  assert(ed.disk_notice == Editor::DiskNotice::DELETED);
  assert(!ed.SaveWouldOverwrite()); // nothing there to overwrite
  assert(ed.Save());
  assert(_Read(fx.file) == "keep me\n");
  assert(ed.disk_notice == Editor::DiskNotice::NONE);

  // Dismissed ("Keep mine"): not flagged again while it stays gone.
  fs::remove(fx.file);
  assert(ed.CheckDisk() == DiskAction::DELETED);
  ed.KeepMine();
  assert(ed.disk_notice == Editor::DiskNotice::NONE);
  assert(ed.CheckDisk() == DiskAction::NONE);
  assert(ed.disk_notice == Editor::DiskNotice::NONE);
}
REGISTER_TEST(test_disk_sync_deleted_file);

// The user's version of an agent's edit put back over it (an ACP edit the
// user changed before allowing it): a clean tab takes it and saves; unsaved
// changes are never written over: only the file gets it, and the tab sees
// that as any other write from outside.
void test_disk_sync_replace_file_text()
{
  {
    DiskSyncFixture fx("replace clean", "one\ntwo\n");
    Editor ed(fx.lsp, fx.hl, fx.res, fx.registry, fx.file.string());
    _Write(fx.file, "one\nagent\n"); // the agent's own edit
    assert(ed.ReplaceFileText("one\nmine\n"));
    assert(_Text(ed) == "one\nmine\n");
    assert(!ed.is_dirty);
    assert(_Read(fx.file) == "one\nmine\n");
    assert(ed.disk_notice == Editor::DiskNotice::NONE);
  }
  {
    // Every hunk rejected: the file goes back to what the tab was opened
    // from, and the unsaved text stays, with nothing to settle.
    DiskSyncFixture fx("replace dirty", "one\ntwo\n");
    Editor ed(fx.lsp, fx.hl, fx.res, fx.registry, fx.file.string());
    ed.cursor_a = ed.cursor_b = {1, 3};
    ed.Insert(" UNSAVED");
    _Write(fx.file, "one\nagent\n");
    assert(ed.ReplaceFileText("one\ntwo\n"));
    assert(_Text(ed) == "one\ntwo UNSAVED\n");
    assert(ed.is_dirty);
    assert(_Read(fx.file) == "one\ntwo\n");
    assert(ed.disk_notice == Editor::DiskNotice::NONE);
    assert(!ed.SaveWouldOverwrite());
  }
  {
    // Some hunks kept: the file differs from what the tab has, so it's flagged.
    DiskSyncFixture fx("replace dirty partial", "one\ntwo\n");
    Editor ed(fx.lsp, fx.hl, fx.res, fx.registry, fx.file.string());
    ed.cursor_a = ed.cursor_b = {1, 3};
    ed.Insert(" UNSAVED");
    _Write(fx.file, "one\nagent\n");
    assert(ed.ReplaceFileText("one\nmine\n"));
    assert(_Text(ed) == "one\ntwo UNSAVED\n");
    assert(ed.is_dirty);
    assert(_Read(fx.file) == "one\nmine\n");
    assert(ed.disk_notice == Editor::DiskNotice::CHANGED);
    assert(ed.SaveWouldOverwrite());
  }
}
REGISTER_TEST(test_disk_sync_replace_file_text);

// Tabs that aren't a file on disk are never checked.
void test_disk_sync_skips_non_files()
{
  LspService lsp({});
  HighlightScopes hl;
  ResourcePack res;
  ExtensionRegistry registry;
  Editor scratch(lsp, hl, res, registry);
  assert(!scratch.TracksDisk());
  assert(scratch.CheckDisk() == DiskAction::NONE);
  assert(!scratch.SaveWouldOverwrite());
}
REGISTER_TEST(test_disk_sync_skips_non_files);
