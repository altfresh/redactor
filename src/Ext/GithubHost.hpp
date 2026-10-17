#pragma once

#include "Basics/AsyncJobPool.hpp"
#include "Basics/RefCnt.hpp"
#include "Basics/Types.hpp"
#include "Redactor/PrService.hpp"
#include "UmkaRunner.hpp"

struct LuaRunner;
#include <functional>
#include <string>
#include <unordered_map>
#include <vector>

// What github.um gives a plugin, and the only things it can do: read the open
// pull requests of the project's repository, or ask for the commands that
// would merge a stack. Both run `gh` on a worker thread with arguments of the
// host's own making: a script names no program, no argument, no path. Nothing
// here merges.
//
// A plugin must declare `permissions = ["github"]` and, the first time it asks
// in a session, the user must agree (Consent). Results come back as one call to
// the plugin's `fn onGithubResult*(kind: str, reqId: int, payload: str)` on the
// main thread, never from inside the call that asked, so a script is never
// re-entered. Worker threads never touch an Umka heap.

struct GithubRequest
{
  enum Kind { LIST, PLAN, ISSUES };
  Kind kind = LIST;
  int req_id = 0;
  int upto = 0;        // PLAN: the PR to merge up to
  std::string method;  // PLAN: squash, merge or rebase
};

// What goes back to the script. kind is "pulls" (payload: tab-separated lines,
// see docs/UMKA_PLUGIN_API.md), "plan" (the commands, one per line), "error"
// (a message) or "denied" (the user said no).
struct GithubResult
{
  std::string kind;
  int req_id = 0;
  std::string payload;
};

struct GithubHost
{
  using Reader = std::function<PrError(const PrConfig &, const std::string &cwd, PrRepo &, std::vector<PrInfo> &)>;
  enum class Grant { UNASKED, ASKING, GRANTED, DENIED };

  using IssueReader = std::function<PrError(const PrConfig &, const std::string &cwd, PrRepo &, std::vector<IssueInfo> &)>;

  // gh and where to run it; the real thing unless a test sets its own.
  Reader read;
  IssueReader read_issues;
  const PrConfig *config = nullptr;
  AsyncJobPool *pool = nullptr; // null: run the reads inline (tests)
  std::function<std::string(void *window)> cwd_of;
  // Shows the user "plugin X wants to read this project's pull requests and issues"; the answer
  // comes back through Answer(). Left null, nobody is asking and nothing runs.
  std::function<void(void *window, const std::string &plugin)> ask_consent;

  GithubHost();
  ~GithubHost();

  // All of these on the main thread.
  bool Available() const { return config != nullptr; }
  // Declared in the manifest and not refused by the user.
  bool Permitted(const UmkaRunner &runner) const;
  bool Permitted(const LuaRunner &runner) const;
  // False when the plugin hasn't declared the permission (nothing is queued).
  bool Submit(const RefCnt<UmkaRunner> &runner, void *window, GithubRequest request);
  bool Submit(const RefCnt<LuaRunner> &runner, void *window, GithubRequest request);
  void Answer(const std::string &plugin, bool granted);
  // The plugin was reloaded: answers still on their way are for the old script.
  void Reload(const std::string &plugin);
  void ForgetWindow(void *window);
  auto GrantOf(const std::string &plugin) const -> Grant;

  // Hands each answer waiting for `window` to `deliver`, unless its plugin
  // went away or was reloaded. `deliver` isn't called re-entrantly.
  using Deliver = std::function<void(const RefCnt<UmkaRunner> &, const GithubResult &)>;
  using DeliverLua = std::function<void(const RefCnt<LuaRunner> &, const GithubResult &)>;
  void Pump(void *window, const Deliver &deliver, const DeliverLua &deliver_lua = {});

private:
  struct Pending
  {
    WeakRef<UmkaRunner> runner;
    WeakRef<LuaRunner> lua_runner;
    std::string plugin;
    U64 generation = 0;
    void *window = nullptr;
    GithubRequest request;
  };
  struct Answered
  {
    Pending from;
    GithubResult result;
  };
  struct Queue
  {
    std::vector<Answered> answered;
  };

  RefCnt<Queue> queue;
  std::vector<Pending> waiting_for_consent;
  std::unordered_map<std::string, Grant> grants;
  std::unordered_map<std::string, U64> generations;
  bool delivering = false;

  void Start(Pending pending);
  void Finish(Pending pending, GithubResult result);
  auto Generation(const std::string &plugin) const -> U64;
};

// What the script gets as the payload of a "pulls" answer, and of a "plan".
auto GithubPullsText(const PrRepo &repo, const std::vector<PrInfo> &prs) -> std::string;
// What the script gets as the payload of an "issues" answer: the repo line,
// then one tab-separated line per issue (see docs/plugins/umka-api.md).
auto GithubIssuesText(const PrRepo &repo, const std::vector<IssueInfo> &issues) -> std::string;
