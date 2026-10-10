#include "FileWatcher.hpp"
#include "Doctor/Doctor.hpp"
#include <string_view>
#include <unordered_set>

#if defined(__linux__) && !defined(__EMSCRIPTEN__)
#define FILE_WATCHER_INOTIFY 1
#include <sys/inotify.h>
#include <unistd.h>
#include <cerrno>
#include <cstring>
#endif

#ifdef FILE_WATCHER_INOTIFY
static constexpr uint32_t WATCH_MASK =
  IN_CREATE | IN_DELETE | IN_MOVED_FROM | IN_MOVED_TO | IN_DELETE_SELF | IN_MOVE_SELF;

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
#endif

FileWatcher::FileWatcher()
{
#ifdef FILE_WATCHER_INOTIFY
  this->fd = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
  if (this->fd < 0) {
    Doctor::LogError("FileWatcher: inotify_init1 failed: %s", strerror(errno));
  }
#endif
}

FileWatcher::~FileWatcher()
{
#ifdef FILE_WATCHER_INOTIFY
  if (this->fd >= 0) close(this->fd);  // drops its watches too
#endif
}

auto FileWatcher::Available() const -> bool
{
  return this->fd >= 0;
}

auto FileWatcher::SetDirs(const std::vector<std::string> &dirs) -> void
{
#ifdef FILE_WATCHER_INOTIFY
  if (this->fd < 0) return;
  std::unordered_set<std::string> wanted(dirs.begin(), dirs.end());
  for (auto it = this->watches.begin(); it != this->watches.end();) {
    if (!wanted.contains(it->first)) {
      inotify_rm_watch(this->fd, it->second);  // fails harmlessly if the folder is gone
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
      // Past fs.inotify.max_user_watches: the rest go unwatched.
      Doctor::LogError("FileWatcher: out of inotify watches at %s", dir.c_str());
      logged_limit = true;
    }
  }
#else
  (void)dirs;
#endif
}

auto FileWatcher::Poll(U64 now_ms) -> bool
{
#ifdef FILE_WATCHER_INOTIFY
  if (this->fd < 0) return false;
  alignas(inotify_event) char buf[4096];
  for (;;) {
    ssize_t len = read(this->fd, buf, sizeof(buf));
    if (len <= 0) break;  // EAGAIN: nothing more queued
    for (char *p = buf; p < buf + len;) {
      auto *event = (inotify_event *)p;
      // A removed watch's IN_IGNORED follows its folder's own event.
      std::string_view name = event->len ? std::string_view(event->name) : std::string_view();
      if (!(event->mask & IN_IGNORED) && !_IsTransient(name)) this->pending = true;
      p += sizeof(inotify_event) + event->len;
    }
  }
#endif
  if (!this->pending) return false;
  if (this->fired && now_ms - this->last_fire_ms < MIN_INTERVAL_MS) return false;
  this->pending = false;
  this->fired = true;
  this->last_fire_ms = now_ms;
  return true;
}
