// Opening a file and saving it unchanged must write back the same bytes, and
// a save must keep what surrounds the file: its mode, a symlink to it, and,
// when it fails, the file as it was.
#include "test_common.hpp"
#include "TextEngine/Editor.hpp"
#include "Ext/ExtensionRegistry.hpp"
#include "Ext/HighlightScopes.hpp"
#include "Gfx/ResourcePack.hpp"
#include "Services/LspService.hpp"
#include "Basics/FS.hpp"
#include <cassert>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace fs = std::filesystem;

namespace {

struct EditorDeps
{
  LspService lsp{std::vector<LspLaunch>{}};
  HighlightScopes hl;
  ResourcePack res;
  ExtensionRegistry registry;
};

void _Write(const fs::path &path, std::string_view bytes)
{
  std::ofstream out(path, std::ios::binary);
  out << bytes;
}

std::string _Read(const fs::path &path)
{
  std::ifstream in(path, std::ios::binary);
  std::stringstream ss;
  ss << in.rdbuf();
  return ss.str();
}

// Opens `path` from disk, saves it untouched, and returns what's on disk.
std::string _OpenAndSave(EditorDeps &d, const fs::path &path)
{
  Editor ed(d.lsp, d.hl, d.res, d.registry, path.string());
  assert(!ed.IsHex() && ed.Save());
  return _Read(path);
}

} // namespace

void test_save_round_trips_bytes()
{
  EditorDeps d;
  fs::path dir = TestTempDir("save_fidelity");
  struct Case { const char *name; std::string bytes; };
  Case cases[] = {
    {"lf", "a\nb\n"},
    {"no final newline", "a\nb"},
    {"crlf", "a\r\nb\r\n"},
    {"crlf no final newline", "a\r\nb"},
    {"mixed crlf and lf", "a\r\nb\nc\r\n\nd"},
    {"cr", "a\rb\r"},
    {"bom", "\xEF\xBB\xBF" "a\nb\n"},
    {"tabs and trailing space", "\tx  \n\t\ty\t\n"},
    {"blank lines", "\n\n\na\n\n"},
    {"empty", ""},
  };
  // Not here: bytes that aren't UTF-8 or a NUL open in the hex view, which
  // saves bytes as they are.
  int failures = 0;
  for (const Case &c : cases) {
    fs::path path = dir / "file.txt";
    _Write(path, c.bytes);
    std::string saved = _OpenAndSave(d, path);
    if (saved != c.bytes) {
      printf("  round trip changed: %s (%zu -> %zu bytes)\n", c.name, c.bytes.size(), saved.size());
      failures++;
    }
  }
  assert(failures == 0);
}
REGISTER_TEST(test_save_round_trips_bytes);

// An edit keeps the untouched lines' own endings; a new line gets the file's.
void test_save_mixed_endings_after_edit()
{
  EditorDeps d;
  fs::path path = TestTempDir("save_mixed_edit") / "file.txt";
  _Write(path, "a\r\nb\nc\r\n");
  {
    Editor ed(d.lsp, d.hl, d.res, d.registry, path.string());
    ed.buffer.Insert({0, 1}, "X\nnew");
    assert(ed.Save());
  }
  assert(_Read(path) == "aX\r\nnew\r\nb\nc\r\n");
}
REGISTER_TEST(test_save_mixed_endings_after_edit);

void test_save_keeps_mode_and_symlink()
{
  EditorDeps d;
  fs::path dir = TestTempDir("save_surroundings");
  fs::path script = dir / "run.sh";
  _Write(script, "#!/bin/sh\necho hi\n");
  fs::permissions(script, fs::perms::owner_all | fs::perms::group_read | fs::perms::group_exec);
  {
    Editor ed(d.lsp, d.hl, d.res, d.registry, script.string());
    ed.buffer.Insert({1, 0}, "# edited\n");
    assert(ed.Save());
  }
  assert(_Read(script) == "#!/bin/sh\n# edited\necho hi\n");
  assert(fs::status(script).permissions() == (fs::perms::owner_all | fs::perms::group_read | fs::perms::group_exec));

  // Saving through a link writes the file it points to and keeps the link.
  fs::path link = dir / "link.sh";
  fs::create_symlink(script, link);
  {
    Editor ed(d.lsp, d.hl, d.res, d.registry, link.string());
    ed.buffer.Insert(ed.buffer.GetEndCursor(), "echo bye\n");
    assert(ed.Save());
  }
  assert(fs::is_symlink(link));
  assert(_Read(script) == "#!/bin/sh\n# edited\necho hi\necho bye\n");
  // No temporary files left beside it.
  for (const auto &entry : fs::directory_iterator(dir)) {
    assert(entry.path().filename().string().find(".tmp") == std::string::npos);
  }
}
REGISTER_TEST(test_save_keeps_mode_and_symlink);

void test_save_failure_keeps_file_and_dirty()
{
  EditorDeps d;
  fs::path dir = TestTempDir("save_failure");
  fs::path path = dir / "notes.txt";
  _Write(path, "original\n");
  Editor ed(d.lsp, d.hl, d.res, d.registry, path.string());
  ed.buffer.Insert({0, 0}, "new ");
  ed.is_dirty = true;

  // The directory can't take the temporary file: the save fails cleanly.
  fs::permissions(dir, fs::perms::owner_read | fs::perms::owner_exec);
  bool saved = ed.Save();
  fs::permissions(dir, fs::perms::owner_all);
  if (saved) {
    printf("  (skipping: running as root, the directory stayed writable)\n");
    return;
  }
  assert(ed.is_dirty);                      // the edit is still unsaved, not lost
  assert(_Read(path) == "original\n");
  for (const auto &entry : fs::directory_iterator(dir)) assert(entry.path().filename() == "notes.txt");
}
REGISTER_TEST(test_save_failure_keeps_file_and_dirty);
