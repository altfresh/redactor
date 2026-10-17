#include "GithubHost.hpp"
#include "LuaRunner.hpp"
#include "Doctor/Doctor.hpp"

GithubHost::GithubHost()
{
  queue = RefCnt<Queue>::Make();
  read = [](const PrConfig &cfg, const std::string &cwd, PrRepo &repo, std::vector<PrInfo> &out) {
    return PrReadWithGh(cfg, cwd, repo, out);
  };
  read_issues = [](const PrConfig &cfg, const std::string &cwd, PrRepo &repo, std::vector<IssueInfo> &out) {
    return IssueReadWithGh(cfg, cwd, repo, out);
  };
}

GithubHost::~GithubHost() = default;

auto GithubPullsText(const PrRepo &repo, const std::vector<PrInfo> &prs) -> std::string
{
  // The format extensions/pr-stack's paste mode reads, so both modes share a parser.
  std::string text = "repo " + repo.name + "\n";
  for (const PrInfo &pr : prs) {
    text += std::to_string(pr.number) + "\t" + pr.head + "\t" + pr.base + "\t" + (pr.draft ? "true" : "false") + "\n";
  }
  return text;
}

auto GithubIssuesText(const PrRepo &repo, const std::vector<IssueInfo> &issues) -> std::string
{
  // A tab or newline in a title would split the row, so it becomes a space;
  // a comma in a label would split the label list, so it becomes a semicolon.
  auto one_line = [](std::string s, char bad, char with) {
    for (char &c : s) {
      if (c == '\t' || c == '\n' || c == '\r') c = ' ';
      else if (c == bad) c = with;
    }
    return s;
  };
  std::string text = "repo " + repo.name + "\n";
  for (const IssueInfo &issue : issues) {
    std::string labels;
    for (const std::string &label : issue.labels) {
      if (!labels.empty()) labels += ",";
      labels += one_line(label, ',', ';');
    }
    text += std::to_string(issue.number) + "\t" + one_line(issue.title, '\0', ' ') + "\t" +
            one_line(issue.author, '\0', ' ') + "\t" + labels + "\t" + issue.url + "\t" +
            std::to_string(issue.updated_at_s) + "\n";
  }
  return text;
}

auto GithubHost::GrantOf(const std::string &plugin) const -> Grant
{
  auto it = grants.find(plugin);
  return it == grants.end() ? Grant::UNASKED : it->second;
}

auto GithubHost::Generation(const std::string &plugin) const -> U64
{
  auto it = generations.find(plugin);
  return it == generations.end() ? 0 : it->second;
}

bool GithubHost::Permitted(const UmkaRunner &runner) const
{
  return Available() && runner.HasPermission("github") && GrantOf(runner.plugin_name) != Grant::DENIED;
}

bool GithubHost::Submit(const RefCnt<UmkaRunner> &runner, void *window, GithubRequest request)
{
  if (!runner || !Available() || !runner->HasPermission("github")) return false;

  Pending pending;
  pending.runner = runner;
  pending.plugin = runner->plugin_name;
  pending.generation = Generation(pending.plugin);
  pending.window = window;
  pending.request = std::move(request);

  switch (GrantOf(pending.plugin)) {
  case Grant::GRANTED:
    Start(std::move(pending));
    break;
  case Grant::DENIED: {
    int id = pending.request.req_id;
    Finish(std::move(pending), {"denied", id, "The user did not allow this plugin to use GitHub"});
    break;
  }
  case Grant::UNASKED:
    if (!ask_consent) {
      int id = pending.request.req_id;
      Finish(std::move(pending), {"denied", id, "No way to ask the user"});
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

bool GithubHost::Permitted(const LuaRunner &runner) const
{
  return Available() && runner.HasPermission("github") && GrantOf(runner.plugin_name) != Grant::DENIED;
}

bool GithubHost::Submit(const RefCnt<LuaRunner> &runner, void *window, GithubRequest request)
{
  if (!runner || !Available() || !runner->HasPermission("github")) return false;

  Pending pending;
  pending.lua_runner = runner;
  pending.plugin = runner->plugin_name;
  pending.generation = Generation(pending.plugin);
  pending.window = window;
  pending.request = std::move(request);

  switch (GrantOf(pending.plugin)) {
  case Grant::GRANTED:
    Start(std::move(pending));
    break;
  case Grant::DENIED: {
    int id = pending.request.req_id;
    Finish(std::move(pending), {"denied", id, "The user did not allow this plugin to use GitHub"});
    break;
  }
  case Grant::UNASKED:
    if (!ask_consent) {
      int id = pending.request.req_id;
      Finish(std::move(pending), {"denied", id, "No way to ask the user"});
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

void GithubHost::Answer(const std::string &plugin, bool granted)
{
  if (GrantOf(plugin) != Grant::ASKING) return;
  grants[plugin] = granted ? Grant::GRANTED : Grant::DENIED;
  Doctor::At("Proc").Info("plugin '%s' %s access to GitHub", plugin.c_str(), granted ? "was given" : "was refused");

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
    else Finish(pending, {"denied", pending.request.req_id, "The user did not allow this plugin to use GitHub"});
  }
}

void GithubHost::Reload(const std::string &plugin)
{
  generations[plugin] = Generation(plugin) + 1;
}

void GithubHost::ForgetWindow(void *window)
{
  std::erase_if(queue->answered, [&](const Answered &a) { return a.from.window == window; });
  std::erase_if(waiting_for_consent, [&](const Pending &p) { return p.window == window; });
  // A question put to a window that's gone will never be answered.
  for (auto &[plugin, grant] : grants) {
    if (grant != Grant::ASKING) continue;
    bool still_waiting = false;
    for (const Pending &p : waiting_for_consent) still_waiting |= p.plugin == plugin;
    if (!still_waiting) grant = Grant::UNASKED;
  }
}

void GithubHost::Finish(Pending pending, GithubResult result)
{
  queue->answered.push_back({std::move(pending), std::move(result)});
}

// What a worker fills in and the main thread reads once the job is over.
struct GithubJob
{
  GithubResult result;
};

void GithubHost::Start(Pending pending)
{
  PrConfig cfg = *config;
  std::string cwd = cwd_of ? cwd_of(pending.window) : ".";
  GithubRequest request = pending.request;
  Reader reader = read;
  IssueReader issue_reader = read_issues;

  RefCnt<GithubJob> job = RefCnt<GithubJob>::Make();
  auto work = [job, cfg, cwd, request, reader, issue_reader]() {
    GithubResult &out = job->result;
    out.req_id = request.req_id;
    if (request.kind == GithubRequest::ISSUES) {
      PrRepo repo;
      std::vector<IssueInfo> issues;
      if (PrError err = issue_reader(cfg, cwd, repo, issues)) {
        out.kind = "error";
        out.payload = err.message;
        return;
      }
      out.kind = "issues";
      out.payload = GithubIssuesText(repo, issues);
      return;
    }
    PrRepo repo;
    std::vector<PrInfo> prs;
    PrError err = reader(cfg, cwd, repo, prs);
    if (err) {
      out.kind = "error";
      out.payload = err.message;
      return;
    }
    if (request.kind == GithubRequest::LIST) {
      out.kind = "pulls";
      out.payload = GithubPullsText(repo, prs);
      return;
    }
    PrStacks stacks = BuildStacks(prs, repo.default_branch);
    for (const PrStack &stack : stacks.stacks) {
      for (const PrInfo &pr : stack.prs) {
        if (pr.number != request.upto) continue;
        PrPlan plan = PlanMerge(stack, request.upto, repo.name,
                                request.method.empty() ? cfg.merge_method : request.method, cfg.gh_path);
        if (plan.Empty()) {
          out.kind = "error";
          out.payload = plan.blocked;
          return;
        }
        out.kind = "plan";
        for (const PrStep &step : plan.steps) out.payload += DisplayLine(step) + "\n";
        return;
      }
    }
    out.kind = "error";
    out.payload = "That pull request is not in a stack";
  };

  // The callback holds the queue and the job, never `this` or a window.
  RefCnt<Queue> sink = queue;
  auto done = [sink, job, pending]() { sink->answered.push_back({pending, job->result}); };
  if (pool) {
    pool->Enqueue(work, done);
  } else {
    work();
    done();
  }
}

void GithubHost::Pump(void *window, const Deliver &deliver, const DeliverLua &deliver_lua)
{
  if (delivering) return;
  delivering = true;

  std::vector<Answered> mine;
  for (auto it = queue->answered.begin(); it != queue->answered.end();) {
    if (it->from.window == window) {
      mine.push_back(std::move(*it));
      it = queue->answered.erase(it);
    } else {
      ++it;
    }
  }
  for (Answered &answer : mine) {
    if (answer.from.generation != Generation(answer.from.plugin)) {
      Doctor::LogWarning("GitHub answer for plugin '%s' dropped: plugin was reloaded or is gone", answer.from.plugin.c_str());
      continue;
    }
    RefCnt<UmkaRunner> runner = answer.from.runner.Lock();
    if (runner) {
      if (deliver) deliver(runner, answer.result);
      continue;
    }
    RefCnt<LuaRunner> lua_runner = answer.from.lua_runner.Lock();
    if (lua_runner) {
      if (deliver_lua) deliver_lua(lua_runner, answer.result);
      continue;
    }
    Doctor::LogWarning("GitHub answer for plugin '%s' dropped: plugin was reloaded or is gone", answer.from.plugin.c_str());
  }
  delivering = false;
}
