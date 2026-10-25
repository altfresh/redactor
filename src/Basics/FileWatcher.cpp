#include "FileWatcher.hpp"
#include "Doctor/Doctor.hpp"
#include <string_view>

// SQLite's files that last one transaction, like the crash recovery
// history's in the project root: written every few seconds while typing,
// they would re-read the tree each time.
static auto _IsTransient(std::string_view name) -> bool
{
  for (std::string_view suffix : {"-journal", "-wal", "-shm"}) {
    if (name.ends_with(suffix)) return true;
  }
  return false;
}

static auto _IsPathExcluded(std::string_view path) -> bool
{
  size_t start = 0;
  while (start < path.size()) {
    while (start < path.size() && (path[start] == '/' || path[start] == '\\')) {
      ++start;
    }
    if (start >= path.size()) break;
    size_t end = start;
    while (end < path.size() && path[end] != '/' && path[end] != '\\') {
      ++end;
    }
    std::string_view component = path.substr(start, end - start);
    for (std::string_view excluded : {".git", "node_modules", "target", "build", "vendor", "vendored", ".cache"}) {
      if (component == excluded) return true;
    }
    start = end;
  }
  return false;
}

auto FileWatcher::IsTransient(std::string_view name) -> bool
{
  return _IsTransient(name);
}

auto FileWatcher::IsPathExcluded(std::string_view path) -> bool
{
  return _IsPathExcluded(path);
}

auto FileWatcher::IsRelativePathExcluded(std::string_view path, std::string_view root) -> bool
{
  if (!root.empty() && path.starts_with(root)) {
    if (path.size() == root.size()) return false;
    char next = path[root.size()];
    if (next == '/' || next == '\\') {
      path.remove_prefix(root.size());
    }
  }
  return _IsPathExcluded(path);
}

#if defined(__linux__) && !defined(__EMSCRIPTEN__)
#define FILE_WATCHER_INOTIFY 1
#include <sys/inotify.h>
#include <unistd.h>
#include <cerrno>
#include <cstring>
#include <unordered_map>
#include <unordered_set>

static constexpr uint32_t WATCH_MASK =
  IN_CREATE | IN_DELETE | IN_MOVED_FROM | IN_MOVED_TO | IN_DELETE_SELF | IN_MOVE_SELF;

struct FileWatcherImpl
{
  int fd = -1;
  std::unordered_map<std::string, int> watches;

  FileWatcherImpl()
  {
    this->fd = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
    if (this->fd < 0) {
      Doctor::LogError("FileWatcher: inotify_init1 failed: %s", strerror(errno));
    }
  }

  ~FileWatcherImpl()
  {
    if (this->fd >= 0) close(this->fd);
  }

  auto Available() const -> bool
  {
    return this->fd >= 0;
  }

  auto SetDirs(const std::vector<std::string> &dirs) -> void
  {
    if (this->fd < 0) return;
    std::unordered_set<std::string> wanted(dirs.begin(), dirs.end());
    for (auto it = this->watches.begin(); it != this->watches.end();) {
      if (!wanted.contains(it->first)) {
        inotify_rm_watch(this->fd, it->second);
        it = this->watches.erase(it);
      } else {
        ++it;
      }
    }
    bool logged_limit = false;
    for (const std::string &dir : wanted) {
      if (this->watches.contains(dir)) continue;
      int wd = inotify_add_watch(this->fd, dir.c_str(), WATCH_MASK | IN_ONLYDIR);
      if (wd >= 0) {
        this->watches[dir] = wd;
      } else if (errno == ENOSPC && !logged_limit) {
        Doctor::LogError("FileWatcher: out of inotify watches at %s", dir.c_str());
        logged_limit = true;
      }
    }
  }

  auto CheckChanged() -> bool
  {
    if (this->fd < 0) return false;
    alignas(inotify_event) char buf[4096];
    bool changed = false;
    for (;;) {
      ssize_t len = read(this->fd, buf, sizeof(buf));
      if (len <= 0) break;
      for (char *p = buf; p < buf + len;) {
        auto *event = (inotify_event *)p;
        std::string_view name = event->len ? std::string_view(event->name) : std::string_view();
        if (!(event->mask & IN_IGNORED) && !_IsTransient(name)) {
          changed = true;
        }
        p += sizeof(inotify_event) + event->len;
      }
    }
    return changed;
  }
};

#elif defined(__APPLE__)
#define FILE_WATCHER_FSEVENTS 1
#include <CoreServices/CoreServices.h>
#include <CoreFoundation/CoreFoundation.h>
#include <dispatch/dispatch.h>
#include "Basics/Owned.hpp"
#include <atomic>

struct FileWatcherImpl
{
  std::string root_dir;
  FSEventStreamRef stream = nullptr;
  dispatch_queue_t queue = nullptr;
  std::atomic<bool> changed{false};

  FileWatcherImpl()
  {
    this->queue = dispatch_queue_create("redactor.filewatcher", DISPATCH_QUEUE_SERIAL);
  }

  ~FileWatcherImpl()
  {
    StopStream();
    if (this->queue) {
      dispatch_release(this->queue);
      this->queue = nullptr;
    }
  }

  auto Available() const -> bool
  {
    return true;
  }

  void StopStream()
  {
    if (this->stream) {
      FSEventStreamStop(this->stream);
      FSEventStreamInvalidate(this->stream);
      FSEventStreamRelease(this->stream);
      this->stream = nullptr;
      if (this->queue) {
        dispatch_sync_f(this->queue, nullptr, [](void *){});
      }
    }
  }

  static void FSEventCallback(
      ConstFSEventStreamRef streamRef,
      void *clientCallBackInfo,
      size_t numEvents,
      void *eventPaths,
      const FSEventStreamEventFlags eventFlags[],
      const FSEventStreamEventId eventIds[])
  {
    (void)streamRef;
    (void)eventIds;
    auto *self = static_cast<FileWatcherImpl *>(clientCallBackInfo);
    char **paths = static_cast<char **>(eventPaths);

    static constexpr uint32_t NAME_CHANGE_FLAGS =
        kFSEventStreamEventFlagItemCreated |
        kFSEventStreamEventFlagItemRemoved |
        kFSEventStreamEventFlagItemRenamed |
        kFSEventStreamEventFlagRootChanged |
        kFSEventStreamEventFlagMustScanSubDirs;

    for (size_t i = 0; i < numEvents; ++i) {
      if ((eventFlags[i] & NAME_CHANGE_FLAGS) == 0) continue;

      std::string_view path = paths[i];
      if (FileWatcher::IsTransient(path)) continue;
      if (FileWatcher::IsRelativePathExcluded(path, self->root_dir)) continue;

      self->changed.store(true, std::memory_order_relaxed);
      break;
    }
  }

  auto SetDirs(const std::vector<std::string> &dirs) -> void
  {
    std::string new_root = dirs.empty() ? "" : dirs[0];
    if (new_root == this->root_dir && this->stream != nullptr) {
      return;
    }
    StopStream();
    this->root_dir = new_root;
    if (this->root_dir.empty()) return;

    Owned<CFStringRef, [](CFTypeRef p) { CFRelease(p); }> cf_path(CFStringCreateWithCString(kCFAllocatorDefault, this->root_dir.c_str(), kCFStringEncodingUTF8));
    if (!cf_path) return;

    const void *paths_arr[] = { cf_path.get() };
    Owned<CFArrayRef, [](CFTypeRef p) { CFRelease(p); }> paths_to_watch(CFArrayCreate(kCFAllocatorDefault, paths_arr, 1, &kCFTypeArrayCallBacks));
    cf_path.Reset();
    if (!paths_to_watch) return;

    FSEventStreamContext ctx = { 0, this, nullptr, nullptr, nullptr };
    FSEventStreamCreateFlags flags =
        kFSEventStreamCreateFlagFileEvents |
        kFSEventStreamCreateFlagNoDefer;

    this->stream = FSEventStreamCreate(
        kCFAllocatorDefault,
        &FSEventCallback,
        &ctx,
        paths_to_watch,
        kFSEventStreamEventIdSinceNow,
        0.05,
        flags
    );
    paths_to_watch.Reset();

    if (this->stream) {
      FSEventStreamSetDispatchQueue(this->stream, this->queue);
      if (!FSEventStreamStart(this->stream)) {
        StopStream();
      }
    }
  }

  auto CheckChanged() -> bool
  {
    return this->changed.exchange(false, std::memory_order_relaxed);
  }
};

#elif defined(_WIN32)
#define FILE_WATCHER_WIN32 1
#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <cstring>
#include <filesystem>

static auto _IsTransientW(std::wstring_view name) -> bool
{
  for (std::wstring_view suffix : {L"-journal", L"-wal", L"-shm"}) {
    if (name.ends_with(suffix)) return true;
  }
  return false;
}

static auto _IsPathExcludedW(std::wstring_view path) -> bool
{
  size_t start = 0;
  while (start < path.size()) {
    while (start < path.size() && (path[start] == L'/' || path[start] == L'\\')) {
      ++start;
    }
    if (start >= path.size()) break;
    size_t end = start;
    while (end < path.size() && path[end] != L'/' && path[end] != L'\\') {
      ++end;
    }
    std::wstring_view component = path.substr(start, end - start);
    for (std::wstring_view excluded : {L".git", L"node_modules", L"target", L"build", L"vendor", L"vendored", L".cache"}) {
      if (component == excluded) return true;
    }
    start = end;
  }
  return false;
}

struct FileWatcherImpl
{
  std::string root_dir;
  HANDLE dir_handle = INVALID_HANDLE_VALUE;
  OVERLAPPED overlapped = {};
  alignas(DWORD) BYTE buffer[16384];
  bool io_pending = false;

  FileWatcherImpl()
  {
    std::memset(&this->overlapped, 0, sizeof(this->overlapped));
    this->overlapped.hEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
  }

  ~FileWatcherImpl()
  {
    StopWatching();
    if (this->overlapped.hEvent != NULL) {
      CloseHandle(this->overlapped.hEvent);
      this->overlapped.hEvent = NULL;
    }
  }

  auto Available() const -> bool
  {
    return true;
  }

  void StopWatching()
  {
    if (this->dir_handle != INVALID_HANDLE_VALUE) {
      if (this->io_pending) {
        CancelIo(this->dir_handle);
        DWORD bytes = 0;
        GetOverlappedResult(this->dir_handle, &this->overlapped, &bytes, TRUE);
        this->io_pending = false;
      }
      CloseHandle(this->dir_handle);
      this->dir_handle = INVALID_HANDLE_VALUE;
    }
    if (this->overlapped.hEvent != NULL) {
      ResetEvent(this->overlapped.hEvent);
    }
  }

  auto StartRead() -> bool
  {
    if (this->dir_handle == INVALID_HANDLE_VALUE) return false;
    ResetEvent(this->overlapped.hEvent);
    std::memset(this->buffer, 0, sizeof(this->buffer));

    BOOL ok = ReadDirectoryChangesW(
        this->dir_handle,
        this->buffer,
        static_cast<DWORD>(sizeof(this->buffer)),
        TRUE,
        FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_DIR_NAME,
        NULL,
        &this->overlapped,
        NULL
    );

    if (!ok) {
      DWORD err = GetLastError();
      if (err != ERROR_IO_PENDING) {
        this->io_pending = false;
        return false;
      }
    }
    this->io_pending = true;
    return true;
  }

  auto SetDirs(const std::vector<std::string> &dirs) -> void
  {
    std::string new_root = dirs.empty() ? "" : dirs[0];
    if (new_root == this->root_dir && this->dir_handle != INVALID_HANDLE_VALUE) {
      return;
    }
    StopWatching();
    this->root_dir = new_root;
    if (this->root_dir.empty()) return;

    std::wstring wpath = std::filesystem::path(this->root_dir).wstring();
    this->dir_handle = CreateFileW(
        wpath.c_str(),
        FILE_LIST_DIRECTORY,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        NULL,
        OPEN_EXISTING,
        FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OVERLAPPED,
        NULL
    );

    if (this->dir_handle == INVALID_HANDLE_VALUE) {
      return;
    }

    StartRead();
  }

  auto CheckChanged() -> bool
  {
    if (this->dir_handle == INVALID_HANDLE_VALUE || !this->io_pending) return false;

    DWORD bytes = 0;
    BOOL complete = GetOverlappedResult(this->dir_handle, &this->overlapped, &bytes, FALSE);
    if (!complete) {
      DWORD err = GetLastError();
      if (err == ERROR_IO_INCOMPLETE) {
        return false;
      }
      if (err == ERROR_NOTIFY_ENUM_DIR) {
        StartRead();
        return true;
      }
      StopWatching();
      return false;
    }

    this->io_pending = false;
    bool has_relevant_change = false;

    if (bytes > 0) {
      BYTE *p = this->buffer;
      for (;;) {
        auto *info = reinterpret_cast<FILE_NOTIFY_INFORMATION *>(p);
        if (info->Action == FILE_ACTION_ADDED ||
            info->Action == FILE_ACTION_REMOVED ||
            info->Action == FILE_ACTION_RENAMED_OLD_NAME ||
            info->Action == FILE_ACTION_RENAMED_NEW_NAME) {
          std::wstring_view name(info->FileName, info->FileNameLength / sizeof(WCHAR));
          if (!_IsTransientW(name) && !_IsPathExcludedW(name)) {
            has_relevant_change = true;
          }
        }
        if (info->NextEntryOffset == 0) break;
        p += info->NextEntryOffset;
      }
    }

    StartRead();
    return has_relevant_change;
  }
};

#else
struct FileWatcherImpl
{
  auto Available() const -> bool { return false; }
  auto SetDirs(const std::vector<std::string> &dirs) -> void { (void)dirs; }
  auto CheckChanged() -> bool { return false; }
};
#endif

FileWatcher::FileWatcher()
{
  this->impl = Box<FileWatcherImpl>::Make();
}

FileWatcher::~FileWatcher() = default;

auto FileWatcher::Available() const -> bool
{
  return this->impl && this->impl->Available();
}

auto FileWatcher::SetDirs(const std::vector<std::string> &dirs) -> void
{
  if (this->impl) {
    this->impl->SetDirs(dirs);
  }
}

auto FileWatcher::Poll(U64 now_ms) -> bool
{
  if (this->impl && this->impl->CheckChanged()) {
    this->pending = true;
  }
  if (!this->pending) return false;
  if (this->fired && now_ms - this->last_fire_ms < MIN_INTERVAL_MS) return false;
  this->pending = false;
  this->fired = true;
  this->last_fire_ms = now_ms;
  return true;
}
