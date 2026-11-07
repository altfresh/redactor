#include "GitHost.hpp"
#include "LuaRunner.hpp"
#include "Basics/Text.hpp"
#include <charconv>
#include <filesystem>
#include "Doctor/Doctor.hpp"

auto ParseGitStatusText(std::string_view text) -> GitStatusPayload
{
  GitStatusPayload out;
  for (std::string_view line : NonEmptyLines(text)) {
    std::vector<std::string_view> cols = SplitTabs(line);
    if (cols.empty()) continue;
    if (cols[0] == "branch" && cols.size() >= 5) {
      out.has_branch = true;
      out.branch = std::string(cols[1]);
      int ahead = 0, behind = 0;
      std::from_chars(cols[2].data(), cols[2].data() + cols[2].size(), ahead);
      std::from_chars(cols[3].data(), cols[3].data() + cols[3].size(), behind);
      out.ahead = ahead;
      out.behind = behind;
      out.upstream = std::string(cols[4]);
    } else if (cols[0] == "file" && cols.size() >= 4) {
      GitStatusFileRow row;
      row.staged = (cols[1] == "1");
      row.state = std::string(cols[2]);
      row.path = std::string(cols[3]);
      out.files.push_back(std::move(row));
    }
  }
  return out;
}

auto ParseGitBranchesText(std::string_view text) -> GitBranchesPayload
{
  GitBranchesPayload out;
  for (std::string_view line : NonEmptyLines(text)) {
    size_t tab = line.find('\t');
    if (tab == std::string_view::npos) continue;
    std::string_view key = line.substr(0, tab);
    std::string_view val = line.substr(tab + 1);
    if (key == "current") {
      out.has_current = true;
      out.current = std::string(val);
    } else if (key == "branch") {
      out.branches.emplace_back(val);
    }
  }
  return out;
}

auto ParseGitCommitsText(std::string_view text) -> std::vector<GitCommitRow>
{
  std::vector<GitCommitRow> out;
  for (std::string_view line : NonEmptyLines(text)) {
    std::vector<std::string_view> cols = SplitTabs(line);
    if (cols.size() < 5) continue;
    out.push_back({std::string(cols[0]), std::string(cols[1]), std::string(cols[2]), std::string(cols[3]), std::string(cols[4])});
  }
  return out;
}

auto ParseGitStashesText(std::string_view text) -> std::vector<GitStashRow>
{
  std::vector<GitStashRow> out;
  for (std::string_view line : NonEmptyLines(text)) {
    std::vector<std::string_view> cols = SplitTabs(line);
    if (cols.size() < 3) continue;
    out.push_back({std::string(cols[0]), std::string(cols[1]), std::string(cols[2])});
  }
  return out;
}

auto GitFileStateStr(GitFileStatus::State state) -> std::string
{
  switch (state) {
  case GitFileStatus::State::UNMODIFIED: return "unmodified";
  case GitFileStatus::State::MODIFIED:   return "modified";
  case GitFileStatus::State::STAGED:     return "staged";
  case GitFileStatus::State::UNTRACKED:  return "untracked";
  case GitFileStatus::State::DELETED:    return "deleted";
  case GitFileStatus::State::RENAMED:    return "renamed";
  case GitFileStatus::State::CONFLICTED: return "conflicted";
  case GitFileStatus::State::IGNORED:    return "ignored";
  }
  return "unmodified";
}

auto GitStatusText(const std::string &branch, const GitAheadBehind &ab, const std::vector<GitFileStatus> &files) -> std::string
{
  std::string text = "branch\t" + branch + "\t" + std::to_string(ab.ahead) + "\t" + std::to_string(ab.behind) + "\t" + ab.upstream_branch + "\n";
  for (const GitFileStatus &f : files) {
    text += "file\t" + std::string(f.is_staged ? "1" : "0") + "\t" + GitFileStateStr(f.state) + "\t" + f.path + "\n";
  }
  return text;
}

auto GitBranchesText(const std::string &current_branch, const std::vector<std::string> &branches) -> std::string
{
  std::string text = "current\t" + current_branch + "\n";
  for (const std::string &b : branches) {
    text += "branch\t" + b + "\n";
  }
  return text;
}

auto GitCommitsText(const std::vector<GitCommitInfo> &commits) -> std::string
{
  std::string text;
  for (const GitCommitInfo &c : commits) {
    std::string summary = c.summary;
    for (char &ch : summary) {
      if (ch == '\t' || ch == '\n' || ch == '\r') ch = ' ';
    }
    text += c.hash + "\t" + c.short_hash + "\t" + c.author + "\t" + c.date + "\t" + summary + "\n";
  }
  return text;
}

auto GitStashesText(const std::vector<GitStashEntry> &stashes) -> std::string
{
  std::string text;
  for (const GitStashEntry &s : stashes) {
    std::string msg = s.message;
    for (char &ch : msg) {
      if (ch == '\t' || ch == '\n' || ch == '\r') ch = ' ';
    }
    text += s.index_str + "\t" + s.date + "\t" + msg + "\n";
  }
  return text;
}

GitHost::GitHost()
{
  detect_repo = [](std::string_view p) { return GitService::DetectRepo(p); };
  get_status = [](std::string_view r) { return GitService::GetStatus(r); };
  get_commits = [](std::string_view r, int max_c, std::string_view ref) { return GitService::GetCommits(r, max_c, ref); };
  get_branches = [](std::string_view r, std::string &cur) { return GitService::GetBranches(r, cur); };
  stage_file = [](std::string_view r, std::string_view p) { return GitService::StageFile(r, p); };
  unstage_file = [](std::string_view r, std::string_view p) { return GitService::UnstageFile(r, p); };
  stage_all = [](std::string_view r) { return GitService::StageAll(r); };
  commit_fn = [](std::string_view r, std::string_view m) { return GitService::Commit(r, m); };
  switch_branch = [](std::string_view r, std::string_view b) { return GitService::SwitchBranch(r, b); };
  create_branch = [](std::string_view r, std::string_view b) { return GitService::CreateBranch(r, b); };
  stash_fn = [](std::string_view r, std::string_view m) { return GitService::Stash(r, m); };
  stash_pop = [](std::string_view r, std::string_view s) { return GitService::StashPop(r, s); };
  stash_drop = [](std::string_view r, std::string_view s) { return GitService::StashDrop(r, s); };
  fetch_fn = [](std::string_view r, std::string_view rem) { return GitService::Fetch(r, rem); };
  pull_fn = [](std::string_view r, std::string_view rem, std::string_view b) { return GitService::Pull(r, rem, b); };
  push_fn = [](std::string_view r, std::string_view rem, std::string_view b, bool up) { return GitService::Push(r, rem, b, up); };
  discard_file = [](std::string_view r, std::string_view p) { return GitService::RevertFile(r, p); };
  get_commit_diff = [](std::string_view r, std::string_view h) { return GitService::GetCommitDiff(r, h); };
  get_file_diff = [](std::string_view r, std::string_view p, bool st) { return GitService::GetFileDiff(r, p, st); };
  get_ahead_behind = [](std::string_view r) { return GitService::GetAheadBehind(r); };
  get_stashes = [](std::string_view r) { return GitService::GetStashes(r); };
  get_file_history = [](std::string_view r, std::string_view p, int max_c) { return GitService::GetFileHistory(r, p, max_c); };
  get_commit_file_diff = [](std::string_view r, std::string_view h, std::string_view p) { return GitService::GetCommitFileDiff(r, h, p); };
}

GitHost::~GitHost() = default;

auto GitHost::GrantOf(const std::string &plugin) const -> Grant
{
  if (trusted_plugins.contains(plugin)) return Grant::GRANTED;
  auto it = grants.find(plugin);
  return it == grants.end() ? Grant::UNASKED : it->second;
}

bool GitHost::Permitted(const UmkaRunner &runner) const
{
  return Available() && runner.Has(Capability::GIT) && GrantOf(runner.plugin_name) != Grant::DENIED;
}

bool GitHost::IsInsideRepo(std::string_view rel_path)
{
  std::filesystem::path rel(rel_path);
  bool inside = !rel_path.empty() && rel.is_relative();
  for (const auto &part : rel) inside = inside && part != "..";
  return inside;
}

// The path under the repository root, for a plugin that was allowed Git.
static std::string _RepoFile(const GitHost &host, const std::string &plugin, void *window, std::string_view rel_path)
{
  if (host.GrantOf(plugin) != GitHost::Grant::GRANTED || !GitHost::IsInsideRepo(rel_path)) return "";
  if (!host.cwd_of || !host.detect_repo) return "";
  std::string folder = host.cwd_of(window);
  if (folder.empty()) return "";  // no folder open: no project, no repository
  auto root = host.detect_repo(folder);
  if (!root) return "";
  return (std::filesystem::path(*root) / rel_path).string();
}

std::string GitHost::RepoFilePath(const UmkaRunner &runner, void *window, std::string_view rel_path) const
{
  return Permitted(runner) ? _RepoFile(*this, runner.plugin_name, window, rel_path) : "";
}

std::string GitHost::RepoFilePath(const LuaRunner &runner, void *window, std::string_view rel_path) const
{
  return Permitted(runner) ? _RepoFile(*this, runner.plugin_name, window, rel_path) : "";
}

std::string GitHost::ActiveRepoFile(const std::string &plugin, void *window) const
{
  if (!active_file || !window || GrantOf(plugin) != Grant::GRANTED) return "";
  return active_file(window);
}

bool GitHost::Submit(const RefCnt<UmkaRunner> &runner, void *window, GitRequest request)
{
  if (!runner || !Available() || !runner->Has(Capability::GIT)) return false;

  Pending pending = queue.NewPending(runner, window, std::move(request));
  umka_askers[pending.plugin] = runner;

  switch (GrantOf(pending.plugin)) {
  case Grant::GRANTED:
    Start(std::move(pending));
    break;
  case Grant::DENIED: {
    int id = pending.request.req_id;
    queue.Finish(std::move(pending), {"denied", id, "The user did not allow this plugin to use Git"});
    break;
  }
  case Grant::UNASKED:
    if (!ask_consent) {
      int id = pending.request.req_id;
      queue.Finish(std::move(pending), {"denied", id, "No way to ask the user"});
      break;
    }
    grants[pending.plugin] = Grant::ASKING;
    waiting_for_consent.push_back(pending);
    ask_consent(window, pending.plugin);
    break;
  case Grant::ASKING:
    waiting_for_consent.push_back(std::move(pending));
    break;
  }
  return true;
}

bool GitHost::Permitted(const LuaRunner &runner) const
{
  return Available() && runner.Has(Capability::GIT) && GrantOf(runner.plugin_name) != Grant::DENIED;
}

bool GitHost::Submit(const RefCnt<LuaRunner> &runner, void *window, GitRequest request)
{
  if (!runner || !Available() || !runner->Has(Capability::GIT)) return false;

  Pending pending = queue.NewPending(runner, window, std::move(request));
  lua_askers[pending.plugin] = runner;

  switch (GrantOf(pending.plugin)) {
  case Grant::GRANTED:
    Start(std::move(pending));
    break;
  case Grant::DENIED: {
    int id = pending.request.req_id;
    queue.Finish(std::move(pending), {"denied", id, "The user did not allow this plugin to use Git"});
    break;
  }
  case Grant::UNASKED:
    if (!ask_consent) {
      int id = pending.request.req_id;
      queue.Finish(std::move(pending), {"denied", id, "No way to ask the user"});
      break;
    }
    grants[pending.plugin] = Grant::ASKING;
    waiting_for_consent.push_back(pending);
    ask_consent(window, pending.plugin);
    break;
  case Grant::ASKING:
    waiting_for_consent.push_back(std::move(pending));
    break;
  }
  return true;
}

void GitHost::Answer(const std::string &plugin, bool granted)
{
  if (GrantOf(plugin) != Grant::ASKING) return;
  grants[plugin] = granted ? Grant::GRANTED : Grant::DENIED;
  Doctor::At("Proc").Info("plugin '%s' %s access to Git", plugin.c_str(), granted ? "was given" : "was refused");

  std::vector<Pending> mine;
  for (auto it = waiting_for_consent.begin(); it != waiting_for_consent.end();) {
    if (it->plugin == plugin) {
      mine.push_back(std::move(*it));
      it = waiting_for_consent.erase(it);
    } else {
      ++it;
    }
  }
  for (Pending &pending : mine) {
    if (granted) Start(std::move(pending));
    else queue.Finish(pending, {"denied", pending.request.req_id, "The user did not allow this plugin to use Git"});
  }
}

void GitHost::Reload(const std::string &plugin)
{
  queue.Reload(plugin);
}

void GitHost::ForgetWindow(void *window)
{
  queue.ForgetWindow(window);
  std::erase_if(waiting_for_consent, [&](const Pending &p) { return p.window == window; });
  for (auto &[plugin, grant] : grants) {
    if (grant != Grant::ASKING) continue;
    bool still_waiting = false;
    for (const Pending &p : waiting_for_consent) still_waiting |= p.plugin == plugin;
    if (!still_waiting) grant = Grant::UNASKED;
  }
}

void GitHost::Start(Pending pending)
{
  std::string cwd = cwd_of ? cwd_of(pending.window) : "";

  auto detect = detect_repo;
  auto status_fn = get_status;
  auto commits_fn = get_commits;
  auto branches_fn = get_branches;
  auto stage_f = stage_file;
  auto unstage_f = unstage_file;
  auto stage_a = stage_all;
  auto com_fn = commit_fn;
  auto sw_branch = switch_branch;
  auto cr_branch = create_branch;
  auto st_fn = stash_fn;
  auto st_pop = stash_pop;
  auto st_drop = stash_drop;
  auto f_fn = fetch_fn;
  auto p_fn = pull_fn;
  auto pu_fn = push_fn;
  auto diff_fn = get_file_diff;
  auto ab_fn = get_ahead_behind;
  auto stashes_fn = get_stashes;
  auto discard_fn = discard_file;
  auto commit_diff_fn = get_commit_diff;
  auto history_fn = get_file_history;
  auto commit_file_diff_fn = get_commit_file_diff;

  auto work = [cwd, detect, status_fn, commits_fn, branches_fn,
               stage_f, unstage_f, stage_a, com_fn, sw_branch, cr_branch,
               st_fn, st_pop, st_drop, f_fn, p_fn, pu_fn, diff_fn, ab_fn, stashes_fn, discard_fn, commit_diff_fn,
               history_fn, commit_file_diff_fn](GitResult &out, const GitRequest &request) {
    out.req_id = request.req_id;

    // No folder open: no project. Git isn't run at all, rather than in
    // whatever folder the app happened to be started from.
    if (cwd.empty()) {
      out.kind = "error";
      out.payload = "No folder is open";
      return;
    }
    std::optional<std::string> repo_root = detect ? detect(cwd) : std::nullopt;
    if (!repo_root || repo_root->empty()) {
      out.kind = "error";
      out.payload = "Not a git repository";
      return;
    }

    const std::string &root = *repo_root;

    switch (request.kind) {
    case GitRequest::Kind::STATUS: {
      std::string current_branch;
      if (branches_fn) branches_fn(root, current_branch);
      GitAheadBehind ab = ab_fn ? ab_fn(root) : GitAheadBehind{};
      std::vector<GitFileStatus> files = status_fn ? status_fn(root) : std::vector<GitFileStatus>{};
      out.kind = "status";
      out.payload = GitStatusText(current_branch, ab, files);
      return;
    }
    case GitRequest::Kind::BRANCHES: {
      std::string current_branch;
      std::vector<std::string> branches = branches_fn ? branches_fn(root, current_branch) : std::vector<std::string>{};
      out.kind = "branches";
      out.payload = GitBranchesText(current_branch, branches);
      return;
    }
    case GitRequest::Kind::COMMITS: {
      std::vector<GitCommitInfo> commits = commits_fn ? commits_fn(root, request.max_count, request.ref) : std::vector<GitCommitInfo>{};
      out.kind = "commits";
      out.payload = GitCommitsText(commits);
      return;
    }
    case GitRequest::Kind::STASHES: {
      std::vector<GitStashEntry> stashes = stashes_fn ? stashes_fn(root) : std::vector<GitStashEntry>{};
      out.kind = "stashes";
      out.payload = GitStashesText(stashes);
      return;
    }
    case GitRequest::Kind::DIFF: {
      std::string diff = diff_fn ? diff_fn(root, request.path, request.staged) : "";
      out.kind = "diff";
      out.payload = std::move(diff);
      return;
    }
    case GitRequest::Kind::SHOW_COMMIT: {
      out.kind = "diff";
      out.payload = commit_diff_fn ? commit_diff_fn(root, request.ref) : "";
      return;
    }
    case GitRequest::Kind::FILE_HISTORY: {
      if (!IsInsideRepo(request.path)) {
        out.kind = "error";
        out.payload = "Not a file in the repository: " + request.path;
        return;
      }
      std::vector<GitCommitInfo> commits = history_fn ? history_fn(root, request.path, request.max_count) : std::vector<GitCommitInfo>{};
      out.kind = "file_history";
      out.payload = GitCommitsText(commits);
      return;
    }
    case GitRequest::Kind::SHOW_COMMIT_FILE: {
      if (!IsInsideRepo(request.path)) {
        out.kind = "error";
        out.payload = "Not a file in the repository: " + request.path;
        return;
      }
      out.kind = "diff";
      out.payload = commit_file_diff_fn ? commit_file_diff_fn(root, request.ref, request.path) : "";
      return;
    }
    case GitRequest::Kind::DISCARD: {
      // Throws away work, so only a path inside the repository is accepted.
      bool ok = IsInsideRepo(request.path) && discard_fn && discard_fn(root, request.path);
      if (ok) {
        out.kind = "discard";
        out.payload = "ok";
      } else {
        out.kind = "error";
        out.payload = "Failed to discard changes: " + request.path;
      }
      return;
    }
    case GitRequest::Kind::STAGE: {
      bool ok = stage_f ? stage_f(root, request.path) : false;
      if (ok) {
        out.kind = "stage";
        out.payload = "ok";
      } else {
        out.kind = "error";
        out.payload = "Failed to stage file: " + request.path;
      }
      return;
    }
    case GitRequest::Kind::UNSTAGE: {
      bool ok = unstage_f ? unstage_f(root, request.path) : false;
      if (ok) {
        out.kind = "unstage";
        out.payload = "ok";
      } else {
        out.kind = "error";
        out.payload = "Failed to unstage file: " + request.path;
      }
      return;
    }
    case GitRequest::Kind::STAGE_ALL: {
      bool ok = stage_a ? stage_a(root) : false;
      if (ok) {
        out.kind = "stage_all";
        out.payload = "ok";
      } else {
        out.kind = "error";
        out.payload = "Failed to stage all files";
      }
      return;
    }
    case GitRequest::Kind::COMMIT: {
      bool ok = com_fn ? com_fn(root, request.message) : false;
      if (ok) {
        out.kind = "commit";
        out.payload = "ok";
      } else {
        out.kind = "error";
        out.payload = "Failed to commit";
      }
      return;
    }
    case GitRequest::Kind::SWITCH_BRANCH: {
      bool ok = sw_branch ? sw_branch(root, request.branch) : false;
      if (ok) {
        out.kind = "switch_branch";
        out.payload = "ok";
      } else {
        out.kind = "error";
        out.payload = "Failed to switch to branch: " + request.branch;
      }
      return;
    }
    case GitRequest::Kind::CREATE_BRANCH: {
      bool ok = cr_branch ? cr_branch(root, request.branch) : false;
      if (ok) {
        out.kind = "create_branch";
        out.payload = "ok";
      } else {
        out.kind = "error";
        out.payload = "Failed to create branch: " + request.branch;
      }
      return;
    }
    case GitRequest::Kind::STASH: {
      auto [ok, msg] = st_fn ? st_fn(root, request.message) : std::pair<bool, std::string>{false, "Stash failed"};
      if (ok) {
        out.kind = "stash";
        out.payload = msg.empty() ? "ok" : msg;
      } else {
        out.kind = "error";
        out.payload = msg.empty() ? "Stash failed" : msg;
      }
      return;
    }
    case GitRequest::Kind::STASH_POP: {
      auto [ok, msg] = st_pop ? st_pop(root, request.ref) : std::pair<bool, std::string>{false, "Stash pop failed"};
      if (ok) {
        out.kind = "stash_pop";
        out.payload = msg.empty() ? "ok" : msg;
      } else {
        out.kind = "error";
        out.payload = msg.empty() ? "Stash pop failed" : msg;
      }
      return;
    }
    case GitRequest::Kind::STASH_DROP: {
      auto [ok, msg] = st_drop ? st_drop(root, request.ref) : std::pair<bool, std::string>{false, "Stash drop failed"};
      if (ok) {
        out.kind = "stash_drop";
        out.payload = msg.empty() ? "ok" : msg;
      } else {
        out.kind = "error";
        out.payload = msg.empty() ? "Stash drop failed" : msg;
      }
      return;
    }
    case GitRequest::Kind::FETCH: {
      auto [ok, msg] = f_fn ? f_fn(root, request.remote) : std::pair<bool, std::string>{false, "Fetch failed"};
      if (ok) {
        out.kind = "fetch";
        out.payload = msg.empty() ? "ok" : msg;
      } else {
        out.kind = "error";
        out.payload = msg.empty() ? "Fetch failed" : msg;
      }
      return;
    }
    case GitRequest::Kind::PULL: {
      auto [ok, msg] = p_fn ? p_fn(root, request.remote, request.branch) : std::pair<bool, std::string>{false, "Pull failed"};
      if (ok) {
        out.kind = "pull";
        out.payload = msg.empty() ? "ok" : msg;
      } else {
        out.kind = "error";
        out.payload = msg.empty() ? "Pull failed" : msg;
      }
      return;
    }
    case GitRequest::Kind::PUSH: {
      auto [ok, msg] = pu_fn ? pu_fn(root, request.remote, request.branch, request.set_upstream)
                             : std::pair<bool, std::string>{false, "Push failed"};
      if (ok) {
        out.kind = "push";
        out.payload = msg.empty() ? "ok" : msg;
      } else {
        out.kind = "error";
        out.payload = msg.empty() ? "Push failed" : msg;
      }
      return;
    }
    }
  };

  queue.Start(pool, std::move(pending), work);
}

void GitHost::Pump(void *window, const Deliver &deliver, const DeliverLua &deliver_lua)
{
  queue.Pump(window, deliver, [&](const RefCnt<LuaRunner> &runner, const GitResult &result, const Queue::Pending &) {
    if (deliver_lua) deliver_lua(runner, result);
  });
}

void GitHost::NotifyChanged(void *window)
{
  changed_windows.insert(window);
}

void GitHost::PumpChanged(void *window, const DeliverChanged &deliver, const DeliverChangedLua &deliver_lua)
{
  if (!changed_windows.erase(window)) return;

  // Only plugins the user allowed hear about the repository state. Collected first: a
  // callback may ask Git again, which adds to these maps.
  std::vector<RefCnt<UmkaRunner>> umka_now;
  for (auto &[plugin, weak] : umka_askers) {
    if (GrantOf(plugin) != Grant::GRANTED) continue;
    if (RefCnt<UmkaRunner> runner = weak.Lock()) umka_now.push_back(runner);
  }
  std::vector<RefCnt<LuaRunner>> lua_now;
  for (auto &[plugin, weak] : lua_askers) {
    if (GrantOf(plugin) != Grant::GRANTED) continue;
    if (RefCnt<LuaRunner> runner = weak.Lock()) lua_now.push_back(runner);
  }
  if (deliver) for (const RefCnt<UmkaRunner> &runner : umka_now) deliver(runner);
  if (deliver_lua) for (const RefCnt<LuaRunner> &runner : lua_now) deliver_lua(runner);
}

// Request builders for the script APIs (Lua and Umka): each binding unmarshals its
// own arguments and calls one of these, so the operation and the fields it sets live once.
auto GitStatusRequest(int req_id) -> GitRequest
{
  GitRequest req;
  req.kind = GitRequest::Kind::STATUS;
  req.req_id = req_id;
  return req;
}

auto GitBranchesRequest(int req_id) -> GitRequest
{
  GitRequest req;
  req.kind = GitRequest::Kind::BRANCHES;
  req.req_id = req_id;
  return req;
}

auto GitCommitsRequest(int req_id, int max_count, std::string ref) -> GitRequest
{
  GitRequest req;
  req.kind = GitRequest::Kind::COMMITS;
  req.req_id = req_id;
  req.max_count = max_count;
  req.ref = std::move(ref);
  return req;
}

auto GitStashesRequest(int req_id) -> GitRequest
{
  GitRequest req;
  req.kind = GitRequest::Kind::STASHES;
  req.req_id = req_id;
  return req;
}

auto GitDiffRequest(int req_id, std::string path, bool staged) -> GitRequest
{
  GitRequest req;
  req.kind = GitRequest::Kind::DIFF;
  req.req_id = req_id;
  req.path = std::move(path);
  req.staged = staged;
  return req;
}

auto GitStageFileRequest(int req_id, std::string path) -> GitRequest
{
  GitRequest req;
  req.kind = GitRequest::Kind::STAGE;
  req.req_id = req_id;
  req.path = std::move(path);
  return req;
}

auto GitUnstageFileRequest(int req_id, std::string path) -> GitRequest
{
  GitRequest req;
  req.kind = GitRequest::Kind::UNSTAGE;
  req.req_id = req_id;
  req.path = std::move(path);
  return req;
}

auto GitDiscardFileRequest(int req_id, std::string path) -> GitRequest
{
  GitRequest req;
  req.kind = GitRequest::Kind::DISCARD;
  req.req_id = req_id;
  req.path = std::move(path);
  return req;
}

auto GitShowCommitRequest(int req_id, std::string ref) -> GitRequest
{
  GitRequest req;
  req.kind = GitRequest::Kind::SHOW_COMMIT;
  req.req_id = req_id;
  req.ref = std::move(ref);
  return req;
}

auto GitFileHistoryRequest(int req_id, std::string path, int max_count) -> GitRequest
{
  GitRequest req;
  req.kind = GitRequest::Kind::FILE_HISTORY;
  req.req_id = req_id;
  req.path = std::move(path);
  req.max_count = max_count;
  return req;
}

auto GitShowCommitFileRequest(int req_id, std::string hash, std::string path) -> GitRequest
{
  GitRequest req;
  req.kind = GitRequest::Kind::SHOW_COMMIT_FILE;
  req.req_id = req_id;
  req.ref = std::move(hash);
  req.path = std::move(path);
  return req;
}

auto GitStageAllRequest(int req_id) -> GitRequest
{
  GitRequest req;
  req.kind = GitRequest::Kind::STAGE_ALL;
  req.req_id = req_id;
  return req;
}

auto GitCommitRequest(int req_id, std::string message) -> GitRequest
{
  GitRequest req;
  req.kind = GitRequest::Kind::COMMIT;
  req.req_id = req_id;
  req.message = std::move(message);
  return req;
}

auto GitSwitchBranchRequest(int req_id, std::string branch) -> GitRequest
{
  GitRequest req;
  req.kind = GitRequest::Kind::SWITCH_BRANCH;
  req.req_id = req_id;
  req.branch = std::move(branch);
  return req;
}

auto GitCreateBranchRequest(int req_id, std::string branch) -> GitRequest
{
  GitRequest req;
  req.kind = GitRequest::Kind::CREATE_BRANCH;
  req.req_id = req_id;
  req.branch = std::move(branch);
  return req;
}

auto GitStashRequest(int req_id, std::string message) -> GitRequest
{
  GitRequest req;
  req.kind = GitRequest::Kind::STASH;
  req.req_id = req_id;
  req.message = std::move(message);
  return req;
}

auto GitStashPopRequest(int req_id, std::string stash_ref) -> GitRequest
{
  GitRequest req;
  req.kind = GitRequest::Kind::STASH_POP;
  req.req_id = req_id;
  req.ref = std::move(stash_ref);
  return req;
}

auto GitStashDropRequest(int req_id, std::string stash_ref) -> GitRequest
{
  GitRequest req;
  req.kind = GitRequest::Kind::STASH_DROP;
  req.req_id = req_id;
  req.ref = std::move(stash_ref);
  return req;
}

auto GitFetchRequest(int req_id, std::string remote) -> GitRequest
{
  GitRequest req;
  req.kind = GitRequest::Kind::FETCH;
  req.req_id = req_id;
  req.remote = std::move(remote);
  return req;
}

auto GitPullRequest(int req_id, std::string remote, std::string branch) -> GitRequest
{
  GitRequest req;
  req.kind = GitRequest::Kind::PULL;
  req.req_id = req_id;
  req.remote = std::move(remote);
  req.branch = std::move(branch);
  return req;
}

auto GitPushRequest(int req_id, std::string remote, std::string branch, bool set_upstream) -> GitRequest
{
  GitRequest req;
  req.kind = GitRequest::Kind::PUSH;
  req.req_id = req_id;
  req.remote = std::move(remote);
  req.branch = std::move(branch);
  req.set_upstream = set_upstream;
  return req;
}

