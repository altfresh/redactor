#include "GitService.hpp"
#include "Doctor/Doctor.hpp"
#include <cstdio>
#include <memory>
#include <array>
#include <sstream>
#include <filesystem>

struct PcloseDeleter {
  void operator()(FILE *f) const {
    if (f) pclose(f);
  }
};

static std::string RunGitCmd(std::string_view repo_root, const std::string &args)
{
  std::string cmd = "git -C \"" + std::string(repo_root) + "\" " + args + " 2>/dev/null";
  std::array<char, 256> buffer;
  std::string result;
  std::unique_ptr<FILE, PcloseDeleter> pipe(popen(cmd.c_str(), "r"));
  if (!pipe) {
    return "";
  }
  while (fgets(buffer.data(), buffer.size(), pipe.get()) != nullptr) {
    result += buffer.data();
  }
  return result;
}

static bool RunGitAction(std::string_view repo_root, const std::string &args)
{
  std::string cmd = "git -C \"" + std::string(repo_root) + "\" " + args + " >/dev/null 2>&1";
  int ret = system(cmd.c_str());
  return (ret == 0);
}

auto GitService::DetectRepo(std::string_view search_path) -> std::optional<std::string>
{
  if (search_path.empty()) return std::nullopt;
  std::string out = RunGitCmd(search_path, "rev-parse --show-toplevel");
  while (!out.empty() && (out.back() == '\n' || out.back() == '\r')) {
    out.pop_back();
  }
  if (!out.empty() && std::filesystem::is_directory(out)) {
    return out;
  }
  return std::nullopt;
}

auto GitService::GetStatus(std::string_view repo_root) -> std::vector<GitFileStatus>
{
  std::vector<GitFileStatus> result;
  std::string raw = RunGitCmd(repo_root, "status --porcelain --ignored");
  std::istringstream stream(raw);
  std::string line;

  while (std::getline(stream, line)) {
    if (line.size() < 4) continue;
    char staged_code = line[0];
    char unstaged_code = line[1];
    std::string path = line.substr(3);

    if (staged_code == '!' && unstaged_code == '!') {
      GitFileStatus st;
      st.path = path;
      if (!st.path.empty() && st.path.back() == '/') {
        st.path.pop_back(); // Remove trailing slash for directories
      }
      st.state = GitFileStatus::State::IGNORED;
      result.push_back(st);
      continue;
    }

    // Staged status
    if (staged_code != ' ' && staged_code != '?' && staged_code != '!') {
      GitFileStatus st;
      st.path = path;
      st.is_staged = true;
      if (staged_code == 'A') st.state = GitFileStatus::State::STAGED;
      else if (staged_code == 'M') st.state = GitFileStatus::State::MODIFIED;
      else if (staged_code == 'D') st.state = GitFileStatus::State::DELETED;
      else if (staged_code == 'R') st.state = GitFileStatus::State::RENAMED;
      else st.state = GitFileStatus::State::MODIFIED;
      result.push_back(st);
    }

    // Working directory status
    if (unstaged_code != ' ' && unstaged_code != '\0') {
      GitFileStatus st;
      st.path = path;
      st.is_staged = false;
      if (unstaged_code == '?') st.state = GitFileStatus::State::UNTRACKED;
      else if (unstaged_code == 'M') st.state = GitFileStatus::State::MODIFIED;
      else if (unstaged_code == 'D') st.state = GitFileStatus::State::DELETED;
      else st.state = GitFileStatus::State::MODIFIED;
      result.push_back(st);
    }
  }

  return result;
}

// Shared by GetCommits/GetFileHistory — both use the same "%H|%h|%an|%ar|%s"
// --pretty=format, just with a different `git log` filter in front.
static std::vector<GitCommitInfo> ParseCommitLog(const std::string &raw)
{
  std::vector<GitCommitInfo> commits;
  std::istringstream stream(raw);
  std::string line;

  while (std::getline(stream, line)) {
    if (line.empty()) continue;
    std::vector<std::string> parts;
    size_t start = 0;
    while (start < line.size()) {
      size_t bar = line.find('|', start);
      if (bar == std::string::npos) {
        parts.push_back(line.substr(start));
        break;
      }
      parts.push_back(line.substr(start, bar - start));
      start = bar + 1;
    }

    if (parts.size() >= 5) {
      commits.push_back({
        .hash = parts[0],
        .short_hash = parts[1],
        .author = parts[2],
        .date = parts[3],
        .summary = parts[4]
      });
    }
  }

  return commits;
}

auto GitService::GetCommits(std::string_view repo_root, int max_count, std::string_view ref) -> std::vector<GitCommitInfo>
{
  std::string cmd = "log -n " + std::to_string(max_count) + " --pretty=format:\"%H|%h|%an|%ar|%s\"";
  std::string escaped_ref;
  for (char c : ref) {
    if (c == '"' || c == '\\' || c == '$' || c == '`') continue;
    escaped_ref += c;
  }
  if (!escaped_ref.empty()) {
    cmd += " \"" + escaped_ref + "\" --";
  }
  std::string raw = RunGitCmd(repo_root, cmd);
  return ParseCommitLog(raw);
}

auto GitService::GetFileHistory(std::string_view repo_root, std::string_view rel_path, int max_count) -> std::vector<GitCommitInfo>
{
  std::string raw = RunGitCmd(repo_root, "log --follow -n " + std::to_string(max_count) +
    " --pretty=format:\"%H|%h|%an|%ar|%s\" -- \"" + std::string(rel_path) + "\"");
  return ParseCommitLog(raw);
}

auto GitService::GetCommitFileDiff(std::string_view repo_root, std::string_view hash, std::string_view rel_path) -> std::string
{
  return RunGitCmd(repo_root, "show " + std::string(hash) + " -- \"" + std::string(rel_path) + "\"");
}

auto GitService::GetBlame(std::string_view repo_root, std::string_view rel_path) -> std::vector<GitBlameLine>
{
  std::vector<GitBlameLine> result;
  // --line-porcelain repeats the full commit metadata for every single
  // line (rather than only on a commit's first appearance, like plain -p),
  // which is more verbose but means each entry can be parsed independently
  // without tracking previously-seen commits across the whole file.
  std::string raw = RunGitCmd(repo_root, "blame --line-porcelain -- \"" + std::string(rel_path) + "\"");
  std::istringstream stream(raw);
  std::string line;

  GitBlameLine current;
  bool have_header = false;

  while (std::getline(stream, line)) {
    if (!line.empty() && line[0] == '\t') {
      if (have_header) {
        result.push_back(current);
      }
      current = {};
      have_header = false;
      continue;
    }

    if (!have_header) {
      // Header: "<40-char hash> <orig-line> <final-line> [<num-lines>]"
      std::istringstream hs(line);
      std::string hash_tok;
      hs >> hash_tok;
      if (hash_tok.size() == 40) {
        current.hash = hash_tok;
        current.short_hash = hash_tok.substr(0, 7);
        current.uncommitted = (hash_tok.find_first_not_of('0') == std::string::npos);
        have_header = true;
      }
    } else if (line.rfind("author ", 0) == 0) {
      current.author = line.substr(7);
    } else if (line.rfind("summary ", 0) == 0) {
      current.summary = line.substr(8);
    }
  }

  return result;
}

auto GitService::GetBranches(std::string_view repo_root, std::string &current_branch) -> std::vector<std::string>
{
  std::vector<std::string> branches;
  std::string raw = RunGitCmd(repo_root, "branch --no-color");
  std::istringstream stream(raw);
  std::string line;

  while (std::getline(stream, line)) {
    if (line.empty()) continue;
    bool is_current = (line[0] == '*');
    std::string bname = line.substr(2);
    while (!bname.empty() && (bname.back() == '\r' || bname.back() == ' ')) bname.pop_back();
    if (!bname.empty()) {
      branches.push_back(bname);
      if (is_current) {
        current_branch = bname;
      }
    }
  }

  return branches;
}

auto GitService::StageFile(std::string_view repo_root, std::string_view rel_path) -> bool
{
  return RunGitAction(repo_root, "add \"" + std::string(rel_path) + "\"");
}

auto GitService::UnstageFile(std::string_view repo_root, std::string_view rel_path) -> bool
{
  return RunGitAction(repo_root, "restore --staged \"" + std::string(rel_path) + "\"");
}

auto GitService::StageAll(std::string_view repo_root) -> bool
{
  return RunGitAction(repo_root, "add -A");
}

auto GitService::Commit(std::string_view repo_root, std::string_view message) -> bool
{
  std::string escaped_msg;
  for (char c : message) {
    if (c == '"' || c == '\\') escaped_msg += '\\';
    escaped_msg += c;
  }
  return RunGitAction(repo_root, "commit -m \"" + escaped_msg + "\"");
}

auto GitService::SwitchBranch(std::string_view repo_root, std::string_view branch_name) -> bool
{
  return RunGitAction(repo_root, "switch \"" + std::string(branch_name) + "\"");
}

auto GitService::CreateBranch(std::string_view repo_root, std::string_view branch_name) -> bool
{
  return RunGitAction(repo_root, "branch \"" + std::string(branch_name) + "\"");
}

auto GitService::GetCommitDiff(std::string_view repo_root, std::string_view hash) -> std::string
{
  return RunGitCmd(repo_root, "show " + std::string(hash));
}

auto GitService::GetFileDiff(std::string_view repo_root, std::string_view rel_path, bool staged) -> std::string
{
  std::string flag = staged ? "--staged " : "";
  std::string out = RunGitCmd(repo_root, "diff " + flag + "-- \"" + std::string(rel_path) + "\"");
  if (out.empty() && !staged) {
    out = RunGitCmd(repo_root, "diff --no-index -- /dev/null \"" + std::string(rel_path) + "\"");
  }
  return out;
}

auto GitService::RevertFile(std::string_view repo_root, std::string_view rel_path) -> bool
{
  // First attempt: checkout from HEAD (discards both staged and unstaged changes for tracked files)
  bool ok = RunGitAction(repo_root, "checkout HEAD -- \"" + std::string(rel_path) + "\"");
  if (!ok) {
    // Fallback: checkout -- without HEAD (useful if initial commit has not been made yet)
    ok = RunGitAction(repo_root, "checkout -- \"" + std::string(rel_path) + "\"");
  }
  if (!ok) {
    // Untracked file: clean it
    ok = RunGitAction(repo_root, "clean -f -- \"" + std::string(rel_path) + "\"");
  }
  if (!ok) {
    std::error_code ec;
    std::filesystem::path full = std::filesystem::path(repo_root) / rel_path;
    ok = std::filesystem::remove(full, ec);
  }
  return ok;
}

auto GitService::GetRepoInfo(std::string_view repo_root, std::string_view ref) -> GitRepoInfo
{
  GitRepoInfo info;
  info.is_repo = true;
  info.repo_root = std::string(repo_root);
  info.branches = GetBranches(repo_root, info.current_branch);
  info.status_files = GetStatus(repo_root);
  info.recent_commits = GetCommits(repo_root, 15, ref);
  return info;
}
