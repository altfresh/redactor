/* tells when files appear, disappear or move in a set of folders */
#pragma once

#include "Basics/Box.hpp"
#include "Basics/Types.hpp"
#include <string>
#include <string_view>
#include <vector>

struct FileWatcherImpl;

// Only names coming and going count, not a file's contents changing.
// Linux uses inotify; macOS uses FSEvents; Windows uses ReadDirectoryChangesW.
// Elsewhere Available() is false and Poll() never fires.
struct FileWatcher
{
  // Bursts (a git checkout, a build writing files) report once per this.
  static constexpr U64 MIN_INTERVAL_MS = 250;

  FileWatcher();
  ~FileWatcher();

  FileWatcher(const FileWatcher &) = delete;
  FileWatcher &operator=(const FileWatcher &) = delete;

  auto Available() const -> bool;
  // Watches exactly these folders (Linux) or recursively from the root folder (macOS/Windows).
  auto SetDirs(const std::vector<std::string> &dirs) -> void;
  // Whether something changed since it last said so. After it fires, more
  // changes wait until MIN_INTERVAL_MS has passed.
  auto Poll(U64 now_ms) -> bool;

  // Filter helpers
  static auto IsTransient(std::string_view name) -> bool;
  static auto IsPathExcluded(std::string_view path) -> bool;
  static auto IsRelativePathExcluded(std::string_view path, std::string_view root) -> bool;

private:
  Box<FileWatcherImpl> impl;
  bool pending = false;
  bool fired = false;
  U64 last_fire_ms = 0;
};
