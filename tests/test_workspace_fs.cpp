// What `redactor --serve` reads and writes for a client stays inside the
// workspace, with symlinks planted to lead out and with one swapped back and
// forth while files are read and written through it.
#include "test_common.hpp"
#if !defined(_WIN32) && !defined(__EMSCRIPTEN__)
#include "Basics/WorkspaceFs.hpp"
#include <atomic>
#include <cassert>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <set>
#include <string>
#include <thread>

namespace fs = std::filesystem;

static const char *kSecret = "SECRET-OUTSIDE-WSFS";

namespace {
struct Fixture
{
  fs::path base, ws, outside;
  Fixture(const std::string &name)
  {
    base = fs::weakly_canonical(TestTempDir(name));
    ws = base / "ws";
    outside = base / "outside";
    fs::create_directories(ws / "sub");
    fs::create_directories(outside);
    std::ofstream(ws / "a.txt") << "inside a\n";
    std::ofstream(ws / "sub" / "b.txt") << "inside b\n";
    std::ofstream(outside / "secret.txt") << kSecret;
    fs::create_directory_symlink(outside, ws / "out");                       // folder out
    fs::create_symlink(outside / "secret.txt", ws / "secret_link");          // file out, absolute
    fs::create_symlink("../outside/secret.txt", ws / "rel_secret_link");     // file out, relative
    fs::create_symlink(outside / "new.txt", ws / "dangling");                // to a file not there yet
    fs::create_symlink("../../outside", ws / "sub" / "up");                  // folder out, from below
    fs::create_symlink("a.txt", ws / "a_link");                              // stays inside
    fs::create_symlink(ws / "a.txt", ws / "abs_a_link");                     // absolute, stays inside
    fs::create_directory_symlink(ws / "sub", ws / "abs_sub_link");           // absolute folder, inside
    fs::create_symlink("../a_link", ws / "sub" / "chain");                   // up and through another
    fs::create_symlink(ws / "sub" / ".." / ".." / "outside" / "secret.txt", ws / "abs_dotdot");  // absolute, out by ..
    fs::create_symlink("/proc/self/root" + outside.string(), ws / "magic");  // through /proc
  }
  ~Fixture() { fs::remove_all(base); }
  std::set<std::string> OutsideNow() const
  {
    std::set<std::string> names;
    for (auto &e : fs::recursive_directory_iterator(outside)) {
      std::string body = "<folder or link>";
      if (e.is_regular_file() && !e.is_symlink()) {
        std::ifstream in(e.path());
        body.assign(std::istreambuf_iterator<char>(in), {});
      }
      names.insert(e.path().string() + "=" + body);
    }
    return names;
  }
};

bool Leaks(const std::optional<std::vector<U8>> &data)
{
  return data && std::string(data->begin(), data->end()).find(kSecret) != std::string::npos;
}
}

void test_workspace_fs_relative()
{
  const std::string root = "/w/ws";
  assert(WorkspaceFs::Relative(root, "a.txt") == "a.txt");
  assert(WorkspaceFs::Relative(root, "./sub//b.txt") == "sub/b.txt");
  assert(WorkspaceFs::Relative(root, "sub/../a.txt") == "a.txt");
  assert(WorkspaceFs::Relative(root, ".") == ".");
  assert(WorkspaceFs::Relative(root, "") == ".");
  assert(WorkspaceFs::Relative(root, "sub/") == "sub");
  assert(WorkspaceFs::Relative(root, "/w/ws") == ".");
  assert(WorkspaceFs::Relative(root, "/w/ws/sub/b.txt") == "sub/b.txt");
  assert(!WorkspaceFs::Relative(root, ".."));
  assert(!WorkspaceFs::Relative(root, "../ws2/x"));
  assert(!WorkspaceFs::Relative(root, "sub/../../x"));
  assert(!WorkspaceFs::Relative(root, "/w/ws2/x"));
  assert(!WorkspaceFs::Relative(root, "/etc/passwd"));
  assert(!WorkspaceFs::Relative(root, std::string("a.txt\0/../../x", 14)));
  assert(!WorkspaceFs::Relative("", "a.txt"));
}
REGISTER_TEST(test_workspace_fs_relative);

// Every way out is closed, both with openat2 and with the walk older kernels
// get; what's inside still works (a link inside too, with openat2).
static void CheckEscapes(bool walk)
{
  WorkspaceFs::UseWalkForTesting(walk);
  Fixture fx(walk ? "workspace_fs_escapes_walk" : "workspace_fs_escapes");
  std::string root = fx.ws.string();
  std::set<std::string> before = fx.OutsideNow();
#if defined(__linux__)
  if (!walk) assert(std::string(WorkspaceFs::Method()) == "openat2");
#endif

  std::string outside_abs = (fx.outside / "secret.txt").string();
  for (const char *p : {"out/secret.txt", "secret_link", "rel_secret_link", "sub/up/secret.txt", "magic/secret.txt", "abs_dotdot",
                        "../outside/secret.txt", outside_abs.c_str()}) {
    auto data = WorkspaceFs::ReadFile(root, p);
    if (data) fprintf(stderr, "read through: %s\n", p);
    assert(!data);
    assert(!WorkspaceFs::ReadRange(root, p, 0, 100));
    assert(!WorkspaceFs::FileSize(root, p));
    auto st = WorkspaceFs::StatPath(root, p);
    if (st && st->exists) fprintf(stderr, "stat reached: %s (walk=%d dir=%d link=%d)\n", p, walk, st->is_dir, st->is_symlink);
    assert(!st || !st->exists);
  }
  for (const char *p : {"out", "sub/up", "magic"}) assert(!WorkspaceFs::ListDir(root, p));
  for (const char *p : {"out/new.txt", "dangling", "secret_link", "sub/up/new.txt", "magic/new.txt", "../outside/new.txt"}) {
    std::string body = "written";
    bool wrote = WorkspaceFs::WriteFile(root, p, std::span<const U8>((const U8 *)body.data(), body.size()));
    // A link at the name is replaced, not followed: it is inside.
    if (wrote) assert(std::string(p) == "dangling" || std::string(p) == "secret_link");
  }
  assert(fx.OutsideNow() == before);

  // Inside works.
  auto a = WorkspaceFs::ReadFile(root, "a.txt");
  assert(a && std::string(a->begin(), a->end()) == "inside a\n");
  auto part = WorkspaceFs::ReadRange(root, "sub/b.txt", 7, 100);
  assert(part && std::string(part->begin(), part->end()) == "b\n");
  assert(WorkspaceFs::FileSize(root, (fx.ws / "a.txt").string()) == 9u);
  std::string body = "new body";
  assert(WorkspaceFs::WriteFile(root, "sub/c.txt", std::span<const U8>((const U8 *)body.data(), body.size())));
  assert(WorkspaceFs::ReadFile(root, "sub/c.txt")->size() == body.size());
  assert(!WorkspaceFs::WriteFile(root, "missing/c.txt", std::span<const U8>((const U8 *)body.data(), body.size())));
  auto listing = WorkspaceFs::ListDir(root, ".");
  assert(listing);
  bool saw_sub = false;
  for (const FS::Entry &e : *listing) {
    if (e.path == "sub") saw_sub = e.is_dir && !e.is_symlink;
    if (e.path == "out") assert(e.is_symlink && !e.is_dir);
  }
  assert(saw_sub);
  auto sub = WorkspaceFs::ListDir(root, "sub");
  assert(sub && !sub->empty() && sub->front().path.rfind("sub/", 0) == 0);
  auto st = WorkspaceFs::StatPath(root, "sub");
  assert(st && st->exists && st->is_dir && st->mtime_ms);
  assert(!WorkspaceFs::StatPath(root, "../x"));
  // Links that stay inside work, relative or absolute, chained, in folders.
  for (const char *p : {"a_link", "abs_a_link", "sub/chain", "abs_sub_link/../a.txt"}) {
    auto data = WorkspaceFs::ReadFile(root, p);
    if (!data) fprintf(stderr, "not read: %s (walk=%d)\n", p, walk);
    assert(data && std::string(data->begin(), data->end()) == "inside a\n");
  }
  auto via = WorkspaceFs::ReadFile(root, "abs_sub_link/b.txt");
  assert(via && std::string(via->begin(), via->end()) == "inside b\n");
  auto lst = WorkspaceFs::StatPath(root, "abs_sub_link");
  assert(lst && lst->exists && lst->is_symlink && lst->is_dir);
  auto abs_listing = WorkspaceFs::ListDir(root, "abs_sub_link");
  assert(abs_listing && !abs_listing->empty());
  for (const FS::Entry &e : *listing) {
    if (e.path == "abs_sub_link") assert(e.is_symlink && e.is_dir);
  }
  // Written through a link inside, in place.
  std::string through = "through";
  assert(WorkspaceFs::WriteFile(root, "abs_a_link", std::span<const U8>((const U8 *)through.data(), through.size())));
  assert(fs::is_symlink(fx.ws / "abs_a_link"));
  auto now = WorkspaceFs::ReadFile(root, "a.txt");
  assert(now && std::string(now->begin(), now->end()) == "through");
  WorkspaceFs::UseWalkForTesting(false);
}

void test_workspace_fs_escapes()
{
  CheckEscapes(false);
  CheckEscapes(true);
}
REGISTER_TEST(test_workspace_fs_escapes);

// `swap` flips between a folder inside and a link out while it is read and
// written through: nothing from outside comes back, nothing appears there.
// (A check of the name followed by an open of it loses this race.)
void test_workspace_fs_symlink_race()
{
  for (bool walk : {false, true}) {
    WorkspaceFs::UseWalkForTesting(walk);
    Fixture fx(walk ? "workspace_fs_race_walk" : "workspace_fs_race");
    std::string root = fx.ws.string();
    fs::create_directories(fx.ws / "real");
    std::ofstream(fx.ws / "real" / "secret.txt") << "inside\n";
    // Relative: openat2 refuses absolute links, even ones that point inside.
    fs::create_directory_symlink("real", fx.ws / "swap");
    std::set<std::string> before = fx.OutsideNow();

    std::atomic<bool> stop{false};
    std::thread flipper([&] {
      fs::path link = fx.ws / "swap", tmp = fx.ws / "swap.tmp";
      bool out = false;
      while (!stop) {
        std::error_code ec;
        fs::remove(tmp, ec);
        fs::create_directory_symlink(out ? fx.outside : fs::path("real"), tmp, ec);
        fs::rename(tmp, link, ec);
        out = !out;
      }
    });
    int leaks = 0, reads = 0;
    std::string body = "raced";
    for (int i = 0; i < 4000; i++) {
      auto data = WorkspaceFs::ReadFile(root, "swap/secret.txt");
      if (data) reads++;
      if (Leaks(data)) leaks++;
      WorkspaceFs::WriteFile(root, "swap/new.txt", std::span<const U8>((const U8 *)body.data(), body.size()));
    }
    stop = true;
    flipper.join();
    if (leaks) fprintf(stderr, "leaked %d times\n", leaks);
    assert(leaks == 0);
    assert(fx.OutsideNow() == before);
    assert(reads > 0);  // the inside side was read
  }
  WorkspaceFs::UseWalkForTesting(false);
}
REGISTER_TEST(test_workspace_fs_symlink_race);
// Creating, renaming, copying and removing act on the entry itself and stay
// inside: a link at the name is the link, links on the way may not lead out,
// and the workspace folder itself is never the target.
static void CheckTreeOps(bool walk)
{
  WorkspaceFs::UseWalkForTesting(walk);
  Fixture fx(walk ? "workspace_fs_tree_ops_walk" : "workspace_fs_tree_ops");
  std::string root = fx.ws.string();
  std::set<std::string> before = fx.OutsideNow();
  auto fails = [&](const std::string &err, const char *what) {
    if (err.empty()) fprintf(stderr, "allowed: %s (walk=%d)\n", what, walk);
    assert(!err.empty());
  };

  // Through a link out, or out by name: refused.
  for (const char *p : {"out/new", "sub/up/new", "magic/new", "../outside/new"}) fails(WorkspaceFs::CreateDir(root, p), p);
  fails(WorkspaceFs::Rename(root, "a.txt", "out/a.txt"), "rename into a link out");
  fails(WorkspaceFs::Rename(root, "out/secret.txt", "stolen.txt"), "rename out of a link out");
  fails(WorkspaceFs::CopyKeepingLinks(root, "out/secret.txt", "stolen.txt"), "copy through a link out");
  fails(WorkspaceFs::CopyKeepingLinks(root, "a.txt", "sub/up/a.txt"), "copy into a link out");
  fails(WorkspaceFs::Remove(root, "out/secret.txt"), "remove through a link out");
  fails(WorkspaceFs::Remove(root, "sub/up/secret.txt"), "remove through a link out, below");
  for (const char *p : {".", "", "sub/..", "/"}) fails(WorkspaceFs::Remove(root, p), p);
  fails(WorkspaceFs::Remove(root, root), "the root by its full path");
  assert(!WorkspaceFs::EntryExists(root, "../outside/secret.txt"));
  assert(WorkspaceFs::EntryExists(root, "dangling") == true);  // the link is there
  assert(WorkspaceFs::EntryExists(root, "out/secret.txt") == false);
  assert(fx.OutsideNow() == before);

  // Inside: works.
  assert(WorkspaceFs::CreateDir(root, "made").empty());
  assert(fs::is_directory(fx.ws / "made"));
  fails(WorkspaceFs::CreateDir(root, "made"), "create twice");
  assert(WorkspaceFs::Rename(root, "sub/b.txt", "made/b.txt").empty());
  assert(fs::exists(fx.ws / "made" / "b.txt") && !fs::exists(fx.ws / "sub" / "b.txt"));
  fails(WorkspaceFs::Rename(root, "a.txt", "made/b.txt"), "rename over an entry");
  assert(fs::exists(fx.ws / "a.txt"));
  // A folder with a link out inside it: copied with the link as a link.
  fs::create_directory_symlink(fx.outside, fx.ws / "made" / "inner_out");
  assert(WorkspaceFs::CopyKeepingLinks(root, "made", "copy").empty());
  assert(fs::exists(fx.ws / "copy" / "b.txt") && fs::is_symlink(fx.ws / "copy" / "inner_out"));
  fails(WorkspaceFs::CopyKeepingLinks(root, "made", "made/again"), "copy into itself");
  fails(WorkspaceFs::CopyKeepingLinks(root, "made", "copy"), "copy over an entry");
  // A link at the name is the link: copied, renamed and removed as one.
  assert(WorkspaceFs::CopyKeepingLinks(root, "out", "out_copy").empty());
  assert(fs::is_symlink(fx.ws / "out_copy"));
  assert(WorkspaceFs::Rename(root, "out_copy", "out_moved").empty());
  assert(fs::is_symlink(fx.ws / "out_moved"));
  assert(WorkspaceFs::Remove(root, "out_moved").empty());
  assert(WorkspaceFs::Remove(root, "dangling").empty());
  assert(!fs::is_symlink(fx.ws / "dangling") && !fs::exists(fx.ws / "out_moved"));
  // A folder with a link out inside: removed, the link with it, not what it leads to.
  assert(WorkspaceFs::Remove(root, "copy").empty());
  assert(WorkspaceFs::Remove(root, "made").empty());
  assert(!fs::exists(fx.ws / "copy") && !fs::exists(fx.ws / "made"));
  assert(fx.OutsideNow() == before);
  WorkspaceFs::UseWalkForTesting(false);
}

void test_workspace_fs_tree_ops()
{
  CheckTreeOps(false);
  CheckTreeOps(true);
}
REGISTER_TEST(test_workspace_fs_tree_ops);

// The same against a real folder that steps aside for a link out after the
// path was checked: `swap` while entries in it are made, renamed, copied and
// removed, and `tree/sub` while `tree` is removed. Nothing outside changes.
// (Checking by name and then acting by name deletes outside files here.)
static void FlipDirAndLink(const fs::path &dir, const fs::path &out, std::atomic<bool> &stop)
{
  fs::path hidden = dir;
  hidden += ".hidden";
  while (!stop) {
    std::error_code ec;
    fs::rename(dir, hidden, ec);
    if (ec) continue;
    fs::create_directory_symlink(out, dir, ec);
    fs::remove(dir, ec);
    fs::rename(hidden, dir, ec);
  }
  std::error_code ec;
  if (fs::is_symlink(fs::symlink_status(dir, ec))) fs::remove(dir, ec);
  if (fs::is_directory(hidden, ec) && !fs::exists(fs::symlink_status(dir, ec))) fs::rename(hidden, dir, ec);
}

void test_workspace_fs_tree_ops_race()
{
  for (bool walk : {false, true}) {
    WorkspaceFs::UseWalkForTesting(walk);
    Fixture fx(walk ? "workspace_fs_tree_race_walk" : "workspace_fs_tree_race");
    std::string root = fx.ws.string();
    std::ofstream(fx.outside / "victim.txt") << "keep";
    fs::create_directories(fx.outside / "victim_dir");
    std::ofstream(fx.outside / "victim_dir" / "f.txt") << "keep";
    fs::create_directories(fx.ws / "swap");
    std::set<std::string> before = fx.OutsideNow();

    std::atomic<bool> stop{false};
    std::thread flipper(FlipDirAndLink, fx.ws / "swap", fx.outside, std::ref(stop));
    for (int i = 0; i < 1500; i++) {
      WorkspaceFs::Remove(root, "swap/victim.txt");
      WorkspaceFs::Remove(root, "swap/victim_dir");
      WorkspaceFs::Rename(root, "swap/victim.txt", "taken.txt");
      WorkspaceFs::CopyKeepingLinks(root, "a.txt", "swap/planted.txt");
      WorkspaceFs::CreateDir(root, "swap/planted_dir");
      WorkspaceFs::Remove(root, "swap/planted.txt");
      WorkspaceFs::Remove(root, "swap/planted_dir");
    }
    stop = true;
    flipper.join();
    if (fx.OutsideNow() != before) fprintf(stderr, "outside changed by a swap (walk=%d)\n", walk);
    assert(fx.OutsideNow() == before);

    for (int round = 0; round < 200; round++) {
      fs::create_directories(fx.ws / "tree" / "sub");
      for (int k = 0; k < 10; k++) std::ofstream(fx.ws / "tree" / "sub" / ("f" + std::to_string(k))) << k;
      std::atomic<bool> stop_tree{false};
      std::thread tree_flipper(FlipDirAndLink, fx.ws / "tree" / "sub", fx.outside, std::ref(stop_tree));
      WorkspaceFs::Remove(root, "tree");
      stop_tree = true;
      tree_flipper.join();
      std::error_code ec;
      fs::remove_all(fx.ws / "tree", ec);
    }
    if (fx.OutsideNow() != before) fprintf(stderr, "outside changed by a remove (walk=%d)\n", walk);
    assert(fx.OutsideNow() == before);
  }
  WorkspaceFs::UseWalkForTesting(false);
}
REGISTER_TEST(test_workspace_fs_tree_ops_race);
#endif
