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

struct GitRepoInfo
{
  bool is_repo = false;
  std::string repo_root;
  std::string current_branch;
  std::vector<std::string> branches;
  std::vector<GitFileStatus> status_files;
  std::vector<GitCommitInfo> recent_commits;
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
  auto GetCommitFileDiff(std::string_view repo_root, std::string_view hash, std::string_view rel_path) -> std::string;
  // One entry per line of the file (0-indexed, matching BufferCurs::line),
  // in the file's current line order. Only meaningful for content that
  // matches what's on disk — callers should skip this for a dirty buffer.
  auto GetBlame(std::string_view repo_root, std::string_view rel_path) -> std::vector<GitBlameLine>;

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
  }

  // Remote forwarding
  void SetRemoteClient(::RemoteClient *client);
  auto GetRemoteClient() -> ::RemoteClient *;
};
