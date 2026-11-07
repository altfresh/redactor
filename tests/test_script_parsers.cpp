#include "test_common.hpp"
#include "Ext/GitHost.hpp"
#include "Ext/GithubHost.hpp"
#include "Ext/LuaRunner.hpp"
#if REDACTOR_QUICKJS
#include "Ext/QuickJsRunner.hpp"
#endif
#include "Ext/UmkaHostApi.hpp"
#include "Ext/UmkaRunner.hpp"
extern "C" {
#include "lua.h"
}
#include <cassert>
#include <cstdio>
#include <string>
#include <vector>

// git.parse* and github.parse*: one parser per payload (ParseGit*Text,
// ParseGithub*Text), reached from Lua, Umka and JavaScript. Each runtime turns
// what it gets back into the same summary text, so the three must agree with
// each other and with the C++ structs.

namespace {

// Each payload has lines a parser must skip: empty ones and ones with too few columns.
const char *kStatus = "branch\tmain\t1\t2\torigin/main\nfile\t0\tmodified\tsrc/main.cpp\n\nfile\t1\tadded\tREADME.md\nfile\t1\tshort\nnoise\n";
const char *kStatusNoBranch = "file\t1\tdeleted\tgone.txt\n";
const char *kBranches = "current\tmain\nbranch\tmain\nbranch\tdev\nbogus line\n";
const char *kCommits = "abcdef1234567890\tabcdef1\tAlice\t2026-10-01\tFix bug\nshort\tline\n0123\t0123\tBob\t2026-10-02\tAdd x\n";
const char *kStashes = "stash@{0}\t2026-10-01\tWIP changes\nstash@{1}\t2026-09-30\n\nstash@{2}\t2026-09-29\tolder\n";
const char *kPulls = "repo o/r\n12\tfeat-a\tmain\tfalse\n13\tfeat-b\tfeat-a\ttrue\nbad\tline\n";
const char *kPullsNoRepo = "";
// Labels drop empty names; an updated time that isn't a number is 0.
const char *kIssues = "repo o/r\n7\tCrash on save\talice\tbug,,ui,\thttps://x/7\t86400\n8\tNo labels\tbob\t\thttps://x/8\tsoon\n";
const char *kPlan = "gh pr merge 1\n\ngh pr merge 2\n";

std::vector<std::string> Payloads()
{
  return {kStatus, kStatusNoBranch, kBranches, kCommits, kStashes, kPulls, kPullsNoRepo, kIssues, kPlan};
}

// What every runtime's run() must come up with, one line per call.
const char *kExpected =
  "main|1|2|origin/main|2|src/main.cpp:false:modified,README.md:true:added\n"
  "nobranch|1|gone.txt:true:deleted\n"
  "main|main,dev\n"
  "abcdef1234567890/abcdef1/Alice/2026-10-01/Fix bug;0123/0123/Bob/2026-10-02/Add x\n"
  "stash@{0}/2026-10-01/WIP changes;stash@{2}/2026-09-29/older\n"
  "o/r|12/feat-a/main/false;13/feat-b/feat-a/true\n"
  "norepo|0\n"
  "o/r|7/Crash on save/alice/bug+ui/https://x/7/86400;8/No labels/bob//https://x/8/0\n"
  "gh pr merge 1;gh pr merge 2";

void ExpectSame(const std::string &runtime, const std::string &got)
{
  if (got != kExpected) printf("%s parsers gave:\n%s\nexpected:\n%s\n", runtime.c_str(), got.c_str(), kExpected);
  assert(got == kExpected);
}

std::vector<std::string> g_umka_out;

void UmkaPut(UmkaStackSlot *params, UmkaStackSlot * /*result*/)
{
  const char *s = (const char *)umkaGetParam(params, 0)->ptrVal;
  g_umka_out.push_back(s ? s : "");
}

} // namespace

void test_shared_git_parsers_read_payloads()
{
  GitStatusPayload status = ParseGitStatusText(kStatus);
  assert(status.has_branch && status.branch == "main" && status.ahead == 1 && status.behind == 2);
  assert(status.upstream == "origin/main");
  assert(status.files.size() == 2);
  assert(!status.files[0].staged && status.files[0].state == "modified" && status.files[0].path == "src/main.cpp");
  assert(status.files[1].staged && status.files[1].state == "added" && status.files[1].path == "README.md");

  GitStatusPayload no_branch = ParseGitStatusText(kStatusNoBranch);
  assert(!no_branch.has_branch && no_branch.branch.empty() && no_branch.ahead == 0 && no_branch.files.size() == 1);

  // A trailing tab adds no empty column, so this branch line has four: too few.
  GitStatusPayload bad_counts = ParseGitStatusText("branch\tx\tlots\t-3\t\n");
  assert(!bad_counts.has_branch);
  // A count that isn't a number is 0; the round trip through GitStatusText keeps every field.
  bad_counts = ParseGitStatusText("branch\tx\tlots\t-3\tup");
  assert(bad_counts.has_branch && bad_counts.ahead == 0 && bad_counts.behind == -3 && bad_counts.upstream == "up");
  GitAheadBehind ab;
  ab.ahead = 4;
  ab.behind = 5;
  ab.upstream_branch = "origin/dev";
  GitFileStatus file;
  file.path = "a b.txt";
  file.state = GitFileStatus::State::UNTRACKED;
  GitStatusPayload round = ParseGitStatusText(GitStatusText("dev", ab, {file}));
  assert(round.branch == "dev" && round.ahead == 4 && round.behind == 5 && round.upstream == "origin/dev");
  assert(round.files.size() == 1 && round.files[0].path == "a b.txt" && round.files[0].state == "untracked");

  GitBranchesPayload branches = ParseGitBranchesText(kBranches);
  assert(branches.has_current && branches.current == "main");
  assert((branches.branches == std::vector<std::string>{"main", "dev"}));
  assert(!ParseGitBranchesText("branch\tonly\n").has_current);

  std::vector<GitCommitRow> commits = ParseGitCommitsText(kCommits);
  assert(commits.size() == 2 && commits[0].short_hash == "abcdef1" && commits[1].author == "Bob");

  std::vector<GitStashRow> stashes = ParseGitStashesText(kStashes);
  assert(stashes.size() == 2 && stashes[0].index == "stash@{0}" && stashes[1].message == "older");
  assert(ParseGitStashesText("").empty());
}
REGISTER_TEST(test_shared_git_parsers_read_payloads);

void test_shared_github_parsers_read_payloads()
{
  GithubPullsPayload pulls = ParseGithubPullsText(kPulls);
  assert(pulls.has_repo && pulls.repo == "o/r" && pulls.pulls.size() == 2);
  assert(pulls.pulls[1].number == 13 && pulls.pulls[1].head == "feat-b" && pulls.pulls[1].base == "feat-a" && pulls.pulls[1].draft);
  assert(!ParseGithubPullsText(kPullsNoRepo).has_repo);

  // What GithubPullsText writes, read back.
  PrRepo repo;
  repo.name = "me/proj";
  PrInfo pr;
  pr.number = 5;
  pr.head = "h";
  pr.base = "main";
  GithubPullsPayload round = ParseGithubPullsText(GithubPullsText(repo, {pr}));
  assert(round.repo == "me/proj" && round.pulls.size() == 1 && round.pulls[0].number == 5 && !round.pulls[0].draft);

  GithubIssuesPayload issues = ParseGithubIssuesText(kIssues);
  assert(issues.has_repo && issues.repo == "o/r" && issues.issues.size() == 2);
  assert((issues.issues[0].labels == std::vector<std::string>{"bug", "ui"}));
  assert(issues.issues[0].updated_at == 86400 && issues.issues[1].updated_at == 0 && issues.issues[1].labels.empty());

  IssueInfo issue;
  issue.number = 9;
  issue.title = "Tab\there";
  issue.author = "carol";
  issue.labels = {"a,b", "c"};
  issue.url = "https://x/9";
  issue.updated_at_s = 1234567890123LL;
  GithubIssuesPayload issue_round = ParseGithubIssuesText(GithubIssuesText(repo, {issue}));
  assert(issue_round.issues.size() == 1 && issue_round.issues[0].title == "Tab here");
  assert((issue_round.issues[0].labels == std::vector<std::string>{"a;b", "c"}));
  assert(issue_round.issues[0].updated_at == 1234567890123LL);

  assert((ParseGithubPlanText(kPlan) == std::vector<std::string>{"gh pr merge 1", "gh pr merge 2"}));
  assert(ParseGithubPlanText("\n\n").empty());
}
REGISTER_TEST(test_shared_github_parsers_read_payloads);

void test_lua_git_and_github_parsers()
{
  LuaRunner runner;
  assert(runner.Init("lua-parsers"));
  assert(runner.RegisterHostModules());
  assert(runner.LoadScript("main.lua", R"LUA(
    local git = require("redactor.git")
    local github = require("redactor.github")
    local function b(v) return v and "true" or "false" end

    function run(status, nobranch, branches, commits, stashes, pulls, nopulls, issues, plan)
      local out = {}
      local s = git.parseStatus(status)
      local files = {}
      for _, f in ipairs(s.files) do files[#files + 1] = f.path .. ":" .. b(f.staged) .. ":" .. f.state end
      out[#out + 1] = s.branch .. "|" .. s.ahead .. "|" .. s.behind .. "|" .. s.upstream .. "|" .. #s.files .. "|" .. table.concat(files, ",")

      local n = git.parseStatus(nobranch)
      local f = n.files[1]
      out[#out + 1] = (n.branch == nil and n.ahead == nil and "nobranch" or "branch") .. "|" .. #n.files .. "|" .. f.path .. ":" .. b(f.staged) .. ":" .. f.state

      local br = git.parseBranches(branches)
      out[#out + 1] = br.current .. "|" .. table.concat(br.branches, ",")

      local rows = {}
      for _, c in ipairs(git.parseCommits(commits)) do
        assert(c.short_hash == c.shortHash)
        rows[#rows + 1] = table.concat({c.hash, c.shortHash, c.author, c.date, c.summary}, "/")
      end
      out[#out + 1] = table.concat(rows, ";")

      rows = {}
      for _, st in ipairs(git.parseStashes(stashes)) do rows[#rows + 1] = table.concat({st.index, st.date, st.message}, "/") end
      out[#out + 1] = table.concat(rows, ";")

      local p = github.parsePulls(pulls)
      rows = {}
      for _, pr in ipairs(p.pulls) do rows[#rows + 1] = pr.number .. "/" .. pr.head .. "/" .. pr.base .. "/" .. b(pr.draft) end
      out[#out + 1] = p.repo .. "|" .. table.concat(rows, ";")

      local np = github.parse_pulls(nopulls)
      out[#out + 1] = (np.repo == nil and "norepo" or "repo") .. "|" .. #np.pulls

      local iss = github.parse_issues(issues)
      rows = {}
      for _, i in ipairs(iss.issues) do
        assert(i.updatedAt == i.updated_at)
        rows[#rows + 1] = i.number .. "/" .. i.title .. "/" .. i.author .. "/" .. table.concat(i.labels, "+") .. "/" .. i.url .. "/" .. i.updatedAt
      end
      out[#out + 1] = iss.repo .. "|" .. table.concat(rows, ";")

      out[#out + 1] = table.concat(github.parse_plan(plan), ";")
      result = table.concat(out, "\n")
    end
  )LUA"));
  bool ok = runner.CallEntryWithStrArgs("run", Payloads());
  if (!ok) printf("lua: %s\n", runner.last_error.c_str());
  assert(ok);
  lua_getglobal(runner.L, "result");
  std::string got = lua_tostring(runner.L, -1) ? lua_tostring(runner.L, -1) : "";
  lua_pop(runner.L, 1);
  ExpectSame("Lua", got);
}
REGISTER_TEST(test_lua_git_and_github_parsers);

void test_umka_git_and_github_parsers()
{
  UmkaRunner runner;
  assert(runner.Init("main.um", R"UM(
import (
  "git.um"
  "github.um"
  "out.um"
)

fn b(v: bool): str {
  if v { return "true" }
  return "false"
}

fn run*(status, nobranch, branches, commits, stashes, pulls, nopulls, issues, plan: str) {
  s := git::parseStatus(status)
  files := ""
  for i, f in s.files {
    if i > 0 { files = files + "," }
    files = files + f.path + ":" + b(f.staged) + ":" + f.state
  }
  if !s.hasBranch { files = "missing branch line" }
  out::put(s.branch + "|" + sprintf("%d", s.ahead) + "|" + sprintf("%d", s.behind) + "|" + s.upstream + "|" + sprintf("%d", len(s.files)) + "|" + files)

  n := git::parseStatus(nobranch)
  head := "branch"
  if !n.hasBranch && n.branch == "" && n.ahead == 0 { head = "nobranch" }
  out::put(head + "|" + sprintf("%d", len(n.files)) + "|" + n.files[0].path + ":" + b(n.files[0].staged) + ":" + n.files[0].state)

  br := git::parseBranches(branches)
  names := ""
  for i, name in br.branches {
    if i > 0 { names = names + "," }
    names = names + name
  }
  if !br.hasCurrent { names = "missing current line" }
  out::put(br.current + "|" + names)

  rows := ""
  for i, c in git::parseCommits(commits) {
    if i > 0 { rows = rows + ";" }
    rows = rows + c.hash + "/" + c.shortHash + "/" + c.author + "/" + c.date + "/" + c.summary
  }
  out::put(rows)

  rows = ""
  for i, st in git::parseStashes(stashes) {
    if i > 0 { rows = rows + ";" }
    rows = rows + st.index + "/" + st.date + "/" + st.message
  }
  out::put(rows)

  p := github::parsePulls(pulls)
  rows = ""
  for i, pr in p.pulls {
    if i > 0 { rows = rows + ";" }
    rows = rows + sprintf("%d", pr.number) + "/" + pr.head + "/" + pr.base + "/" + b(pr.draft)
  }
  if !p.hasRepo { rows = "missing repo line" }
  out::put(p.repo + "|" + rows)

  np := github::parsePulls(nopulls)
  repoState := "repo"
  if !np.hasRepo && np.repo == "" { repoState = "norepo" }
  out::put(repoState + "|" + sprintf("%d", len(np.pulls)))

  iss := github::parseIssues(issues)
  rows = ""
  for i, issue in iss.issues {
    if i > 0 { rows = rows + ";" }
    labels := ""
    for k, label in issue.labels {
      if k > 0 { labels = labels + "+" }
      labels = labels + label
    }
    rows = rows + sprintf("%d", issue.number) + "/" + issue.title + "/" + issue.author + "/" + labels + "/" + issue.url + "/" + sprintf("%d", issue.updatedAt)
  }
  out::put(iss.repo + "|" + rows)

  steps := ""
  for i, step in github::parsePlan(plan) {
    if i > 0 { steps = steps + ";" }
    steps = steps + step
  }
  out::put(steps)
}
)UM"));
  assert(UmkaHostApi::RegisterGitModule(runner));
  assert(UmkaHostApi::RegisterGithubModule(runner));
  assert(runner.AddModule("out.um", "fn put*(s: str)\n"));
  assert(runner.AddFunc("put", &UmkaPut));
  bool compiled = runner.Compile();
  if (!compiled) printf("umka: %s\n", runner.last_error.c_str());
  assert(compiled);

  std::vector<UmkaArg> args;
  for (const std::string &payload : Payloads()) args.push_back(UmkaArg::Str(payload));
  g_umka_out.clear();
  bool ok = runner.CallEntryWithArgs("run", args);
  if (!ok) printf("umka: %s\n", runner.last_error.c_str());
  assert(ok);
  std::string got;
  for (size_t i = 0; i < g_umka_out.size(); i++) got += (i ? "\n" : "") + g_umka_out[i];
  ExpectSame("Umka", got);

  // Called many times, the results don't leak or corrupt one another.
  for (int round = 0; round < 50; round++) {
    g_umka_out.clear();
    assert(runner.CallEntryWithArgs("run", args));
  }
  got.clear();
  for (size_t i = 0; i < g_umka_out.size(); i++) got += (i ? "\n" : "") + g_umka_out[i];
  ExpectSame("Umka (repeated)", got);
}
REGISTER_TEST(test_umka_git_and_github_parsers);

#if REDACTOR_QUICKJS
void test_quickjs_git_and_github_parsers()
{
  QuickJsRunner runner;
  assert(runner.Init("quickjs-parsers"));
  assert(runner.RegisterHostModules());
  assert(runner.LoadScript("main.js", R"JS(
    const git = redactor.git, github = redactor.github;

    function run(status, nobranch, branches, commits, stashes, pulls, nopulls, issues, plan) {
      const out = [];
      const s = git.parseStatus(status);
      const files = s.files.map(f => f.path + ":" + f.staged + ":" + f.state).join(",");
      out.push([s.branch, s.ahead, s.behind, s.upstream, s.files.length, files].join("|"));

      const n = git.parseStatus(nobranch);
      const f = n.files[0];
      const head = !("branch" in n) && !("ahead" in n) ? "nobranch" : "branch";
      out.push([head, n.files.length, f.path + ":" + f.staged + ":" + f.state].join("|"));

      const br = git.parseBranches(branches);
      out.push(br.current + "|" + br.branches.join(","));

      out.push(git.parseCommits(commits).map(c => {
        if (c.short_hash !== c.shortHash) throw new Error("short hash spellings differ");
        return [c.hash, c.shortHash, c.author, c.date, c.summary].join("/");
      }).join(";"));

      out.push(git.parseStashes(stashes).map(st => [st.index, st.date, st.message].join("/")).join(";"));

      const p = github.parsePulls(pulls);
      out.push(p.repo + "|" + p.pulls.map(pr => [pr.number, pr.head, pr.base, pr.draft].join("/")).join(";"));

      const np = github.parse_pulls(nopulls);
      out.push((np.repo === undefined ? "norepo" : "repo") + "|" + np.pulls.length);

      const iss = github.parseIssues(issues);
      out.push(iss.repo + "|" + iss.issues.map(i => {
        if (i.updatedAt !== i.updated_at) throw new Error("updated spellings differ");
        return [i.number, i.title, i.author, i.labels.join("+"), i.url, i.updatedAt].join("/");
      }).join(";"));

      out.push(github.parsePlan(plan).join(";"));
      // Types, not just text: numbers are numbers and flags are booleans.
      if (typeof s.ahead !== "number" || typeof f.staged !== "boolean" || typeof p.pulls[0].draft !== "boolean" ||
          typeof iss.issues[0].updatedAt !== "number" || !Array.isArray(github.parse_plan(""))) {
        throw new Error("wrong types");
      }
      // A missing, null or wrong-typed payload is an error (strict arguments).
      for (const bad of [() => git.parseCommits(), () => github.parse_issues(null), () => git.parseStatus(5)]) {
        let threw = false;
        try { bad(); } catch (e) { threw = true; }
        if (!threw) throw new Error("bad payload accepted");
      }
      result = out.join("\n");
    }
  )JS"));
  bool ok = runner.CallEntryWithStrArgs("run", Payloads());
  if (!ok) printf("js: %s\n", runner.last_error.c_str());
  assert(ok);
  ExpectSame("JavaScript", runner.GetGlobalString("result"));
}
REGISTER_TEST(test_quickjs_git_and_github_parsers);
#endif
