#include "PrService.hpp"
#include "PrConfirm.hpp"
#include "Basics/Fnv64.hpp"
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

auto PrNowMs() -> U64
{
  return (U64)std::chrono::duration_cast<std::chrono::milliseconds>(
    std::chrono::steady_clock::now().time_since_epoch()).count();
}

// ---------------------------------------------------------------- processes

#if defined(__EMSCRIPTEN__)

struct PrRealRunner : IProcessRunner
{
  auto Run(const ProcessSpec &) -> ProcessResult override { return {}; }
};

#elif defined(_WIN32)

// No timeout: SDL's process API can only wait for the process to end.
struct PrRealRunner : IProcessRunner
{
  auto Run(const ProcessSpec &spec) -> ProcessResult override
  {
    ProcessResult result;
    std::vector<std::string> args = spec.argv;
    std::vector<char *> argv;
    for (std::string &arg : args) argv.push_back(arg.data());
    argv.push_back(nullptr);

    SDL_PropertiesID props = SDL_CreateProperties();
    SDL_SetPointerProperty(props, SDL_PROP_PROCESS_CREATE_ARGS_POINTER, argv.data());
    SDL_SetNumberProperty(props, SDL_PROP_PROCESS_CREATE_STDIN_NUMBER, SDL_PROCESS_STDIO_NULL);
    SDL_SetNumberProperty(props, SDL_PROP_PROCESS_CREATE_STDOUT_NUMBER, SDL_PROCESS_STDIO_APP);
    SDL_SetBooleanProperty(props, SDL_PROP_PROCESS_CREATE_STDERR_TO_STDOUT_BOOLEAN, true);
    SDL_Process *proc = SDL_CreateProcessWithProperties(props);
    SDL_DestroyProperties(props);
    if (!proc) return result;
    result.started = true;

    size_t size = 0;
    void *data = SDL_ReadProcess(proc, &size, &result.exit);
    if (data) {
      result.output.assign((const char *)data, size);
      SDL_free(data);
    }
    SDL_DestroyProcess(proc);
    return result;
  }
};

#else

// Waits for the child to be gone until `deadline_ms`; true when it is.
static bool pr_wait_child(pid_t pid, U64 deadline_ms, int &status)
{
  while (true) {
    pid_t got = waitpid(pid, &status, WNOHANG);
    if (got == pid) return true;
    if (got < 0 && errno != EINTR) return true; // not ours any more
    if (PrNowMs() >= deadline_ms) return false;
    usleep(10 * 1000);
  }
}

struct PrRealRunner : IProcessRunner
{
  auto Run(const ProcessSpec &spec) -> ProcessResult override
  {
    ProcessResult result;
    if (spec.argv.empty()) return result;

    std::vector<std::string> args = spec.argv;
    std::vector<char *> argv;
    for (std::string &arg : args) argv.push_back(arg.data());
    argv.push_back(nullptr);

    // Close-on-exec, so a process another thread spawns meanwhile doesn't
    // keep the write end open; dup2 clears it for the child itself.
    int fds[2] = {-1, -1};
#ifdef __APPLE__
    if (pipe(fds) != 0) return result;
    fcntl(fds[0], F_SETFD, FD_CLOEXEC);
    fcntl(fds[1], F_SETFD, FD_CLOEXEC);
#else
    if (pipe2(fds, O_CLOEXEC) != 0) return result;
#endif

    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    posix_spawn_file_actions_addopen(&actions, STDIN_FILENO, "/dev/null", O_RDONLY, 0);
    posix_spawn_file_actions_adddup2(&actions, fds[1], STDOUT_FILENO);
    posix_spawn_file_actions_adddup2(&actions, fds[1], STDERR_FILENO);
    if (!spec.cwd.empty()) {
#if defined(__GLIBC__) || defined(__APPLE__)
      posix_spawn_file_actions_addchdir_np(&actions, spec.cwd.c_str());
#else
      posix_spawn_file_actions_destroy(&actions);
      close(fds[0]);
      close(fds[1]);
      return result;
#endif
    }

    pid_t pid = -1;
    int spawned = posix_spawnp(&pid, argv[0], &actions, nullptr, argv.data(), environ);
    posix_spawn_file_actions_destroy(&actions);
    close(fds[1]);
    if (spawned != 0) {
      close(fds[0]);
      return result;
    }
    result.started = true;

    U64 deadline = spec.timeout_ms > 0 ? PrNowMs() + (U64)spec.timeout_ms : ~(U64)0;
    char buffer[4096];
    while (true) {
      U64 now = PrNowMs();
      if (now >= deadline) {
        result.timed_out = true;
        break;
      }
      U64 left = deadline - now;
      int wait_ms = left > 200 ? 200 : (int)left;
      pollfd pfd = {fds[0], POLLIN, 0};
      int ready = poll(&pfd, 1, wait_ms);
      if (ready < 0 && errno != EINTR) break;
      if (ready <= 0) continue;
      ssize_t n = read(fds[0], buffer, sizeof(buffer));
      if (n > 0) {
        result.output.append(buffer, (size_t)n);
      } else if (n < 0 && errno == EINTR) {
        continue;
      } else {
        break; // end of output
      }
    }
    close(fds[0]);

    int status = 0;
    bool gone;
    if (result.timed_out) {
      kill(pid, SIGTERM);
      gone = pr_wait_child(pid, PrNowMs() + 2000, status);
    } else {
      // The output has ended; the process should follow shortly.
      gone = pr_wait_child(pid, deadline, status);
      if (!gone) result.timed_out = true;
    }
    if (!gone) {
      kill(pid, SIGKILL);
      while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
    }
    if (!result.timed_out) {
      result.exit = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
    }
    return result;
  }
};

#endif

auto RealProcessRunner() -> IProcessRunner &
{
  static PrRealRunner runner;
  return runner;
}

// ---------------------------------------------------------------- planning

static auto pr_quote(const std::string &arg) -> std::string
{
  bool plain = !arg.empty();
  for (char c : arg) {
    bool ok = isalnum((unsigned char)c) || strchr("_@%+=:,./-{}", c);
    if (!ok) plain = false;
  }
  if (plain) return arg;
  std::string out = "'";
  for (char c : arg) {
    if (c == '\'') out += "'\\''";
    else out += c;
  }
  return out + "'";
}

auto DisplayLine(const PrStep &step) -> std::string
{
  std::string line;
  for (const std::string &arg : step.argv) {
    if (!line.empty()) line += ' ';
    line += pr_quote(arg);
  }
  return line;
}

static U64 pr_hash_str(U64 hash, std::string_view s)
{
  for (char c : s) hash = Fnv64::HashU8(hash, (U8)c);
  return Fnv64::HashU8(hash, 0xFF);
}

auto PrDigest(const PrPlan &plan) -> U64
{
  U64 hash = Fnv64::HashInit();
  hash = pr_hash_str(hash, plan.repo);
  hash = pr_hash_str(hash, plan.method);
  for (const PrStep &step : plan.steps) {
    hash = Fnv64::HashU64(hash, (U64)step.kind);
    hash = Fnv64::HashU64(hash, (U64)step.pr);
    for (const std::string &arg : step.argv) hash = pr_hash_str(hash, arg);
    hash = Fnv64::HashU8(hash, 0xFE);
  }
  return hash;
}

static auto pr_str(const cJSON *obj, const char *key) -> std::string
{
  const cJSON *item = cJSON_GetObjectItemCaseSensitive(obj, key);
  return cJSON_IsString(item) && item->valuestring ? item->valuestring : "";
}

static auto pr_reduce_checks(const cJSON *rollup) -> PrChecks
{
  if (!cJSON_IsArray(rollup) || cJSON_GetArraySize(rollup) == 0) return PrChecks::NONE;
  bool pending = false;
  const cJSON *check;
  cJSON_ArrayForEach(check, rollup) {
    std::string conclusion = pr_str(check, "conclusion");
    std::string status = pr_str(check, "status");
    std::string state = pr_str(check, "state"); // commit statuses
    for (const char *bad : {"FAILURE", "TIMED_OUT", "CANCELLED", "ACTION_REQUIRED", "STARTUP_FAILURE", "ERROR"}) {
      if (conclusion == bad || state == bad) return PrChecks::FAILING;
    }
    if (!status.empty() && status != "COMPLETED") pending = true;
    if (state == "PENDING" || state == "EXPECTED") pending = true;
  }
  return pending ? PrChecks::PENDING : PrChecks::PASSING;
}

auto ParsePrs(std::string_view json, std::vector<PrInfo> &out) -> PrError
{
  out.clear();
  cJSON *root = cJSON_ParseWithLength(json.data(), json.size());
  if (!cJSON_IsArray(root)) {
    cJSON_Delete(root);
    return {PrError::BAD_OUTPUT, "gh did not answer with a list of pull requests"};
  }
  const cJSON *item;
  cJSON_ArrayForEach(item, root) {
    const cJSON *number = cJSON_GetObjectItemCaseSensitive(item, "number");
    PrInfo pr;
    pr.head = pr_str(item, "headRefName");
    pr.base = pr_str(item, "baseRefName");
    if (!cJSON_IsNumber(number) || pr.head.empty() || pr.base.empty()) {
      cJSON_Delete(root);
      out.clear();
      return {PrError::BAD_OUTPUT, "a pull request in gh's answer lacks its number or branches"};
    }
    pr.number = (int)number->valuedouble;
    pr.title = pr_str(item, "title");
    pr.head_oid = pr_str(item, "headRefOid");
    pr.draft = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(item, "isDraft"));
    pr.cross_repo = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(item, "isCrossRepository"));
    std::string mergeable = pr_str(item, "mergeable");
    pr.mergeable = mergeable == "MERGEABLE" ? PrMergeable::MERGEABLE
                 : mergeable == "CONFLICTING" ? PrMergeable::CONFLICTING : PrMergeable::UNKNOWN;
    pr.checks = pr_reduce_checks(cJSON_GetObjectItemCaseSensitive(item, "statusCheckRollup"));
    out.push_back(std::move(pr));
  }
  cJSON_Delete(root);
  return {};
}

auto BuildStacks(const std::vector<PrInfo> &prs, std::string_view default_branch) -> PrStacks
{
  PrStacks result;
  std::vector<bool> seen(prs.size(), false);

  for (UZ r = 0; r < prs.size(); r++) {
    if (seen[r] || prs[r].base != default_branch) continue;
    PrStack stack;
    std::deque<UZ> queue = {r};
    seen[r] = true;
    while (!queue.empty()) {
      UZ at = queue.front();
      queue.pop_front();
      stack.prs.push_back(prs[at]);
      int children = 0;
      for (UZ c = 0; c < prs.size(); c++) {
        // seen[] is the cycle guard: a PR is visited once however it's reached
        if (seen[c] || prs[c].base != prs[at].head || prs[c].base == default_branch) continue;
        seen[c] = true;
        queue.push_back(c);
        children++;
      }
      if (children > 1) stack.linear = false;
    }
    result.stacks.push_back(std::move(stack));
  }
  for (UZ i = 0; i < prs.size(); i++) {
    if (!seen[i]) result.orphans.push_back(prs[i]);
  }
  return result;
}

static bool pr_valid_repo(std::string_view repo)
{
  size_t slash = repo.find('/');
  if (slash == std::string_view::npos || slash == 0 || slash + 1 >= repo.size()) return false;
  if (repo.find('/', slash + 1) != std::string_view::npos) return false;
  for (char c : repo) {
    if (!(isalnum((unsigned char)c) || c == '/' || c == '.' || c == '_' || c == '-')) return false;
  }
  return true;
}

auto PlanMerge(const PrStack &stack, int upto, std::string_view repo, std::string_view method,
               std::string_view gh_path) -> PrPlan
{
  PrPlan plan;
  plan.repo = repo;
  plan.method = method;
  plan.gh_path = gh_path;

  auto block = [&](std::string why) { plan.blocked = std::move(why); plan.steps.clear(); plan.prs.clear(); return plan; };

  if (!pr_valid_repo(repo)) return block("the repository name is not owner/name");
  if (method != "squash" && method != "merge" && method != "rebase") return block("unknown merge method");
  if (!stack.linear) return block("the stack forks; merge it by hand");

  UZ last = stack.prs.size();
  for (UZ i = 0; i < stack.prs.size(); i++) {
    if (stack.prs[i].number == upto) last = i;
  }
  if (last == stack.prs.size()) return block("that pull request is not in the stack");

  for (UZ i = 0; i <= last; i++) {
    const PrInfo &pr = stack.prs[i];
    std::string n = std::to_string(pr.number);
    if (pr.cross_repo) return block("#" + n + " comes from a fork");
    if (pr.mergeable == PrMergeable::CONFLICTING) return block("#" + n + " has merge conflicts");
    if (pr.head_oid.empty()) return block("#" + n + " has no known head commit");

    plan.prs.push_back(pr.number);
    if (pr.draft) {
      plan.steps.push_back({PrStep::READY, pr.number, {plan.gh_path, "pr", "ready", n}});
    }
    std::string api = "repos/" + plan.repo + "/pulls/" + n;
    plan.steps.push_back({PrStep::MERGE, pr.number, {plan.gh_path, "api", "-X", "PUT", api + "/merge-async",
      "-f", "merge_method=" + plan.method, "-f", "merge_action=direct_merge", "-f", "sha=" + pr.head_oid}});
    plan.steps.push_back({PrStep::POLL, pr.number, {plan.gh_path, "api", api + "/merge-async/" + PR_UUID_PLACEHOLDER}});
  }
  plan.digest = PrDigest(plan);
  return plan;
}

static bool pr_valid_id(const std::string &id)
{
  if (id.empty() || id.size() > 128) return false;
  for (char c : id) {
    if (!(isalnum((unsigned char)c) || c == '-' || c == '_')) return false;
  }
  return true;
}

auto PrParseMergeStart(std::string_view output, std::string &uuid) -> bool
{
  cJSON *root = cJSON_ParseWithLength(output.data(), output.size());
  // GitHub answers {"status":"pending","details":{"uuid":"...",...}}
  std::string id = pr_str(cJSON_GetObjectItemCaseSensitive(root, "details"), "uuid");
  if (id.empty()) id = pr_str(root, "uuid");
  cJSON_Delete(root);
  if (!pr_valid_id(id)) return false;
  uuid = id;
  return true;
}

auto PrParseMergePoll(std::string_view output) -> PrAsyncState
{
  cJSON *root = cJSON_ParseWithLength(output.data(), output.size());
  std::string state = pr_str(root, "status");
  if (state.empty()) state = pr_str(root, "state");
  cJSON_Delete(root);
  std::transform(state.begin(), state.end(), state.begin(), [](unsigned char c) { return (char)tolower(c); });
  if (state == "pending") return PrAsyncState::PENDING;
  if (state == "merged") return PrAsyncState::MERGED;
  if (state == "enqueued") return PrAsyncState::ENQUEUED;
  return PrAsyncState::FAILED; // "failed", and anything we don't know
}

// ---------------------------------------------------------------- gh calls

static auto pr_run_logged(IProcessRunner &runner, const ProcessSpec &spec) -> ProcessResult
{
  PrStep as_step;
  as_step.argv = spec.argv;
  U64 started = PrNowMs();
  ProcessResult result = runner.Run(spec);
  Doctor::At("Proc").Info("%s -> %s exit %d%s in %llu ms", DisplayLine(as_step).c_str(),
    result.started ? "started," : "not started,", result.exit, result.timed_out ? " (timed out)" : "",
    (unsigned long long)(PrNowMs() - started));
  return result;
}

static auto pr_trim(std::string s) -> std::string
{
  while (!s.empty() && isspace((unsigned char)s.back())) s.pop_back();
  size_t start = 0;
  while (start < s.size() && isspace((unsigned char)s[start])) start++;
  s.erase(0, start);
  if (s.size() > 600) s = s.substr(0, 600) + "...";
  return s;
}

static auto pr_classify(const ProcessResult &result) -> PrError
{
  if (!result.started) return {PrError::GH_MISSING, "gh (the GitHub command line tool) could not be started"};
  if (result.timed_out) return {PrError::FAILED, "gh took too long to answer"};
  if (result.exit != 0) {
    const std::string &out = result.output;
    if (out.find("gh auth login") != std::string::npos || out.find("not logged in") != std::string::npos) {
      return {PrError::NOT_AUTHENTICATED, "gh is not logged in; run `gh auth login`"};
    }
    return {PrError::FAILED, pr_trim(out)};
  }
  return {};
}

auto DetectRepo(IProcessRunner &runner, const PrConfig &cfg, const std::string &cwd, PrRepo &out) -> PrError
{
  ProcessSpec spec;
  spec.argv = {cfg.gh_path, "repo", "view", "--json", "nameWithOwner,defaultBranchRef"};
  spec.cwd = cwd;
  ProcessResult result = pr_run_logged(runner, spec);
  if (PrError err = pr_classify(result)) return err;

  cJSON *root = cJSON_ParseWithLength(result.output.data(), result.output.size());
  std::string name = pr_str(root, "nameWithOwner");
  std::string branch;
  if (const cJSON *ref = cJSON_GetObjectItemCaseSensitive(root, "defaultBranchRef")) branch = pr_str(ref, "name");
  cJSON_Delete(root);
  if (name.empty() || branch.empty()) return {PrError::BAD_OUTPUT, "gh did not say which repository this is"};
  out = {name, branch};
  return {};
}

auto ListPrs(IProcessRunner &runner, const PrConfig &cfg, const std::string &cwd,
             const PrRepo &repo, std::vector<PrInfo> &out) -> PrError
{
  ProcessSpec spec;
  spec.argv = {cfg.gh_path, "pr", "list", "-R", repo.name, "--state", "open", "--limit", "200", "--json",
    "number,title,headRefName,baseRefName,headRefOid,isDraft,mergeable,isCrossRepository,statusCheckRollup"};
  spec.cwd = cwd;
  ProcessResult result = pr_run_logged(runner, spec);
  if (PrError err = pr_classify(result)) return err;
  return ParsePrs(result.output, out);
}

// ----------------------------------------------------------------- issues

// Days since 1970-01-01 for a civil date (Howard Hinnant's algorithm).
static auto pr_days_from_civil(long y, unsigned m, unsigned d) -> long
{
  y -= m <= 2;
  long era = (y >= 0 ? y : y - 399) / 400;
  unsigned yoe = (unsigned)(y - era * 400);
  unsigned doy = (153 * (m > 2 ? m - 3 : m + 9) + 2) / 5 + d - 1;
  unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  return era * 146097 + (long)doe - 719468;
}

static auto pr_civil_from_days(long z, long &y, unsigned &m, unsigned &d) -> void
{
  z += 719468;
  long era = (z >= 0 ? z : z - 146096) / 146097;
  unsigned doe = (unsigned)(z - era * 146097);
  unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
  y = (long)yoe + era * 400;
  unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
  unsigned mp = (5 * doy + 2) / 153;
  d = doy - (153 * mp + 2) / 5 + 1;
  m = mp < 10 ? mp + 3 : mp - 9;
  y += m <= 2;
}

auto ParseUtcSeconds(std::string_view iso, U64 &out) -> bool
{
  std::string text(iso);
  int y = 0, mo = 0, d = 0, h = 0, mi = 0, s = 0;
  char z = 0;
  if (std::sscanf(text.c_str(), "%4d-%2d-%2dT%2d:%2d:%2d%c", &y, &mo, &d, &h, &mi, &s, &z) != 7 || z != 'Z') return false;
  if (mo < 1 || mo > 12 || d < 1 || d > 31) return false;
  long days = pr_days_from_civil(y, (unsigned)mo, (unsigned)d);
  if (days < 0) return false;
  out = (U64)days * 86400 + (U64)h * 3600 + (U64)mi * 60 + (U64)s;
  return true;
}

auto FormatUtcDate(U64 epoch_s) -> std::string
{
  long y = 0;
  unsigned m = 0, d = 0;
  pr_civil_from_days((long)(epoch_s / 86400), y, m, d);
  char buf[32];
  std::snprintf(buf, sizeof buf, "%04ld-%02u-%02u", y, m, d);
  return buf;
}

auto ParseIssues(std::string_view json, std::vector<IssueInfo> &out) -> PrError
{
  out.clear();
  cJSON *root = cJSON_ParseWithLength(json.data(), json.size());
  if (!cJSON_IsArray(root)) {
    cJSON_Delete(root);
    return {PrError::BAD_OUTPUT, "gh did not answer with a list of issues"};
  }
  const cJSON *item;
  cJSON_ArrayForEach(item, root) {
    const cJSON *number = cJSON_GetObjectItemCaseSensitive(item, "number");
    IssueInfo issue;
    if (!cJSON_IsNumber(number) || !ParseUtcSeconds(pr_str(item, "updatedAt"), issue.updated_at_s)) {
      cJSON_Delete(root);
      out.clear();
      return {PrError::BAD_OUTPUT, "gh answered with an issue this version can't read"};
    }
    issue.number = number->valueint;
    issue.title = pr_str(item, "title");
    issue.url = pr_str(item, "url");
    if (const cJSON *author = cJSON_GetObjectItemCaseSensitive(item, "author")) issue.author = pr_str(author, "login");
    const cJSON *labels = cJSON_GetObjectItemCaseSensitive(item, "labels");
    if (cJSON_IsArray(labels)) {
      const cJSON *label;
      cJSON_ArrayForEach(label, labels) issue.labels.push_back(pr_str(label, "name"));
    }
    out.push_back(std::move(issue));
  }
  cJSON_Delete(root);
  return {};
}

auto ListIssues(IProcessRunner &runner, const PrConfig &cfg, const std::string &cwd,
                const PrRepo &repo, std::vector<IssueInfo> &out) -> PrError
{
  ProcessSpec spec;
  spec.argv = {cfg.gh_path, "issue", "list", "-R", repo.name, "--state", "open", "--limit", "200", "--json",
    "number,title,author,labels,url,updatedAt"};
  spec.cwd = cwd;
  ProcessResult result = pr_run_logged(runner, spec);
  if (PrError err = pr_classify(result)) return err;
  return ParseIssues(result.output, out);
}

auto IssueReadWithGh(const PrConfig &cfg, const std::string &cwd, PrRepo &repo, std::vector<IssueInfo> &out) -> PrError
{
  IProcessRunner &runner = RealProcessRunner();
  if (PrError err = DetectRepo(runner, cfg, cwd, repo)) return err;
  return ListIssues(runner, cfg, cwd, repo, out);
}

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
  char *text = cJSON_PrintUnformatted(root);
  std::string out = text ? text : "{}";
  cJSON_free(text);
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

auto PrReadWithGh(const PrConfig &cfg, const std::string &cwd, PrRepo &repo, std::vector<PrInfo> &out) -> PrError
{
  IProcessRunner &runner = RealProcessRunner();
  if (PrError err = DetectRepo(runner, cfg, cwd, repo)) return err;
  return ListPrs(runner, cfg, cwd, repo, out);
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
