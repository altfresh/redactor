#pragma once

#include "Basics/AsyncJobPool.hpp"
#include "Basics/RefCnt.hpp"
#include "Basics/Types.hpp"
#include "AsyncHostQueue.hpp"
#include "Services/GitService.hpp"
#include "UmkaRunner.hpp"

struct LuaRunner;
#include <functional>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

// What git.um gives a plugin: query and control the git repository of the
// project, run on a worker thread via AsyncJobPool.
//
// A plugin must declare `permissions = ["git"]` and, the first time it asks
// in a session, the user must agree (Consent). Results come back as one call to
// the plugin's `fn onGitResult*(kind: str, reqId: int, payload: str)` on the
// main thread, never from inside the call that asked, so a script is never
// re-entered. Worker threads never touch an Umka heap.

struct GitRequest
{
  enum class Kind {
    STATUS,
    BRANCHES,
    COMMITS,
    STAGE,
    UNSTAGE,
    STAGE_ALL,
    COMMIT,
    SWITCH_BRANCH,
    CREATE_BRANCH,
    STASH,
    STASH_POP,
    STASH_DROP,
    FETCH,
    PULL,
    PUSH,
    DIFF,
    STASHES,
    DISCARD,
    SHOW_COMMIT,
    FILE_HISTORY,
    SHOW_COMMIT_FILE
  };

  Kind kind = Kind::STATUS;
  int req_id = 0;
  std::string path;          // STAGE, UNSTAGE, DIFF, DISCARD, FILE_HISTORY, SHOW_COMMIT_FILE
  std::string message;       // COMMIT, STASH
  std::string branch;        // SWITCH_BRANCH, CREATE_BRANCH, PULL, PUSH
  std::string remote;        // FETCH, PULL, PUSH
  std::string ref;           // COMMITS ("HEAD" or ref), STASH_POP ("stash@{0}"), SHOW_COMMIT and SHOW_COMMIT_FILE (hash)
  int max_count = 20;        // COMMITS, FILE_HISTORY
  bool staged = false;       // DIFF
  bool set_upstream = false; // PUSH
};

// Request builders for the script APIs (Lua and Umka): each binding unmarshals its
// own arguments and calls one of these, so the operation and the fields it sets live once.
auto GitStatusRequest(int req_id) -> GitRequest;
auto GitBranchesRequest(int req_id) -> GitRequest;
auto GitCommitsRequest(int req_id, int max_count, std::string ref) -> GitRequest;
auto GitStashesRequest(int req_id) -> GitRequest;
auto GitDiffRequest(int req_id, std::string path, bool staged) -> GitRequest;
auto GitStageFileRequest(int req_id, std::string path) -> GitRequest;
auto GitUnstageFileRequest(int req_id, std::string path) -> GitRequest;
auto GitDiscardFileRequest(int req_id, std::string path) -> GitRequest;
auto GitShowCommitRequest(int req_id, std::string ref) -> GitRequest;
auto GitFileHistoryRequest(int req_id, std::string path, int max_count) -> GitRequest;
auto GitShowCommitFileRequest(int req_id, std::string hash, std::string path) -> GitRequest;
auto GitStageAllRequest(int req_id) -> GitRequest;
auto GitCommitRequest(int req_id, std::string message) -> GitRequest;
auto GitSwitchBranchRequest(int req_id, std::string branch) -> GitRequest;
auto GitCreateBranchRequest(int req_id, std::string branch) -> GitRequest;
auto GitStashRequest(int req_id, std::string message) -> GitRequest;
auto GitStashPopRequest(int req_id, std::string stash_ref) -> GitRequest;
auto GitStashDropRequest(int req_id, std::string stash_ref) -> GitRequest;
auto GitFetchRequest(int req_id, std::string remote) -> GitRequest;
auto GitPullRequest(int req_id, std::string remote, std::string branch) -> GitRequest;
auto GitPushRequest(int req_id, std::string remote, std::string branch, bool set_upstream) -> GitRequest;

// What goes back to the script. kind is "status", "branches", "commits",
// "file_history" (commits that touched one file, same lines as "commits"),
// "stashes", "diff" (also the answer to showing a commit or one file of it), "discard", "stage", "unstage", "stage_all", "commit", "switch_branch",
// "create_branch", "stash", "stash_pop", "stash_drop", "fetch", "pull", "push",
// "error" (a message) or "denied" (the user refused permission).
struct GitResult
{
  std::string kind;
  int req_id = 0;
  std::string payload;
};

struct GitHost
{
  enum class Grant { UNASKED, ASKING, GRANTED, DENIED };

  // Function hooks for git operations so tests can mock them; default to GitService calls.
  using DetectRepoFn = std::function<std::optional<std::string>(std::string_view search_path)>;
  using GetStatusFn = std::function<std::vector<GitFileStatus>(std::string_view repo_root)>;
  using GetCommitsFn = std::function<std::vector<GitCommitInfo>(std::string_view repo_root, int max_count, std::string_view ref)>;
  using GetBranchesFn = std::function<std::vector<std::string>(std::string_view repo_root, std::string &current_branch)>;
  using StageFileFn = std::function<bool(std::string_view repo_root, std::string_view rel_path)>;
  using UnstageFileFn = std::function<bool(std::string_view repo_root, std::string_view rel_path)>;
  using StageAllFn = std::function<bool(std::string_view repo_root)>;
  using CommitFn = std::function<bool(std::string_view repo_root, std::string_view message)>;
  using SwitchBranchFn = std::function<bool(std::string_view repo_root, std::string_view branch_name)>;
  using CreateBranchFn = std::function<bool(std::string_view repo_root, std::string_view branch_name)>;
  using StashFn = std::function<std::pair<bool, std::string>(std::string_view repo_root, std::string_view message)>;
  using StashPopFn = std::function<std::pair<bool, std::string>(std::string_view repo_root, std::string_view stash_ref)>;
  using StashDropFn = std::function<std::pair<bool, std::string>(std::string_view repo_root, std::string_view stash_ref)>;
  using FetchFn = std::function<std::pair<bool, std::string>(std::string_view repo_root, std::string_view remote)>;
  using PullFn = std::function<std::pair<bool, std::string>(std::string_view repo_root, std::string_view remote, std::string_view branch)>;
  using PushFn = std::function<std::pair<bool, std::string>(std::string_view repo_root, std::string_view remote, std::string_view branch, bool set_upstream)>;
  using GetFileDiffFn = std::function<std::string(std::string_view repo_root, std::string_view rel_path, bool staged)>;
  using GetAheadBehindFn = std::function<GitAheadBehind(std::string_view repo_root)>;
  using DiscardFileFn = std::function<bool(std::string_view repo_root, std::string_view rel_path)>;
  using GetCommitDiffFn = std::function<std::string(std::string_view repo_root, std::string_view hash)>;
  using GetStashesFn = std::function<std::vector<GitStashEntry>(std::string_view repo_root)>;
  using GetFileHistoryFn = std::function<std::vector<GitCommitInfo>(std::string_view repo_root, std::string_view rel_path, int max_count)>;
  using GetCommitFileDiffFn = std::function<std::string(std::string_view repo_root, std::string_view hash, std::string_view rel_path)>;

  DetectRepoFn detect_repo;
  GetStatusFn get_status;
  GetCommitsFn get_commits;
  GetBranchesFn get_branches;
  StageFileFn stage_file;
  UnstageFileFn unstage_file;
  StageAllFn stage_all;
  CommitFn commit_fn;
  SwitchBranchFn switch_branch;
  CreateBranchFn create_branch;
  StashFn stash_fn;
  StashPopFn stash_pop;
  StashDropFn stash_drop;
  FetchFn fetch_fn;
  PullFn pull_fn;
  PushFn push_fn;
  GetFileDiffFn get_file_diff;
  GetAheadBehindFn get_ahead_behind;
  GetStashesFn get_stashes;
  DiscardFileFn discard_file;
  GetCommitDiffFn get_commit_diff;
  GetFileHistoryFn get_file_history;
  GetCommitFileDiffFn get_commit_file_diff;

  AsyncJobPool *pool = nullptr; // null: run inline (tests)
  // The folder open in the window, where its repository is looked for. ""
  // (or unset) when none is: then every request is refused with "No folder
  // is open" and git isn't run.
  std::function<std::string(void *window)> cwd_of;
  // The repo-relative path of the file in the window's active editor, "" when there is none
  // (a real file inside the window's repository). Must be cheap: the app answers from state it has.
  std::function<std::string(void *window)> active_file;
  // Opens an absolute path in the window's editor and jumps to its first change or conflict.
  std::function<void(void *window, const std::string &abs_path)> open_conflict;
  // Shows the user "plugin X wants to access Git"; answer comes back through Answer().
  std::function<void(void *window, const std::string &plugin)> ask_consent;
  // Plugins that ship with the app: granted without asking (they still need the manifest permission).
  std::set<std::string> trusted_plugins;

  GitHost();
  ~GitHost();

  // All on the main thread.
  bool Available() const { return true; }
  // Declared in the manifest and not refused by the user.
  bool Permitted(const UmkaRunner &runner) const;
  bool Permitted(const LuaRunner &runner) const;
  // False when the plugin hasn't declared the permission (nothing is queued).
  bool Submit(const RefCnt<UmkaRunner> &runner, void *window, GitRequest request);
  // A relative path inside the repository as one the editor can open. "" when the plugin
  // isn't allowed Git, the path leaves the repository, or there is no repository.
  std::string RepoFilePath(const UmkaRunner &runner, void *window, std::string_view rel_path) const;
  std::string RepoFilePath(const LuaRunner &runner, void *window, std::string_view rel_path) const;
  // The active file's repo-relative path for a plugin that was allowed Git, "" otherwise.
  std::string ActiveRepoFile(const std::string &plugin, void *window) const;
  // Relative, with no ".." part: safe to join onto the repository root.
  static bool IsInsideRepo(std::string_view rel_path);
  bool Submit(const RefCnt<LuaRunner> &runner, void *window, GitRequest request);
  void Answer(const std::string &plugin, bool granted);
  // The plugin was reloaded: answers still on their way are for the old script.
  void Reload(const std::string &plugin);
  void ForgetWindow(void *window);
  auto GrantOf(const std::string &plugin) const -> Grant;

  using Deliver = std::function<void(const RefCnt<UmkaRunner> &, const GitResult &)>;
  using DeliverLua = std::function<void(const RefCnt<LuaRunner> &, const GitResult &)>;
  void Pump(void *window, const Deliver &deliver, const DeliverLua &deliver_lua = {});

  // The git state of `window` changed (RedactorWindow::RefreshGitInfo). Each plugin
  // that was granted Git gets onGitChanged once, from PumpChanged.
  void NotifyChanged(void *window);
  using DeliverChanged = std::function<void(const RefCnt<UmkaRunner> &)>;
  using DeliverChangedLua = std::function<void(const RefCnt<LuaRunner> &)>;
  void PumpChanged(void *window, const DeliverChanged &deliver, const DeliverChangedLua &deliver_lua = {});

private:
  // The last runner of each plugin that asked for Git: who onGitChanged goes to.
  std::unordered_map<std::string, WeakRef<UmkaRunner>> umka_askers;
  std::unordered_map<std::string, WeakRef<LuaRunner>> lua_askers;
  std::set<void *> changed_windows;

  using Queue = AsyncHostQueue<GitRequest, GitResult>;
  using Pending = Queue::Pending;

  // Answers come back on the main thread, from the pool's completion callback.
  Queue queue{"Git", AnswerThread::MAIN_THREAD};
  std::vector<Pending> waiting_for_consent;
  std::unordered_map<std::string, Grant> grants;

  void Start(Pending pending);
};

// Serialization helpers
auto GitFileStateStr(GitFileStatus::State state) -> std::string;
auto GitStatusText(const std::string &branch, const GitAheadBehind &ab, const std::vector<GitFileStatus> &files) -> std::string;
auto GitBranchesText(const std::string &current_branch, const std::vector<std::string> &branches) -> std::string;
auto GitCommitsText(const std::vector<GitCommitInfo> &commits) -> std::string;
auto GitStashesText(const std::vector<GitStashEntry> &stashes) -> std::string;

// Those payloads read back into plain structs: what git.parseStatus and the
// other parse helpers give a script (Lua, Umka and JavaScript all call these).
// Empty lines and lines with too few columns are skipped; a number that doesn't
// parse is 0.
struct GitStatusFileRow
{
  bool staged = false;
  std::string state;
  std::string path;
};

struct GitStatusPayload
{
  bool has_branch = false; // a "branch" line was there; the four fields below come from it
  std::string branch;
  int ahead = 0;
  int behind = 0;
  std::string upstream;
  std::vector<GitStatusFileRow> files;
};

struct GitBranchesPayload
{
  bool has_current = false; // a "current" line was there
  std::string current;
  std::vector<std::string> branches;
};

struct GitCommitRow
{
  std::string hash;
  std::string short_hash;
  std::string author;
  std::string date;
  std::string summary;
};

struct GitStashRow
{
  std::string index; // "stash@{0}"
  std::string date;
  std::string message;
};

auto ParseGitStatusText(std::string_view text) -> GitStatusPayload;
auto ParseGitBranchesText(std::string_view text) -> GitBranchesPayload;
// Also reads a "file_history" payload (same lines).
auto ParseGitCommitsText(std::string_view text) -> std::vector<GitCommitRow>;
auto ParseGitStashesText(std::string_view text) -> std::vector<GitStashRow>;
