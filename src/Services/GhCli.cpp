#include "GhCli.hpp"
#include "Basics/SpawnHygiene.hpp"
#include "Basics/PosixSpawnShim.hpp"
#include "Basics/Fnv64.hpp"
#include "Basics/Owned.hpp"
#include "Basics/Text.hpp"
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

    Owned<SDL_PropertiesID, SDL_DestroyProperties, 0> props(SDL_CreateProperties());
    SDL_SetPointerProperty(props, SDL_PROP_PROCESS_CREATE_ARGS_POINTER, argv.data());
    SDL_SetNumberProperty(props, SDL_PROP_PROCESS_CREATE_STDIN_NUMBER, SDL_PROCESS_STDIO_NULL);
    SDL_SetNumberProperty(props, SDL_PROP_PROCESS_CREATE_STDOUT_NUMBER, SDL_PROCESS_STDIO_APP);
    SDL_SetBooleanProperty(props, SDL_PROP_PROCESS_CREATE_STDERR_TO_STDOUT_BOOLEAN, true);
    Owned<SDL_Process *, SDL_DestroyProcess> proc(SDL_CreateProcessWithProperties(props));
    if (!proc) return result;
    result.started = true;

    size_t size = 0;
    Owned<void *, SDL_free> data(SDL_ReadProcess(proc, &size, &result.exit));
    if (data) {
      result.output.assign((const char *)data.get(), size);
    }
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

    if (!AddCloseInheritedFds(&actions)) {
      posix_spawn_file_actions_destroy(&actions);
      close(fds[0]);
      close(fds[1]);
      return result;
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
  JsonDocument doc(cJSON_ParseWithLength(json.data(), json.size()));
  cJSON *root = doc.root;
  if (!cJSON_IsArray(root)) {
    return {PrError::BAD_OUTPUT, "gh did not answer with a list of pull requests"};
  }
  const cJSON *item;
  cJSON_ArrayForEach(item, root) {
    const cJSON *number = cJSON_GetObjectItemCaseSensitive(item, "number");
    PrInfo pr;
    pr.head = pr_str(item, "headRefName");
    pr.base = pr_str(item, "baseRefName");
    if (!cJSON_IsNumber(number) || pr.head.empty() || pr.base.empty()) {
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
  JsonDocument doc(cJSON_ParseWithLength(output.data(), output.size()));
  cJSON *root = doc.root;
  // GitHub answers {"status":"pending","details":{"uuid":"...",...}}
  std::string id = pr_str(cJSON_GetObjectItemCaseSensitive(root, "details"), "uuid");
  if (id.empty()) id = pr_str(root, "uuid");
  if (!pr_valid_id(id)) return false;
  uuid = id;
  return true;
}

auto PrParseMergePoll(std::string_view output) -> PrAsyncState
{
  JsonDocument doc(cJSON_ParseWithLength(output.data(), output.size()));
  cJSON *root = doc.root;
  std::string state = pr_str(root, "status");
  if (state.empty()) state = pr_str(root, "state");
  std::transform(state.begin(), state.end(), state.begin(), [](unsigned char c) { return (char)tolower(c); });
  if (state == "pending") return PrAsyncState::PENDING;
  if (state == "merged") return PrAsyncState::MERGED;
  if (state == "enqueued") return PrAsyncState::ENQUEUED;
  return PrAsyncState::FAILED; // "failed", and anything we don't know
}

// ---------------------------------------------------------------- gh calls

auto pr_run_logged(IProcessRunner &runner, const ProcessSpec &spec) -> ProcessResult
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

static auto pr_trim(std::string_view text) -> std::string
{
  std::string s(TrimSpace(text));
  if (s.size() > 600) s = s.substr(0, 600) + "...";
  return s;
}

auto pr_classify(const ProcessResult &result) -> PrError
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

  JsonDocument doc(cJSON_ParseWithLength(result.output.data(), result.output.size()));
  cJSON *root = doc.root;
  std::string name = pr_str(root, "nameWithOwner");
  std::string branch;
  if (const cJSON *ref = cJSON_GetObjectItemCaseSensitive(root, "defaultBranchRef")) branch = pr_str(ref, "name");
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

auto ParseIssues(std::string_view json, std::vector<IssueInfo> &out) -> PrError
{
  out.clear();
  JsonDocument doc(cJSON_ParseWithLength(json.data(), json.size()));
  cJSON *root = doc.root;
  if (!cJSON_IsArray(root)) {
    return {PrError::BAD_OUTPUT, "gh did not answer with a list of issues"};
  }
  const cJSON *item;
  cJSON_ArrayForEach(item, root) {
    const cJSON *number = cJSON_GetObjectItemCaseSensitive(item, "number");
    IssueInfo issue;
    if (!cJSON_IsNumber(number)) {
      out.clear();
      return {PrError::BAD_OUTPUT, "an issue in gh's answer lacks its number"};
    }
    // The date only labels the row: a missing or unreadable one leaves it unknown (0)
    // rather than hiding the issue and the rest of the list.
    if (!ParseUtcSeconds(pr_str(item, "updatedAt"), issue.updated_at_s)) issue.updated_at_s = 0;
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

auto PrReadWithGh(const PrConfig &cfg, const std::string &cwd, PrRepo &repo, std::vector<PrInfo> &out) -> PrError
{
  IProcessRunner &runner = RealProcessRunner();
  if (PrError err = DetectRepo(runner, cfg, cwd, repo)) return err;
  return ListPrs(runner, cfg, cwd, repo, out);
}

