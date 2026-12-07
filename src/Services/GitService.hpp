#pragma once

#include "Basics/Types.hpp"
#include <string>
#include <vector>
#include <optional>

struct RemoteClient;

struct GitFileStatus
{
  enum class State {
    UNMODIFIED,
    MODIFIED,
    STAGED,
    UNTRACKED,
    DELETED,
    RENAMED,
    CONFLICTED,
    IGNORED,
  };

  std::string path;
  State state = State::UNMODIFIED;
  bool is_staged = false;
};

struct GitCommitInfo
{
  std::string hash;
  std::string short_hash;
  std::string author;
  std::string date;
  std::string summary;
};

struct GitBlameLine
{
  std::string hash;
  std::string short_hash;
  std::string author;
  std::string summary;
  bool uncommitted = false; // git's synthetic all-zero "Not Committed Yet" entry
};

struct GitAheadBehind
{
  int ahead = 0;
  int behind = 0;
  bool has_upstream = false;
  std::string upstream_branch;
};

struct GitStashEntry
{
  std::string index_str; // e.g. "stash@{0}"
  std::string message;
  std::string date;
};

struct GitRepoInfo
{
  bool is_repo = false;
  std::string repo_root;
  std::string current_branch;
  std::vector<std::string> branches;
  std::vector<GitFileStatus> status_files;
  std::vector<GitCommitInfo> recent_commits;
  GitAheadBehind ahead_behind;
  std::vector<GitStashEntry> stashes;
};

namespace GitService
{
  auto DetectRepo(std::string_view search_path) -> std::optional<std::string>;
  auto GetRepoInfo(std::string_view repo_root, std::string_view ref = "") -> GitRepoInfo;
  auto GetStatus(std::string_view repo_root) -> std::vector<GitFileStatus>;
  auto GetCommits(std::string_view repo_root, int max_count = 20, std::string_view ref = "") -> std::vector<GitCommitInfo>;
  auto GetBranches(std::string_view repo_root, std::string &current_branch) -> std::vector<std::string>;
  auto StageFile(std::string_view repo_root, std::string_view rel_path) -> bool;
  auto UnstageFile(std::string_view repo_root, std::string_view rel_path) -> bool;
  auto StageAll(std::string_view repo_root) -> bool;
  auto Commit(std::string_view repo_root, std::string_view message) -> bool;
  auto SwitchBranch(std::string_view repo_root, std::string_view branch_name) -> bool;
  auto CreateBranch(std::string_view repo_root, std::string_view branch_name) -> bool;
  auto GetCommitDiff(std::string_view repo_root, std::string_view hash) -> std::string;
  auto GetFileDiff(std::string_view repo_root, std::string_view rel_path, bool staged = false) -> std::string;
  auto RevertFile(std::string_view repo_root, std::string_view rel_path) -> bool;
  // Commits that touched a specific file (git log --follow), newest first.
  auto GetFileHistory(std::string_view repo_root, std::string_view rel_path, int max_count = 20) -> std::vector<GitCommitInfo>;
  // Just the given file's changes within one commit, not the whole commit's diff.
  // Contents of `rel_path` (relative to the repo root) at HEAD; empty if the
  // file isn't tracked there.
  auto GetFileAtHead(std::string_view repo_root, std::string_view rel_path) -> std::string;
  // Every file that differs from HEAD or is untracked (not ignored), relative
  // to the repo root, one per file (untracked folders are listed file by
  // file; both sides of a rename). Local repositories only: empty for a remote one.
  auto GetChangedPaths(std::string_view repo_root) -> std::vector<std::string>;
  // Like GetFileAtHead, but nullopt when the file isn't in HEAD (an empty
  // committed file is ""). Local repositories only.
  auto GetCommittedFile(std::string_view repo_root, std::string_view rel_path) -> std::optional<std::string>;
  auto GetCommitFileDiff(std::string_view repo_root, std::string_view hash, std::string_view rel_path) -> std::string;
  // One entry per line of the file (0-indexed, matching BufferCurs::line),
  // in the file's current line order. Only meaningful for content that
  // matches what's on disk — callers should skip this for a dirty buffer.
  auto GetBlame(std::string_view repo_root, std::string_view rel_path) -> std::vector<GitBlameLine>;

  // Remote and sync operations
  auto GetAheadBehind(std::string_view repo_root) -> GitAheadBehind;
  auto GetStashes(std::string_view repo_root) -> std::vector<GitStashEntry>;
  auto Stash(std::string_view repo_root, std::string_view message = "") -> std::pair<bool, std::string>;
  auto StashPop(std::string_view repo_root, std::string_view stash_ref = "") -> std::pair<bool, std::string>;
  auto StashDrop(std::string_view repo_root, std::string_view stash_ref = "") -> std::pair<bool, std::string>;
  auto Fetch(std::string_view repo_root, std::string_view remote = "") -> std::pair<bool, std::string>;
  auto Pull(std::string_view repo_root, std::string_view remote = "", std::string_view branch = "") -> std::pair<bool, std::string>;
  auto Push(std::string_view repo_root, std::string_view remote = "", std::string_view branch = "", bool set_upstream = false) -> std::pair<bool, std::string>;

  // Host/Local direct git operations (bypasses any remote client to prevent loopback recursion)
  namespace Local
  {
    auto DetectRepo(std::string_view search_path) -> std::optional<std::string>;
    auto GetRepoInfo(std::string_view repo_root, std::string_view ref = "") -> GitRepoInfo;
    auto GetStatus(std::string_view repo_root) -> std::vector<GitFileStatus>;
    auto GetCommits(std::string_view repo_root, int max_count = 20, std::string_view ref = "") -> std::vector<GitCommitInfo>;
    auto GetBranches(std::string_view repo_root, std::string &current_branch) -> std::vector<std::string>;
    auto StageFile(std::string_view repo_root, std::string_view rel_path) -> bool;
    auto UnstageFile(std::string_view repo_root, std::string_view rel_path) -> bool;
    auto StageAll(std::string_view repo_root) -> bool;
    auto Commit(std::string_view repo_root, std::string_view message) -> bool;
    auto SwitchBranch(std::string_view repo_root, std::string_view branch_name) -> bool;
    auto CreateBranch(std::string_view repo_root, std::string_view branch_name) -> bool;
    auto GetCommitDiff(std::string_view repo_root, std::string_view hash) -> std::string;
    auto GetFileDiff(std::string_view repo_root, std::string_view rel_path, bool staged = false) -> std::string;
    auto GetAheadBehind(std::string_view repo_root) -> GitAheadBehind;
    auto GetStashes(std::string_view repo_root) -> std::vector<GitStashEntry>;
    auto Stash(std::string_view repo_root, std::string_view message = "") -> std::pair<bool, std::string>;
    auto StashPop(std::string_view repo_root, std::string_view stash_ref = "") -> std::pair<bool, std::string>;
    auto StashDrop(std::string_view repo_root, std::string_view stash_ref = "") -> std::pair<bool, std::string>;
    auto Fetch(std::string_view repo_root, std::string_view remote = "") -> std::pair<bool, std::string>;
    auto Pull(std::string_view repo_root, std::string_view remote = "", std::string_view branch = "") -> std::pair<bool, std::string>;
    auto Push(std::string_view repo_root, std::string_view remote = "", std::string_view branch = "", bool set_upstream = false) -> std::pair<bool, std::string>;
  }

  // Remote forwarding
  void SetRemoteClient(::RemoteClient *client);
  auto GetRemoteClient() -> ::RemoteClient *;
};
