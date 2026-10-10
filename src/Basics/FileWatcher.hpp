/* tells when files appear, disappear or move in a set of folders */
#pragma once

#include "Basics/Types.hpp"
#include <string>
#include <unordered_map>
#include <vector>

// Only names coming and going count, not a file's contents changing. Linux
// only (inotify); elsewhere Available() is false and Poll() never fires.
struct FileWatcher
{
  // Bursts (a git checkout, a build writing files) report once per this.
  static constexpr U64 MIN_INTERVAL_MS = 250;

  FileWatcher();
  ~FileWatcher();

  FileWatcher(const FileWatcher &) = delete;
  FileWatcher &operator=(const FileWatcher &) = delete;

  auto Available() const -> bool;
  // Watches exactly these folders, not their subfolders.
  auto SetDirs(const std::vector<std::string> &dirs) -> void;
  // Whether something changed since it last said so. After it fires, more
  // changes wait until MIN_INTERVAL_MS has passed.
  auto Poll(U64 now_ms) -> bool;

private:
  int fd = -1;
  std::unordered_map<std::string, int> watches;  // folder -> watch descriptor
  bool pending = false;
  bool fired = false;
  U64 last_fire_ms = 0;
};
