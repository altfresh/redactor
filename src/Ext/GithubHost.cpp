#include "GithubHost.hpp"
#include "LuaRunner.hpp"
#include "Doctor/Doctor.hpp"
#include "Basics/Text.hpp"
#include <charconv>

auto ParseGithubPullsText(std::string_view text) -> GithubPullsPayload
{
  GithubPullsPayload out;
  for (std::string_view line : NonEmptyLines(text)) {
    if (line.rfind("repo ", 0) == 0) {
      out.has_repo = true;
      out.repo = std::string(line.substr(5));
      continue;
    }
    std::vector<std::string_view> cols = SplitTabs(line);
    if (cols.size() < 4) continue;
    GithubPullRow row;
    std::from_chars(cols[0].data(), cols[0].data() + cols[0].size(), row.number);
    row.head = std::string(cols[1]);
    row.base = std::string(cols[2]);
    row.draft = (cols[3] == "true");
    out.pulls.push_back(std::move(row));
  }
  return out;
}

auto ParseGithubIssuesText(std::string_view text) -> GithubIssuesPayload
{
  GithubIssuesPayload out;
  for (std::string_view line : NonEmptyLines(text)) {
    if (line.rfind("repo ", 0) == 0) {
      out.has_repo = true;
      out.repo = std::string(line.substr(5));
      continue;
    }
    std::vector<std::string_view> cols = SplitTabs(line);
    if (cols.size() < 6) continue;
    GithubIssueRow row;
    std::from_chars(cols[0].data(), cols[0].data() + cols[0].size(), row.number);
    row.title = std::string(cols[1]);
    row.author = std::string(cols[2]);
    // Comma-separated; empty names (",," or a trailing comma) are left out.
    std::string_view raw_labels = cols[3];
    size_t l_start = 0;
    while (l_start < raw_labels.size()) {
      size_t l_end = raw_labels.find(',', l_start);
      std::string_view label = (l_end == std::string_view::npos) ? raw_labels.substr(l_start) : raw_labels.substr(l_start, l_end - l_start);
      if (!label.empty()) row.labels.emplace_back(label);
      if (l_end == std::string_view::npos) break;
      l_start = l_end + 1;
    }
    row.url = std::string(cols[4]);
    std::from_chars(cols[5].data(), cols[5].data() + cols[5].size(), row.updated_at);
    out.issues.push_back(std::move(row));
  }
  return out;
}

auto ParseGithubPlanText(std::string_view text) -> std::vector<std::string>
{
  std::vector<std::string> out;
  for (std::string_view line : NonEmptyLines(text)) out.emplace_back(line);
  return out;
}

GithubHost::GithubHost()
{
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

bool GithubHost::Permitted(const UmkaRunner &runner) const
{
  return Available() && runner.Has(Capability::GITHUB) && GrantOf(runner.plugin_name) != Grant::DENIED;
}

bool GithubHost::Submit(const RefCnt<UmkaRunner> &runner, void *window, GithubRequest request)
{
  if (!runner || !Available() || !runner->Has(Capability::GITHUB)) return false;

  Pending pending = queue.NewPending(runner, window, std::move(request));

  switch (GrantOf(pending.plugin)) {
  case Grant::GRANTED:
    Start(std::move(pending));
    break;
  case Grant::DENIED: {
    int id = pending.request.req_id;
    queue.Finish(std::move(pending), {"denied", id, "The user did not allow this plugin to use GitHub"});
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

bool GithubHost::Permitted(const LuaRunner &runner) const
{
  return Available() && runner.Has(Capability::GITHUB) && GrantOf(runner.plugin_name) != Grant::DENIED;
}

bool GithubHost::Submit(const RefCnt<LuaRunner> &runner, void *window, GithubRequest request)
{
  if (!runner || !Available() || !runner->Has(Capability::GITHUB)) return false;

  Pending pending = queue.NewPending(runner, window, std::move(request));

  switch (GrantOf(pending.plugin)) {
  case Grant::GRANTED:
    Start(std::move(pending));
    break;
  case Grant::DENIED: {
    int id = pending.request.req_id;
    queue.Finish(std::move(pending), {"denied", id, "The user did not allow this plugin to use GitHub"});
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
    else queue.Finish(pending, {"denied", pending.request.req_id, "The user did not allow this plugin to use GitHub"});
  }
}

void GithubHost::Reload(const std::string &plugin)
{
  queue.Reload(plugin);
}

void GithubHost::ForgetWindow(void *window)
{
  queue.ForgetWindow(window);
  std::erase_if(waiting_for_consent, [&](const Pending &p) { return p.window == window; });
  // A question put to a window that's gone will never be answered.
  for (auto &[plugin, grant] : grants) {
    if (grant != Grant::ASKING) continue;
    bool still_waiting = false;
    for (const Pending &p : waiting_for_consent) still_waiting |= p.plugin == plugin;
    if (!still_waiting) grant = Grant::UNASKED;
  }
}

void GithubHost::Start(Pending pending)
{
  PrConfig cfg = *config;
  std::string cwd = cwd_of ? cwd_of(pending.window) : ".";
  Reader reader = read;
  IssueReader issue_reader = read_issues;

  auto work = [cfg, cwd, reader, issue_reader](GithubResult &out, const GithubRequest &request) {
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

  queue.Start(pool, std::move(pending), work);
}

void GithubHost::Pump(void *window, const Deliver &deliver, const DeliverLua &deliver_lua)
{
  queue.Pump(window, deliver, [&](const RefCnt<LuaRunner> &runner, const GithubResult &result, const Queue::Pending &) {
    if (deliver_lua) deliver_lua(runner, result);
  });
}
