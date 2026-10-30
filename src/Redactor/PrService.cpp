#include "PrService.hpp"
#include "Basics/PosixSpawnShim.hpp"
#include "PrConfirm.hpp"
#include "Basics/Fnv64.hpp"
#include "Basics/Owned.hpp"
#include "LSP/JsonWriter.hpp"
#include "Doctor/Doctor.hpp"
#include "cJSON.h"
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <deque>
#include <set>

#if defined(_WIN32)
#include <SDL3/SDL.h>
#elif !defined(__EMSCRIPTEN__)
#include <cerrno>
#include <csignal>
#include <fcntl.h>
#include <poll.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>
extern char **environ;
#endif

// ----------------------------------------------------- view model helpers

auto PrBadges(const PrInfo &pr) -> std::vector<PrBadge>
{
  std::vector<PrBadge> badges;
  if (pr.draft) badges.push_back({"draft", 0xAAAAAAFF});
  switch (pr.checks) {
  case PrChecks::NONE: break;
  case PrChecks::PENDING: badges.push_back({"checks running", 0xFFCC66FF}); break;
  case PrChecks::PASSING: badges.push_back({"checks pass", 0x9ECE6AFF}); break;
  case PrChecks::FAILING: badges.push_back({"checks fail", 0xFF7777FF}); break;
  }
  if (pr.mergeable == PrMergeable::CONFLICTING) badges.push_back({"conflict", 0xFF7777FF});
  if (pr.cross_repo) badges.push_back({"fork", 0xFF7777FF});
  return badges;
}

auto PrBlockReason(const PrInfo &pr, bool stack_linear) -> std::string
{
  if (!stack_linear) return "the stack forks";
  if (pr.cross_repo) return "comes from a fork";
  if (pr.mergeable == PrMergeable::CONFLICTING) return "has merge conflicts";
  if (pr.head_oid.empty()) return "has no known head commit";
  return "";
}

auto PrAgeLabel(U64 seconds) -> std::string
{
  if (seconds < 5) return "just now";
  if (seconds < 60) return std::to_string(seconds) + " s ago";
  if (seconds < 3600) return std::to_string(seconds / 60) + " min ago";
  return std::to_string(seconds / 3600) + " h ago";
}

auto PrTerminalCommand(const PrPlan &plan) -> std::string
{
  std::string command;
  for (const PrStep &step : plan.steps) {
    if (step.kind == PrStep::POLL) continue;
    if (!command.empty()) command += " && ";
    command += DisplayLine(step);
  }
  return command;
}

auto PrErrorHint(const PrError &err) -> std::string
{
  switch (err.kind) {
  case PrError::NONE: return "";
  case PrError::GH_MISSING: return "Install the GitHub CLI (https://cli.github.com) or set pr.gh_path in the config.";
  case PrError::NOT_AUTHENTICATED: return "Run `gh auth login` in a terminal, then refresh.";
  case PrError::FAILED: case PrError::BAD_OUTPUT: return err.message;
  }
  return "";
}

static auto pr_json_pr(const PrInfo &pr, bool linear) -> cJSON *
{
  cJSON *o = cJSON_CreateObject();
  cJSON_AddNumberToObject(o, "number", pr.number);
  cJSON_AddStringToObject(o, "title", pr.title.c_str());
  cJSON_AddStringToObject(o, "head", pr.head.c_str());
  cJSON_AddStringToObject(o, "base", pr.base.c_str());
  cJSON_AddBoolToObject(o, "draft", pr.draft);
  cJSON_AddBoolToObject(o, "fork", pr.cross_repo);
  cJSON_AddStringToObject(o, "checks", pr.checks == PrChecks::NONE ? "none" : pr.checks == PrChecks::PENDING ? "pending"
                                      : pr.checks == PrChecks::PASSING ? "passing" : "failing");
  cJSON_AddStringToObject(o, "mergeable", pr.mergeable == PrMergeable::MERGEABLE ? "mergeable"
                                          : pr.mergeable == PrMergeable::CONFLICTING ? "conflicting" : "unknown");
  std::string why = PrBlockReason(pr, linear);
  if (!why.empty()) cJSON_AddStringToObject(o, "manual", why.c_str());
  return o;
}

static auto pr_json_print(cJSON *root) -> std::string
{
  std::string out = JsonPrint(root).value_or("{}");
  cJSON_Delete(root);
  return out;
}

auto PrStacksJson(const PrRepo &repo, const PrStacks &stacks, U64 age_s) -> std::string
{
  cJSON *root = cJSON_CreateObject();
  cJSON_AddBoolToObject(root, "success", true);
  cJSON_AddStringToObject(root, "repo", repo.name.c_str());
  cJSON_AddStringToObject(root, "defaultBranch", repo.default_branch.c_str());
  cJSON_AddNumberToObject(root, "ageSeconds", (double)age_s);
  cJSON *list = cJSON_AddArrayToObject(root, "stacks");
  for (const PrStack &stack : stacks.stacks) {
    cJSON *s = cJSON_CreateObject();
    cJSON_AddBoolToObject(s, "linear", stack.linear);
    cJSON *prs = cJSON_AddArrayToObject(s, "pullRequests"); // bottom first
    for (const PrInfo &pr : stack.prs) cJSON_AddItemToArray(prs, pr_json_pr(pr, stack.linear));
    cJSON_AddItemToArray(list, s);
  }
  cJSON *orphans = cJSON_AddArrayToObject(root, "notInAStack");
  for (const PrInfo &pr : stacks.orphans) cJSON_AddItemToArray(orphans, pr_json_pr(pr, true));
  return pr_json_print(root);
}

auto PrPlanJson(const PrPlan &plan) -> std::string
{
  cJSON *root = cJSON_CreateObject();
  cJSON_AddBoolToObject(root, "success", !plan.Empty());
  cJSON_AddStringToObject(root, "repo", plan.repo.c_str());
  cJSON_AddStringToObject(root, "method", plan.method.c_str());
  if (!plan.blocked.empty()) cJSON_AddStringToObject(root, "blocked", plan.blocked.c_str());
  cJSON *commands = cJSON_AddArrayToObject(root, "commands");
  for (const PrStep &step : plan.steps) cJSON_AddItemToArray(commands, cJSON_CreateString(DisplayLine(step).c_str()));
  // Said in the answer, not just the tool's description: the model reads this.
  cJSON_AddStringToObject(root, "note", "Nothing was run. Redactor has no tool that merges: the user merges from the "
                                        "Pull Requests sidebar, which shows these commands and asks first.");
  return pr_json_print(root);
}

auto PrErrorJson(const PrError &err) -> std::string
{
  cJSON *root = cJSON_CreateObject();
  cJSON_AddBoolToObject(root, "success", false);
  const char *kinds[] = {"none", "gh_missing", "not_authenticated", "failed", "bad_output"};
  cJSON_AddStringToObject(root, "error", kinds[err.kind]);
  cJSON_AddStringToObject(root, "message", err.message.c_str());
  return pr_json_print(root);
}

// ---------------------------------------------------------------- running

struct PrCall
{
  ProcessResult result;
};

struct PrRunShared
{
  PrPlan plan;
  PrConfig cfg;
  std::string cwd;
  IProcessRunner *runner = nullptr;
  AsyncJobPool *pool = nullptr;

  PrRunState state = PrRunState::IDLE;
  UZ step = 0;
  std::string message;
  std::string uuid;

  U64 now_ms = 0;
  U64 poll_due_ms = 0;
  U64 poll_delay_ms = 1000;
  U64 poll_deadline_ms = 0;
  int retries = 0; // of the current PR's merge
};

static void pr_finish(PrRunShared &sh, PrRunState state, std::string message)
{
  sh.state = state;
  sh.message = std::move(message);
  Doctor::At("Proc").Info("merge run ended: %s", sh.message.c_str());
}

static void pr_on_result(RefCnt<PrRunShared> sh, const ProcessResult &res);

// GitHub sometimes refuses or fails a merge right after the PR below it merged
// (it is still retargeting this one). The same confirmed MERGE command is run
// again after a pause, a couple of times: never a different one, and never with
// a fresh head sha, so a head that really changed fails here as it should.
constexpr int PR_MERGE_RETRIES = 2;
constexpr U64 PR_RETRY_DELAY_MS = 5000;

static bool pr_retry_merge(PrRunShared &s, UZ merge_step, const std::string &pr, const std::string &why)
{
  if (s.retries >= PR_MERGE_RETRIES) return false;
  s.retries++;
  s.step = merge_step;
  s.state = PrRunState::WAITING; // Tick runs steps[step] once it is due
  s.poll_due_ms = s.now_ms + PR_RETRY_DELAY_MS;
  s.message = pr + ": " + why + "; trying again (" + std::to_string(s.retries) + "/" + std::to_string(PR_MERGE_RETRIES) + ")";
  Doctor::At("Proc").Info("%s", s.message.c_str());
  return true;
}

static void pr_dispatch(RefCnt<PrRunShared> sh)
{
  PrRunShared &s = *sh;
  // The plan was hashed when it was confirmed; whatever runs must be it.
  if (PrDigest(s.plan) != s.plan.digest) {
    pr_finish(s, PrRunState::ABORTED, "the plan changed after it was confirmed");
    return;
  }
  const PrStep &step = s.plan.steps[s.step];
  ProcessSpec spec;
  spec.argv = step.argv;
  for (std::string &arg : spec.argv) {
    size_t at = arg.find(PR_UUID_PLACEHOLDER);
    if (at != std::string::npos) arg.replace(at, strlen(PR_UUID_PLACEHOLDER), s.uuid);
  }
  spec.cwd = s.cwd;
  s.state = PrRunState::RUNNING;
  s.message = "Running #" + std::to_string(step.pr) + " (" + std::to_string(s.step + 1) + "/" +
              std::to_string(s.plan.steps.size()) + ")";

  IProcessRunner *runner = s.runner;
  if (!s.pool) {
    ProcessResult res = pr_run_logged(*runner, spec);
    pr_on_result(sh, res);
    return;
  }
  RefCnt<PrCall> call = RefCnt<PrCall>::Make();
  s.pool->Enqueue([call, runner, spec]() { call->result = pr_run_logged(*runner, spec); },
                  [sh, call]() { pr_on_result(sh, call->result); });
}

// Moves on to the step at sh.step: a gh call now, or a poll when it's due.
static void pr_next(RefCnt<PrRunShared> sh)
{
  PrRunShared &s = *sh;
  if (s.step >= s.plan.steps.size()) {
    pr_finish(s, PrRunState::MERGED, "Merged " + std::to_string(s.plan.prs.size()) + " pull requests");
    return;
  }
  if (s.plan.steps[s.step].kind == PrStep::POLL) {
    s.state = PrRunState::WAITING;
    s.message = "Waiting for GitHub to merge #" + std::to_string(s.plan.steps[s.step].pr);
    return;
  }
  pr_dispatch(sh);
}

static void pr_on_result(RefCnt<PrRunShared> sh, const ProcessResult &res)
{
  PrRunShared &s = *sh;
  if (s.state != PrRunState::RUNNING) return; // cancelled meanwhile
  const PrStep &step = s.plan.steps[s.step];
  std::string pr = "#" + std::to_string(step.pr);

  if (PrError err = pr_classify(res)) {
    // a refused merge is worth another go, unless GitHub says the head moved
    bool transient = step.kind == PrStep::MERGE && res.started && !res.timed_out &&
                     res.output.find("modified") == std::string::npos;
    if (transient && pr_retry_merge(s, s.step, pr, "GitHub refused the merge")) return;
    pr_finish(s, PrRunState::FAILED, pr + ": " + err.message);
    return;
  }

  switch (step.kind) {
  case PrStep::READY:
    s.step++;
    pr_next(sh);
    break;
  case PrStep::MERGE:
    if (!PrParseMergeStart(res.output, s.uuid)) {
      pr_finish(s, PrRunState::FAILED, pr + ": GitHub did not return a usable merge id");
      return;
    }
    Doctor::At("Proc").Info("%s merge started, uuid %s", pr.c_str(), s.uuid.c_str());
    s.poll_delay_ms = 1000;
    s.poll_deadline_ms = s.now_ms + (U64)s.cfg.poll_timeout_s * 1000;
    s.poll_due_ms = s.now_ms;
    s.step++;
    pr_next(sh);
    break;
  case PrStep::POLL:
    switch (PrParseMergePoll(res.output)) {
    case PrAsyncState::PENDING:
      if (s.now_ms >= s.poll_deadline_ms) {
        pr_finish(s, PrRunState::FAILED, pr + ": GitHub did not finish the merge in time");
        return;
      }
      s.poll_due_ms = s.now_ms + s.poll_delay_ms;
      s.poll_delay_ms = std::min<U64>(s.poll_delay_ms * 2, 10000);
      s.state = PrRunState::WAITING;
      s.message = "Waiting for GitHub to merge " + pr;
      break;
    case PrAsyncState::MERGED:
      s.retries = 0;
      s.step++;
      pr_next(sh);
      break;
    case PrAsyncState::ENQUEUED:
      pr_finish(s, PrRunState::QUEUED, pr + " is in the merge queue; the rest were not started");
      break;
    case PrAsyncState::FAILED:
      // the MERGE step is the one before its POLL
      if (s.step > 0 && pr_retry_merge(s, s.step - 1, pr, "GitHub could not merge it")) return;
      pr_finish(s, PrRunState::FAILED, pr + ": GitHub could not merge it");
      break;
    }
    break;
  }
}

PrRun::PrRun() = default;
PrRun::~PrRun() = default;
PrRun::PrRun(PrRun &&) noexcept = default;
PrRun &PrRun::operator=(PrRun &&) noexcept = default;

void PrRun::Start(PrConfirmed &&confirmed, PrPlan plan, const PrConfig &cfg, const std::string &cwd,
                  IProcessRunner &runner, AsyncJobPool *pool, U64 now_ms)
{
  bool live = confirmed.Live();
  U64 token_digest = confirmed.Digest();
  confirmed.Spend();

  if (shared && Active()) return; // one run at a time

  shared = RefCnt<PrRunShared>::Make();
  PrRunShared &s = *shared;
  s.cfg = cfg;
  s.cwd = cwd;
  s.runner = &runner;
  s.pool = pool;
  s.now_ms = now_ms;
  s.plan = std::move(plan);

  if (!live || token_digest != s.plan.digest || PrDigest(s.plan) != s.plan.digest) {
    pr_finish(s, PrRunState::ABORTED, "the plan does not match what was confirmed");
    return;
  }
  if (s.plan.Empty()) {
    pr_finish(s, PrRunState::ABORTED, "nothing to merge");
    return;
  }
  pr_next(shared);
}

void PrRun::Tick(U64 now_ms)
{
  if (!shared) return;
  PrRunShared &s = *shared;
  s.now_ms = now_ms;
  if (s.state == PrRunState::WAITING && now_ms >= s.poll_due_ms) pr_dispatch(shared);
}

void PrRun::Cancel()
{
  if (shared && Active()) pr_finish(*shared, PrRunState::CANCELLED, "Cancelled; the remaining steps were not run");
}

auto PrRun::State() const -> PrRunState { return shared ? shared->state : PrRunState::IDLE; }
bool PrRun::Active() const { return State() == PrRunState::RUNNING || State() == PrRunState::WAITING; }
bool PrRun::Finished() const
{
  PrRunState st = State();
  return st != PrRunState::IDLE && st != PrRunState::RUNNING && st != PrRunState::WAITING;
}
auto PrRun::Message() const -> const std::string &
{
  static const std::string none;
  return shared ? shared->message : none;
}
auto PrRun::StepIndex() const -> UZ { return shared ? shared->step : 0; }
auto PrRun::Plan() const -> const PrPlan &
{
  static const PrPlan none;
  return shared ? shared->plan : none;
}
