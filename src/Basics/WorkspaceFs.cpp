#include "WorkspaceFs.hpp"
#include "Basics/Owned.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <filesystem>

#if !defined(_WIN32) && !defined(__EMSCRIPTEN__)
#include <cerrno>
#include <cstring>
#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#if defined(__linux__)
#include <sys/syscall.h>
#if __has_include(<linux/openat2.h>) && defined(SYS_openat2)
#include <linux/openat2.h>
#define WORKSPACE_FS_OPENAT2 1
#endif
#endif
#endif

namespace fs = std::filesystem;

namespace WorkspaceFs
{

auto Relative(std::string_view root, std::string_view path) -> std::optional<std::string>
{
  if (path.find('\0') != std::string_view::npos || root.empty()) return std::nullopt;
  fs::path requested{std::string(path)};
  fs::path rel;
  if (requested.is_absolute()) {
    fs::path normal = requested.lexically_normal();
    rel = normal.lexically_relative(fs::path(std::string(root)).lexically_normal());
    if (rel.empty()) {
      // The root spelled another way (through a link to it, say).
      std::error_code ec;
      fs::path canon_root = fs::weakly_canonical(fs::path(std::string(root)), ec);
      if (!ec) rel = normal.lexically_relative(canon_root);
    }
    if (rel.empty()) return std::nullopt;
  } else {
    rel = requested.lexically_normal();
  }
  std::string out = rel.generic_string();
  while (out.size() > 1 && out.back() == '/') out.pop_back();
  if (out.empty()) out = ".";
  if (out == ".." || out.starts_with("../")) return std::nullopt;
  return out;
}

#if !defined(_WIN32) && !defined(__EMSCRIPTEN__)

using Fd = Owned<int, close, -1>;

#if defined(__linux__)
static const int kDirSearch = O_PATH;
#else
static const int kDirSearch = O_RDONLY;
#endif

// 0: not tried yet, 1: openat2 works, -1: the kernel (or a seccomp filter in
// a container) doesn't have it.
static std::atomic<int> s_openat2{0};

static std::vector<std::string> SplitPath(const std::string &path)
{
  std::vector<std::string> parts;
  size_t start = 0;
  while (start <= path.size()) {
    size_t slash = path.find('/', start);
    if (slash == std::string::npos) slash = path.size();
    if (slash > start) parts.push_back(path.substr(start, slash - start));
    start = slash + 1;
  }
  return parts;
}

// The same, by hand: one component at a time from the root, each opened with
// O_NOFOLLOW from a folder already known to be inside. A symlink on the way
// is read and followed only where it leads: a relative one from where it is,
// an absolute one if it names a place inside the root (as a path below it).
// `..` steps back along the components walked so far and never above the
// root. A link swapped while this runs makes the next O_NOFOLLOW open fail.
// For kernels without openat2, and for absolute links, which openat2 refuses
// even when they stay inside.
static int WalkOpen(int root_fd, std::string_view root, const std::string &rel, int flags, mode_t mode)
{
  std::vector<std::string> todo = SplitPath(rel);
  std::reverse(todo.begin(), todo.end());  // next part at the back
  std::vector<std::string> walked;
  Fd dir(-1);
  auto cur = [&] { return dir.get() >= 0 ? dir.get() : root_fd; };
  auto reopen = [&]() -> bool {  // the folder at `walked`, from the root again
    dir.Reset();
    for (const std::string &part : walked) {
      int next = openat(cur(), part.c_str(), kDirSearch | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
      if (next < 0) return false;
      dir.Reset(next);
    }
    return true;
  };
  int links = 0;
  while (!todo.empty()) {
    std::string part = std::move(todo.back());
    todo.pop_back();
    if (part == ".") continue;
    if (part == "..") {
      if (walked.empty()) {
        errno = EXDEV;
        return -1;
      }
      walked.pop_back();
      if (!reopen()) return -1;
      continue;
    }
    bool last = todo.empty();
    struct stat st;
    if (fstatat(cur(), part.c_str(), &st, AT_SYMLINK_NOFOLLOW) != 0) {
      if (last && errno == ENOENT) return openat(cur(), part.c_str(), flags | O_NOFOLLOW | O_CLOEXEC, mode);
      return -1;
    }
    if (S_ISLNK(st.st_mode)) {
      if (++links > 40) {
        errno = ELOOP;
        return -1;
      }
      char buf[4096];
      ssize_t n = readlinkat(cur(), part.c_str(), buf, sizeof(buf) - 1);
      if (n <= 0) return -1;
      std::string target(buf, (size_t)n);
      if (target.front() == '/') {
        auto inside = Relative(root, target);
        if (!inside) {
          errno = EXDEV;
          return -1;
        }
        target = *inside;
        walked.clear();
        dir.Reset();
      }
      std::vector<std::string> more = SplitPath(target);
      for (auto it = more.rbegin(); it != more.rend(); ++it) todo.push_back(*it);
      continue;
    }
    if (last) return openat(cur(), part.c_str(), flags | O_NOFOLLOW | O_CLOEXEC, mode);
    int next = openat(cur(), part.c_str(), kDirSearch | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (next < 0) return -1;
    dir.Reset(next);
    walked.push_back(part);
  }
  // Ended on a folder: ".", or a path that came back up.
  return openat(cur(), ".", flags | O_CLOEXEC, mode);
}

static int OpenBeneath(int root_fd, std::string_view root, const std::string &rel, int flags, mode_t mode = 0)
{
#ifdef WORKSPACE_FS_OPENAT2
  if (s_openat2.load() >= 0) {
    struct open_how how = {};
    how.flags = (U64)(flags | O_CLOEXEC);
    how.mode = (flags & O_CREAT) ? mode : 0;
    how.resolve = RESOLVE_BENEATH | RESOLVE_NO_MAGICLINKS;
    long fd = syscall(SYS_openat2, root_fd, rel.c_str(), &how, sizeof(how));
    if (fd >= 0) {
      s_openat2.store(1);
      return (int)fd;
    }
    // EXDEV: it would leave the root, or it meets an absolute link, which
    // may well stay inside: the walk tells the two apart. ENOSYS: an old
    // kernel. EPERM before it ever worked: a container's seccomp filter.
    // Anything else is the answer for this path.
    if (errno == EXDEV) return WalkOpen(root_fd, root, rel, flags, mode);
    if (errno != ENOSYS && !(errno == EPERM && s_openat2.load() == 0)) return -1;
    s_openat2.store(-1);
  }
#endif
  return WalkOpen(root_fd, root, rel, flags, mode);
}

static int OpenRoot(std::string_view root)
{
  return open(std::string(root).c_str(), kDirSearch | O_DIRECTORY | O_CLOEXEC);
}

// The folder `rel` is in, opened, and its last part. Not for the root itself.
static int OpenParent(int root_fd, std::string_view root, const std::string &rel, std::string &leaf)
{
  if (rel == ".") return -1;
  size_t slash = rel.rfind('/');
  leaf = slash == std::string::npos ? rel : rel.substr(slash + 1);
  std::string parent = slash == std::string::npos ? "." : rel.substr(0, slash);
  return OpenBeneath(root_fd, root, parent, kDirSearch | O_DIRECTORY);
}

// A regular file at `path`, open for reading. Not a FIFO (a read would block
// the server) nor a device.
static int OpenRegularForRead(std::string_view root, std::string_view path, struct stat &st)
{
  auto rel = Relative(root, path);
  if (!rel) return -1;
  Fd root_fd(OpenRoot(root));
  if (root_fd.get() < 0) return -1;
  Fd fd(OpenBeneath(root_fd.get(), root, *rel, O_RDONLY | O_NONBLOCK));
  if (fd.get() < 0 || fstat(fd.get(), &st) != 0 || !S_ISREG(st.st_mode)) return -1;
  return fd.Release();
}

static bool ReadAt(int fd, U64 offset, size_t count, std::vector<U8> &out)
{
  out.resize(count);
  size_t got = 0;
  while (got < count) {
    ssize_t n = pread(fd, out.data() + got, count - got, (off_t)(offset + got));
    if (n < 0 && errno == EINTR) continue;
    if (n < 0) return false;
    if (n == 0) break;
    got += (size_t)n;
  }
  out.resize(got);
  return true;
}

static bool WriteAll(int fd, std::span<const U8> data)
{
  size_t done = 0;
  while (done < data.size()) {
    ssize_t n = write(fd, data.data() + done, data.size() - done);
    if (n < 0 && errno == EINTR) continue;
    if (n <= 0) return false;
    done += (size_t)n;
  }
  return true;
}

static I64 MtimeMs(const struct stat &st)
{
#if defined(__APPLE__)
  return (I64)st.st_mtimespec.tv_sec * 1000 + st.st_mtimespec.tv_nsec / 1000000;
#else
  return (I64)st.st_mtim.tv_sec * 1000 + st.st_mtim.tv_nsec / 1000000;
#endif
}

auto ReadFile(std::string_view root, std::string_view path) -> std::optional<std::vector<U8>>
{
  struct stat st;
  Fd fd(OpenRegularForRead(root, path, st));
  if (fd.get() < 0) return std::nullopt;
  std::vector<U8> out;
  if (!ReadAt(fd.get(), 0, (size_t)st.st_size, out)) return std::nullopt;
  return out;
}

auto ReadRange(std::string_view root, std::string_view path, U64 offset, U64 length) -> std::optional<std::vector<U8>>
{
  struct stat st;
  Fd fd(OpenRegularForRead(root, path, st));
  if (fd.get() < 0) return std::nullopt;
  std::vector<U8> out;
  U64 size = (U64)st.st_size;
  if (offset >= size) return out;
  if (!ReadAt(fd.get(), offset, (size_t)std::min(length, size - offset), out)) return std::nullopt;
  return out;
}

auto FileSize(std::string_view root, std::string_view path) -> std::optional<U64>
{
  struct stat st;
  Fd fd(OpenRegularForRead(root, path, st));
  if (fd.get() < 0) return std::nullopt;
  return (U64)st.st_size;
}

bool WriteFile(std::string_view root, std::string_view path, std::span<const U8> data)
{
  static std::atomic<unsigned> s_counter{0};
  auto rel = Relative(root, path);
  if (!rel) return false;
  Fd root_fd(OpenRoot(root));
  if (root_fd.get() < 0) return false;
  std::string leaf;
  Fd parent(OpenParent(root_fd.get(), root, *rel, leaf));
  if (parent.get() < 0) return false;

  struct stat st;
  bool existed = fstatat(parent.get(), leaf.c_str(), &st, AT_SYMLINK_NOFOLLOW) == 0;
  if (existed && S_ISLNK(st.st_mode)) {
    // Through the link, if it stays inside: in place, as a rename would
    // replace the link with a file.
    Fd fd(OpenBeneath(root_fd.get(), root, *rel, O_WRONLY | O_NONBLOCK));
    struct stat target;
    if (fd.get() < 0 || fstat(fd.get(), &target) != 0 || !S_ISREG(target.st_mode)) return false;
    if (ftruncate(fd.get(), 0) != 0 || !WriteAll(fd.get(), data)) return false;
    return fsync(fd.get()) == 0;
  }
  if (existed && !S_ISREG(st.st_mode)) return false;

  std::string tmp = "." + leaf + ".tmp" + std::to_string((long)getpid()) + "-" + std::to_string(s_counter.fetch_add(1));
  Fd out(openat(parent.get(), tmp.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0666));
  if (out.get() < 0) return false;
  bool ok = WriteAll(out.get(), data) && fsync(out.get()) == 0;
  if (ok && existed) ok = fchmod(out.get(), st.st_mode & 07777) == 0;
  ok = close(out.Release()) == 0 && ok;
  if (ok) ok = renameat(parent.get(), tmp.c_str(), parent.get(), leaf.c_str()) == 0;
  if (!ok) unlinkat(parent.get(), tmp.c_str(), 0);
  return ok;
}

auto StatPath(std::string_view root, std::string_view path) -> std::optional<Stat>
{
  auto rel = Relative(root, path);
  if (!rel) return std::nullopt;
  Stat result;
  Fd root_fd(OpenRoot(root));
  if (root_fd.get() < 0) return result;
  struct stat st;
  if (*rel == ".") {
    if (fstat(root_fd.get(), &st) != 0) return result;
  } else {
    std::string leaf;
    Fd parent(OpenParent(root_fd.get(), root, *rel, leaf));
    if (parent.get() < 0 || fstatat(parent.get(), leaf.c_str(), &st, AT_SYMLINK_NOFOLLOW) != 0) return result;
    if (S_ISLNK(st.st_mode)) {
      // What it leads to, if that is inside; a link out is as if absent.
      Fd target(OpenBeneath(root_fd.get(), root, *rel, kDirSearch));
      if (target.get() < 0 || fstat(target.get(), &st) != 0 || S_ISLNK(st.st_mode)) return result;
      result.is_symlink = true;
    }
  }
  result.exists = true;
  result.is_dir = S_ISDIR(st.st_mode);
  result.mtime_ms = MtimeMs(st);
  return result;
}

auto ListDir(std::string_view root, std::string_view path) -> std::optional<std::vector<FS::Entry>>
{
  auto rel = Relative(root, path);
  if (!rel) return std::nullopt;
  Fd root_fd(OpenRoot(root));
  if (root_fd.get() < 0) return std::nullopt;
  Fd fd(OpenBeneath(root_fd.get(), root, *rel, O_RDONLY | O_DIRECTORY));
  if (fd.get() < 0) return std::nullopt;
  Owned<DIR *, closedir> dir(fdopendir(fd.get()));
  if (!dir) return std::nullopt;
  fd.Release();  // the DIR has it now

  std::vector<FS::Entry> entries;
  std::string prefix = *rel == "." ? "" : *rel + "/";
  while (struct dirent *e = readdir(dir)) {
    std::string name = e->d_name;
    if (name == "." || name == "..") continue;
    struct stat st;
    if (fstatat(dirfd(dir), name.c_str(), &st, AT_SYMLINK_NOFOLLOW) != 0) continue;
    FS::Entry entry{.path = prefix + name, .is_dir = S_ISDIR(st.st_mode), .is_symlink = S_ISLNK(st.st_mode)};
    if (entry.is_symlink) {
      Fd target(OpenBeneath(root_fd.get(), root, entry.path, kDirSearch | O_DIRECTORY));
      entry.is_dir = target.get() >= 0;
    }
    entries.push_back(std::move(entry));
  }
  return entries;
}

// ---- Changing the tree: create, rename, copy, remove ----
// Each opens the folder an entry is in below the root (links on the way are
// followed only where they stay inside) and then acts on the entry's own
// name with the *at calls, which never follow a link at that name. Folders
// below are walked by handles opened with O_NOFOLLOW, so one swapped for a
// link while this runs makes it fail instead of leading out.

static std::string Errno(const std::string &name)
{
  switch (errno) {
  case EXDEV: return "Not inside the workspace";
  case ENOENT: return name + " no longer exists";
  case EEXIST: case ENOTEMPTY: return name + " already exists";
  default: return std::strerror(errno);
  }
}

// The entry `path` names, as an open folder and a last name. Not the root.
struct Entry
{
  Fd root_fd{-1};
  Fd parent{-1};
  std::string rel, leaf;
};

static std::string OpenEntry(std::string_view root, std::string_view path, Entry &e)
{
  auto rel = Relative(root, path);
  if (!rel) return "Not inside the workspace";
  if (*rel == ".") return "Not the workspace folder itself";
  e.rel = *rel;
  e.root_fd.Reset(OpenRoot(root));
  if (e.root_fd.get() < 0) return std::strerror(errno);
  e.parent.Reset(OpenParent(e.root_fd.get(), root, e.rel, e.leaf));
  if (e.parent.get() < 0) return Errno(e.rel);
  return "";
}

auto EntryExists(std::string_view root, std::string_view path) -> std::optional<bool>
{
  auto rel = Relative(root, path);
  if (!rel) return std::nullopt;
  if (*rel == ".") return true;
  Entry e;
  if (!OpenEntry(root, path, e).empty()) return false;
  struct stat st;
  return fstatat(e.parent.get(), e.leaf.c_str(), &st, AT_SYMLINK_NOFOLLOW) == 0;
}

auto CreateDir(std::string_view root, std::string_view path) -> std::string
{
  Entry e;
  std::string err = OpenEntry(root, path, e);
  if (!err.empty()) return err;
  if (mkdirat(e.parent.get(), e.leaf.c_str(), 0777) != 0) return Errno(e.leaf);
  return "";
}

auto Rename(std::string_view root, std::string_view from, std::string_view to) -> std::string
{
  Entry a, b;
  std::string err = OpenEntry(root, from, a);
  if (err.empty()) err = OpenEntry(root, to, b);
  if (!err.empty()) return err;
#if defined(__linux__) && defined(SYS_renameat2)
  // Atomic: nothing can appear at the new name between a check and the move.
  if (syscall(SYS_renameat2, a.parent.get(), a.leaf.c_str(), b.parent.get(), b.leaf.c_str(), 1 /* RENAME_NOREPLACE */) == 0) return "";
  if (errno != ENOSYS && errno != EINVAL) return Errno(errno == EEXIST ? b.leaf : a.leaf);
#endif
  struct stat st;
  if (fstatat(b.parent.get(), b.leaf.c_str(), &st, AT_SYMLINK_NOFOLLOW) == 0) return b.leaf + " already exists";
  if (renameat(a.parent.get(), a.leaf.c_str(), b.parent.get(), b.leaf.c_str()) != 0) return Errno(a.leaf);
  return "";
}

namespace {
struct CopyState
{
  dev_t new_dev = 0;  // the folder the copy made at the top, never copied into itself
  ino_t new_ino = 0;
  bool have_new = false;
};
}

static std::string CopyAt(int src_dir, const std::string &name, int dst_dir, const std::string &dst_name, CopyState &state, int depth)
{
  if (depth > 256) return "Folders nested too deep";
  struct stat st;
  if (fstatat(src_dir, name.c_str(), &st, AT_SYMLINK_NOFOLLOW) != 0) return Errno(name);
  if (S_ISLNK(st.st_mode)) {
    // The link itself, never what it leads to: that may be outside.
    char buf[4096];
    ssize_t n = readlinkat(src_dir, name.c_str(), buf, sizeof(buf) - 1);
    if (n < 0) return Errno(name);
    buf[n] = 0;
    if (symlinkat(buf, dst_dir, dst_name.c_str()) != 0) return Errno(dst_name);
    return "";
  }
  if (S_ISREG(st.st_mode)) {
    Fd in(openat(src_dir, name.c_str(), O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC));
    struct stat in_st;
    if (in.get() < 0 || fstat(in.get(), &in_st) != 0 || !S_ISREG(in_st.st_mode)) return Errno(name);
    Fd out(openat(dst_dir, dst_name.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, st.st_mode & 0777));
    if (out.get() < 0) return Errno(dst_name);
    char buf[65536];
    for (;;) {
      ssize_t n = read(in.get(), buf, sizeof(buf));
      if (n < 0 && errno == EINTR) continue;
      if (n < 0) return std::strerror(errno);
      if (n == 0) break;
      if (!WriteAll(out.get(), std::span<const U8>((const U8 *)buf, (size_t)n))) return std::strerror(errno);
    }
    return "";
  }
  if (!S_ISDIR(st.st_mode)) return "";  // a FIFO, socket or device: left out
  if (state.have_new && st.st_dev == state.new_dev && st.st_ino == state.new_ino) return "";
  if (mkdirat(dst_dir, dst_name.c_str(), (st.st_mode & 0777) | 0700) != 0) return Errno(dst_name);
  Fd dst(openat(dst_dir, dst_name.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC));
  if (dst.get() < 0) return Errno(dst_name);
  if (!state.have_new) {
    struct stat made;
    if (fstat(dst.get(), &made) == 0) {
      state.new_dev = made.st_dev;
      state.new_ino = made.st_ino;
      state.have_new = true;
    }
  }
  Fd src(openat(src_dir, name.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC));
  if (src.get() < 0) return Errno(name);
  Owned<DIR *, closedir> dir(fdopendir(src.get()));
  if (!dir) return std::strerror(errno);
  src.Release();
  std::vector<std::string> names;
  while (struct dirent *ent = readdir(dir)) {
    std::string n = ent->d_name;
    if (n != "." && n != "..") names.push_back(std::move(n));
  }
  for (const std::string &n : names) {
    std::string err = CopyAt(dirfd(dir), n, dst.get(), n, state, depth + 1);
    if (!err.empty()) return err;
  }
  return "";
}

auto CopyKeepingLinks(std::string_view root, std::string_view from, std::string_view to) -> std::string
{
  Entry a, b;
  std::string err = OpenEntry(root, from, a);
  if (err.empty()) err = OpenEntry(root, to, b);
  if (!err.empty()) return err;
  if (b.rel.starts_with(a.rel + "/")) return "Can't copy a folder into itself";
  struct stat st;
  if (fstatat(b.parent.get(), b.leaf.c_str(), &st, AT_SYMLINK_NOFOLLOW) == 0) return b.leaf + " already exists";
  CopyState state;
  return CopyAt(a.parent.get(), a.leaf, b.parent.get(), b.leaf, state, 0);
}

static std::string RemoveAt(int dir_fd, const std::string &name, int depth)
{
  if (depth > 256) return "Folders nested too deep";
  struct stat st;
  if (fstatat(dir_fd, name.c_str(), &st, AT_SYMLINK_NOFOLLOW) != 0) return errno == ENOENT ? "" : Errno(name);
  if (!S_ISDIR(st.st_mode)) {
    if (unlinkat(dir_fd, name.c_str(), 0) != 0 && errno != ENOENT) return Errno(name);
    return "";
  }
  Fd sub(openat(dir_fd, name.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC));
  if (sub.get() < 0) return Errno(name);
  Owned<DIR *, closedir> dir(fdopendir(sub.get()));
  if (!dir) return std::strerror(errno);
  sub.Release();
  std::vector<std::string> names;
  while (struct dirent *ent = readdir(dir)) {
    std::string n = ent->d_name;
    if (n != "." && n != "..") names.push_back(std::move(n));
  }
  for (const std::string &n : names) {
    std::string err = RemoveAt(dirfd(dir), n, depth + 1);
    if (!err.empty()) return err;
  }
  if (unlinkat(dir_fd, name.c_str(), AT_REMOVEDIR) != 0 && errno != ENOENT) return Errno(name);
  return "";
}

auto Remove(std::string_view root, std::string_view path) -> std::string
{
  Entry e;
  std::string err = OpenEntry(root, path, e);
  if (!err.empty()) return err;
  struct stat st;
  if (fstatat(e.parent.get(), e.leaf.c_str(), &st, AT_SYMLINK_NOFOLLOW) != 0) return Errno(e.leaf);
  return RemoveAt(e.parent.get(), e.leaf, 0);
}

auto Method() -> const char *
{
#ifdef WORKSPACE_FS_OPENAT2
  if (s_openat2.load() == 0) {
    Fd root_fd(open("/", kDirSearch | O_DIRECTORY | O_CLOEXEC));
    Fd probe(OpenBeneath(root_fd.get(), "/", ".", kDirSearch));
  }
  return s_openat2.load() > 0 ? "openat2" : "walk";
#else
  return "walk";
#endif
}

void UseWalkForTesting(bool walk)
{
  s_openat2.store(walk ? -1 : 0);
}

#else  // Windows, and the browser build

static I64 FileTimeToEpochMillis(fs::file_time_type ft)
{
#if (defined(__ANDROID__) && __ANDROID_API__ < 34) || defined(__APPLE__) || defined(__EMSCRIPTEN__)
  // NDK 26's, Apple's and Emscripten's libc++ have no std::chrono::clock_cast. Estimate the offset
  // between the file clock and the system clock, and apply it.
  auto offset = fs::file_time_type::clock::now().time_since_epoch() - std::chrono::system_clock::now().time_since_epoch();
  auto since_epoch = ft.time_since_epoch() - offset;
  return (I64)std::chrono::duration_cast<std::chrono::milliseconds>(since_epoch).count();
#else
  auto sys = std::chrono::clock_cast<std::chrono::system_clock>(ft);
  return (I64)std::chrono::duration_cast<std::chrono::milliseconds>(sys.time_since_epoch()).count();
#endif
}

// The path the request names, if it stays inside the root once links are
// resolved. A check by name, then an open by name: the window between the two
// stays open here.
static std::optional<std::string> Resolve(std::string_view root, std::string_view path)
{
  auto rel = Relative(root, path);
  if (!rel) return std::nullopt;
  std::error_code ec;
  fs::path canon_root = fs::weakly_canonical(fs::path(std::string(root)), ec);
  if (ec) return std::nullopt;
  fs::path resolved = fs::weakly_canonical(fs::path(std::string(root)) / *rel, ec);
  if (ec) return std::nullopt;
  std::string inside = resolved.lexically_relative(canon_root).generic_string();
  if (inside.empty() || inside == ".." || inside.rfind("../", 0) == 0) return std::nullopt;
  return resolved.string();
}

auto ReadFile(std::string_view root, std::string_view path) -> std::optional<std::vector<U8>>
{
  auto p = Resolve(root, path);
  return p ? FS::Local::ReadRawFile(*p) : std::nullopt;
}

auto ReadRange(std::string_view root, std::string_view path, U64 offset, U64 length) -> std::optional<std::vector<U8>>
{
  auto p = Resolve(root, path);
  return p ? FS::Local::ReadFileRange(*p, offset, length) : std::nullopt;
}

auto FileSize(std::string_view root, std::string_view path) -> std::optional<U64>
{
  auto p = Resolve(root, path);
  return p ? FS::Local::GetFileSize(*p) : std::nullopt;
}

bool WriteFile(std::string_view root, std::string_view path, std::span<const U8> data)
{
  auto p = Resolve(root, path);
  return p && FS::Local::WriteRawFile(*p, data);
}

auto StatPath(std::string_view root, std::string_view path) -> std::optional<Stat>
{
  if (!Relative(root, path)) return std::nullopt;
  Stat result;
  auto p = Resolve(root, path);
  if (!p) return result;
  std::error_code ec;
  result.exists = fs::exists(*p, ec) && !ec;
  if (!result.exists) return result;
  result.is_dir = fs::is_directory(*p, ec);
  auto named = fs::path(std::string(root)) / *Relative(root, path);
  result.is_symlink = fs::is_symlink(fs::symlink_status(named, ec));
  auto time = fs::last_write_time(*p, ec);
  if (!ec) result.mtime_ms = FileTimeToEpochMillis(time);
  return result;
}

auto ListDir(std::string_view root, std::string_view path) -> std::optional<std::vector<FS::Entry>>
{
  auto p = Resolve(root, path);
  if (!p || !FS::Local::IsDir(*p)) return std::nullopt;
  std::error_code ec;
  fs::path canon_root = fs::weakly_canonical(fs::path(std::string(root)), ec);
  std::vector<FS::Entry> entries = FS::Local::ListDir(*p);
  for (FS::Entry &e : entries) e.path = fs::path(e.path).lexically_relative(canon_root).generic_string();
  return entries;
}

// The entry `path` names: its folder resolved and checked, its own name not
// followed. By name, so the window between check and use stays open here.
static std::optional<std::string> ResolveEntry(std::string_view root, std::string_view path)
{
  auto rel = Relative(root, path);
  if (!rel || *rel == ".") return std::nullopt;
  fs::path r(*rel);
  auto folder = Resolve(root, r.has_parent_path() ? r.parent_path().generic_string() : std::string("."));
  if (!folder) return std::nullopt;
  return (fs::path(*folder) / r.filename()).string();
}

auto EntryExists(std::string_view root, std::string_view path) -> std::optional<bool>
{
  auto rel = Relative(root, path);
  if (!rel) return std::nullopt;
  if (*rel == ".") return true;
  auto entry = ResolveEntry(root, path);
  return entry && FS::Local::Exists(*entry);
}

auto CreateDir(std::string_view root, std::string_view path) -> std::string
{
  auto entry = ResolveEntry(root, path);
  return entry ? FS::Local::CreateDir(*entry) : "Not inside the workspace";
}

auto Rename(std::string_view root, std::string_view from, std::string_view to) -> std::string
{
  auto a = ResolveEntry(root, from), b = ResolveEntry(root, to);
  return a && b ? FS::Local::Rename(*a, *b) : "Not inside the workspace";
}

auto CopyKeepingLinks(std::string_view root, std::string_view from, std::string_view to) -> std::string
{
  auto a = ResolveEntry(root, from), b = ResolveEntry(root, to);
  return a && b ? FS::Local::CopyKeepingLinks(*a, *b) : "Not inside the workspace";
}

auto Remove(std::string_view root, std::string_view path) -> std::string
{
  auto entry = ResolveEntry(root, path);
  return entry ? FS::Local::Remove(*entry) : "Not inside the workspace";
}

auto Method() -> const char *
{
  return "path";
}

void UseWalkForTesting(bool) {}

#endif

}
