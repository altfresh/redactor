#pragma once

#include "Basics/Types.hpp"
#include <string>
#include <vector>
#include <optional>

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
  auto GetRepoInfo(std::string_view repo_root) -> GitRepoInfo;
  auto GetStatus(std::string_view repo_root) -> std::vector<GitFileStatus>;
  auto GetCommits(std::string_view repo_root, int max_count = 20) -> std::vector<GitCommitInfo>;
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
};
