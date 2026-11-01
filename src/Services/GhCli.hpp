#pragma once

// What the app needs from GitHub's `gh` command line tool, without a window: running it, reading
// the open pull requests and issues of the project's repository, and planning a stack's merge.
// Nothing here merges anything: PrService's run does that, behind a confirmation. Services is
// below Ext and Redactor, so GithubHost can use this without reaching up.

#include "Basics/Types.hpp"
#include <string>
#include <string_view>
#include <vector>

// GitHub pull requests, through the `gh` command line tool.
struct PrConfig
{
  std::string gh_path = "gh";
  // How a PR is merged: "squash", "merge" or "rebase".
  std::string merge_method = "squash";
  // How long to wait for GitHub to finish one merge.
  int poll_timeout_s = 300;

  bool operator==(const PrConfig &other) const = default;
};

// ---------------------------------------------------------------- processes

struct ProcessSpec
{
  // Run directly, never through a shell: every element is one argument.
  std::vector<std::string> argv;
  std::string cwd;       // empty: the editor's own
  int timeout_ms = 60000; // 0: none
};

struct ProcessResult
{
  bool started = false;  // false: the program couldn't be run (gh isn't installed)
  int exit = -1;
  bool timed_out = false;
  std::string output;    // stdout and stderr, interleaved as written
};

struct IProcessRunner
{
  virtual ~IProcessRunner() = default;
  // Blocks; call it from a worker thread.
  virtual auto Run(const ProcessSpec &spec) -> ProcessResult = 0;
};

// The real thing. Only GhCli, PrView and PrConfirm may name it (a unit
// test greps for it): everything else gets a runner handed in.
auto RealProcessRunner() -> IProcessRunner &;

// ---------------------------------------------------------------- data

enum class PrChecks { NONE, PENDING, PASSING, FAILING };
enum class PrMergeable { UNKNOWN, MERGEABLE, CONFLICTING };

struct PrInfo
{
  int number = 0;
  std::string title;
  std::string head;     // head branch
  std::string base;     // base branch
  std::string head_oid; // the commit the head branch is at
  bool draft = false;
  bool cross_repo = false;
  PrMergeable mergeable = PrMergeable::UNKNOWN;
  PrChecks checks = PrChecks::NONE;
};

struct PrError
{
  enum Kind { NONE, GH_MISSING, NOT_AUTHENTICATED, FAILED, BAD_OUTPUT };
  Kind kind = NONE;
  std::string message;
  explicit operator bool() const { return kind != NONE; }
};

struct PrRepo
{
  std::string name;           // owner/name
  std::string default_branch;
};

// The open PRs of one repository whose base branches chain from the default
// branch. `prs` is in breadth-first order from the PR at the bottom.
struct PrStack
{
  std::vector<PrInfo> prs;
  bool linear = true; // no PR has two PRs on top of it
};

struct PrStacks
{
  std::vector<PrStack> stacks;
  std::vector<PrInfo> orphans; // based on a branch no open PR is the head of
};

// ---------------------------------------------------------------- planning

struct PrStep
{
  enum Kind { READY, MERGE, POLL };
  Kind kind = READY;
  int pr = 0;
  // POLL's argv has "{uuid}" where the merge's id goes.
  std::vector<std::string> argv;
};

struct PrPlan
{
  std::string repo;
  std::string method;
  std::string gh_path;
  std::vector<PrStep> steps; // bottom PR first
  std::vector<int> prs;
  std::string blocked;       // why nothing can be planned; steps is empty then
  U64 digest = 0;            // over everything that will run

  bool Empty() const { return steps.empty(); }
};

constexpr const char *PR_UUID_PLACEHOLDER = "{uuid}";

// What a step looks like in a terminal, shell-quoted; derived from argv.
auto DisplayLine(const PrStep &step) -> std::string;
auto PrDigest(const PrPlan &plan) -> U64;

auto ParsePrs(std::string_view json, std::vector<PrInfo> &out) -> PrError;
auto BuildStacks(const std::vector<PrInfo> &prs, std::string_view default_branch) -> PrStacks;
// Merges the stack from its bottom PR up to and including `upto`.
auto PlanMerge(const PrStack &stack, int upto, std::string_view repo, std::string_view method,
               std::string_view gh_path = "gh") -> PrPlan;

// The id merge-async answers with, and the state a poll answers with.
enum class PrAsyncState { PENDING, MERGED, ENQUEUED, FAILED };
auto PrParseMergeStart(std::string_view output, std::string &uuid) -> bool;
auto PrParseMergePoll(std::string_view output) -> PrAsyncState;

// ---------------------------------------------------------------- gh calls

auto DetectRepo(IProcessRunner &runner, const PrConfig &cfg, const std::string &cwd, PrRepo &out) -> PrError;
auto ListPrs(IProcessRunner &runner, const PrConfig &cfg, const std::string &cwd,
             const PrRepo &repo, std::vector<PrInfo> &out) -> PrError;

// ---------------------------------------------------------------- issues
// An open issue as `gh issue list` describes it. The body is not read.
struct IssueInfo
{
  int number = 0;
  std::string title;
  std::string author; // login; empty for a deleted account
  std::vector<std::string> labels;
  std::string url;
  U64 updated_at_s = 0; // Unix seconds, UTC; 0 when gh's date is missing or unreadable
};

auto ParseIssues(std::string_view json, std::vector<IssueInfo> &out) -> PrError;
auto ListIssues(IProcessRunner &runner, const PrConfig &cfg, const std::string &cwd,
                const PrRepo &repo, std::vector<IssueInfo> &out) -> PrError;
auto IssueReadWithGh(const PrConfig &cfg, const std::string &cwd, PrRepo &repo, std::vector<IssueInfo> &out) -> PrError;
// "2026-10-14T12:34:56Z" to Unix seconds. False for any other shape.
auto ParseUtcSeconds(std::string_view iso, U64 &out) -> bool;

// Both with the real gh, for callers that may not name the real runner.
auto PrReadWithGh(const PrConfig &cfg, const std::string &cwd, PrRepo &repo, std::vector<PrInfo> &out) -> PrError;

auto PrNowMs() -> U64;

// For the run in PrService: one gh call, logged, and what a failed call means.
auto pr_run_logged(IProcessRunner &runner, const ProcessSpec &spec) -> ProcessResult;
auto pr_classify(const ProcessResult &result) -> PrError;
