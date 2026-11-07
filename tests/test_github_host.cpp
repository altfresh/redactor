#include "test_common.hpp"
#include "Basics/FS.hpp"
#include "TextEngine/Buffer.hpp"
#include "Ext/Extension.hpp"
#include "Ext/GithubHost.hpp"
#include "Ext/UmkaHostApi.hpp"
#include "Ext/UmkaRunner.hpp"
#include "Ext/LuaRunner.hpp"
#include "Ext/LuaHostApi.hpp"
#include <regex>
#include <thread>

// A plugin script that asks, and writes down what comes back.
static const char *GH_SCRIPT = R"(
import (
  "editor.um"
  "github.um"
)

fn startList*() {
  if github::listPulls(7) {
    editor::newBuffer("accepted")
  } else {
    editor::newBuffer("refused")
  }
}

fn startPlan*() {
  github::planMerge(8, 2, "squash")
}

fn startIssues*() {
  if github::listIssues(9) {
    editor::newBuffer("issues accepted")
  } else {
    editor::newBuffer("issues refused")
  }
}

fn askPermitted*() {
  if github::permitted() {
    editor::newBuffer("permitted")
  } else {
    editor::newBuffer("not permitted")
  }
}

fn onGithubResult*(kind: str, reqId: int, payload: str) {
  editor::newBuffer(sprintf("%s|%d|%s", kind, reqId, payload))
}
)";

struct GhFixture
{
  GithubHost host;
  ConsentGate consent;
  PrConfig cfg;
  int reads = 0;
  std::vector<std::string> asked;  // plugins the user was asked about
  std::vector<std::string> buffers; // what scripts wrote with editor::newBuffer
  int window_a = 0, window_b = 0;   // addresses stand for windows

  GhFixture()
  {
    host.config = &cfg;
    host.cwd_of = [](void *) { return std::string("."); };
    host.consent = &consent;
    consent.ask = [this](void *, const std::string &plugin, Capability) { asked.push_back(plugin); };
    host.read = [this](const PrConfig &, const std::string &, PrRepo &repo, std::vector<PrInfo> &prs) {
      reads++;
      repo = {"o/r", "main"};
      PrInfo one;
      one.number = 1; one.head = "a"; one.base = "main"; one.head_oid = "sha1"; one.mergeable = PrMergeable::MERGEABLE;
      PrInfo two;
      two.number = 2; two.head = "b"; two.base = "a"; two.head_oid = "sha2"; two.draft = true; two.mergeable = PrMergeable::MERGEABLE;
      prs = {one, two};
      return PrError{};
    };
    host.read_issues = [](const PrConfig &, const std::string &, PrRepo &repo, std::vector<IssueInfo> &issues) {
      repo = {"o/r", "main"};
      IssueInfo bug;
      bug.number = 12; bug.title = "Crash\ton save"; bug.author = "ann";
      bug.labels = {"bug", "ui,core"}; bug.url = "https://github.com/o/r/issues/12";
      bug.updated_at_s = 86400;
      issues = {bug};
      return PrError{};
    };
    ScriptHost::SetGithubHost(&host);
  }
  ~GhFixture()
  {
    ScriptHost::SetGithubHost(nullptr);
  }

  auto MakeRunner(const std::string &name, std::vector<std::string> permissions, const char *script = GH_SCRIPT)
    -> RefCnt<UmkaRunner>
  {
    RefCnt<UmkaRunner> runner = RefCnt<UmkaRunner>::Make();
    runner->plugin_name = name;
    runner->capabilities = CapsOf(permissions);
    assert(runner->Init("main.um", script));
    assert(UmkaHostApi::RegisterAllHostModules(*runner));
    assert(runner->Compile());
    return runner;
  }

  // Calls a script function the way a command does.
  void Call(const RefCnt<UmkaRunner> &runner, const char *fn, void *window)
  {
    Enter(runner, window);
    assert(runner->CallEntry(fn));
    Leave();
  }

  void Enter(const RefCnt<UmkaRunner> &runner, void *window)
  {
    ScriptHost::SetActiveWindow((RedactorWindow *)window, nullptr, nullptr, nullptr,
      [this](RedactorWindow *, std::string content) { buffers.push_back(content); });
    ScriptHost::SetActiveRunner(runner);
  }
  void Leave()
  {
    ScriptHost::SetActiveRunner({});
    ScriptHost::SetActiveWindow(nullptr, {}, {}, {}, {});
  }

  // What ExtHost::PumpGithub does, with this fixture's window and buffers.
  int Pump(void *window)
  {
    int delivered = 0;
    host.Pump(window,
      [&](const RefCnt<UmkaRunner> &runner, const GithubResult &result) {
        delivered++;
        Enter(runner, window);
        assert(runner->CallEntryWithArgs("onGithubResult",
          {UmkaArg::Str(result.kind), UmkaArg::Int(result.req_id), UmkaArg::Str(result.payload)}));
        Leave();
      },
      [&](const RefCnt<LuaRunner> &runner, const GithubResult &result) {
        delivered++;
        EnterLua(runner, window);
        assert(runner->CallGithubResult(result.kind, result.req_id, result.payload));
        LeaveLua();
      });
    return delivered;
  }

  auto MakeLuaRunner(const std::string &name, std::vector<std::string> permissions, const char *script)
    -> RefCnt<LuaRunner>
  {
    RefCnt<LuaRunner> runner = RefCnt<LuaRunner>::Make();
    runner->self_ref = runner;
    runner->plugin_name = name;
    runner->capabilities = CapsOf(permissions);
    assert(runner->Init(name));
    assert(runner->RegisterHostModules());
    assert(runner->LoadScript("main.lua", script));
    return runner;
  }

  void EnterLua(const RefCnt<LuaRunner> &runner, void *window)
  {
    ScriptHost::SetActiveWindow((RedactorWindow *)window, nullptr, nullptr, nullptr,
      [this](RedactorWindow *, std::string content) { buffers.push_back(content); });
    LuaHostApi::SetActiveRunner(runner);
  }
  void LeaveLua()
  {
    LuaHostApi::SetActiveRunner({});
    ScriptHost::SetActiveWindow(nullptr, {}, {}, {}, {});
  }
  void CallLua(const RefCnt<LuaRunner> &runner, const char *fn, void *window)
  {
    EnterLua(runner, window);
    assert(runner->CallEntry(fn));
    LeaveLua();
  }
};

void test_github_manifest_permissions()
{
  auto manifest = ExtHost::ParseManifest("[plugin]\nname = \"p\"\nmain = \"main.um\"\npermissions = [\"github\", \"later\"]\n");
  // A name the host doesn't know ("later") is dropped when the manifest is parsed.
  assert(manifest && manifest->capabilities == CapsOf({"github"}));
  manifest = ExtHost::ParseManifest("[plugin]\nname = \"p\"\n");
  assert(manifest && manifest->capabilities.Empty());
  manifest = ExtHost::ParseManifest("[plugin]\nname = \"p\"\npermissions = []\n");
  assert(manifest && manifest->capabilities.Empty());

  UmkaRunner runner;
  runner.capabilities = CapsOf({"github"});
  assert(runner.Has(Capability::GITHUB) && !runner.Has(Capability::TASKS) && !runner.Has(Capability::FILES));
}
REGISTER_TEST(test_github_manifest_permissions);

void test_github_consent_then_delivery()
{
  GhFixture fx;
  auto runner = fx.MakeRunner("p", {"github"});
  fx.Call(runner, "startList", &fx.window_a);

  // the first use asks, once, and nothing has run yet
  assert(fx.buffers == std::vector<std::string>{"accepted"});
  assert(fx.asked == std::vector<std::string>{"p"});
  assert(fx.reads == 0 && fx.Pump(&fx.window_a) == 0);
  fx.Call(runner, "startList", &fx.window_a);
  assert(fx.asked.size() == 1);

  fx.host.Answer("p", true);
  assert(fx.reads == 2);
  fx.buffers.clear();
  assert(fx.Pump(&fx.window_a) == 2);
  assert(fx.buffers.size() == 2);
  assert(fx.buffers[0] == "pulls|7|repo o/r\n1\ta\tmain\tfalse\n2\tb\ta\ttrue\n");

  // granted: later requests run at once, and a plan is the commands
  fx.buffers.clear();
  fx.Call(runner, "startPlan", &fx.window_a);
  assert(fx.reads == 3 && fx.asked.size() == 1);
  assert(fx.Pump(&fx.window_a) == 1);
  assert(fx.buffers.size() == 1 && fx.buffers[0].rfind("plan|8|", 0) == 0);
  assert(fx.buffers[0].find("gh pr ready 2") != std::string::npos);
  assert(fx.buffers[0].find("-f sha=sha1") != std::string::npos && fx.buffers[0].find("merge_method=squash") != std::string::npos);
  assert(fx.Pump(&fx.window_a) == 0); // each answer once
}
REGISTER_TEST(test_github_consent_then_delivery);

void test_github_denied_runs_nothing()
{
  GhFixture fx;
  auto runner = fx.MakeRunner("p", {"github"});
  fx.Call(runner, "startList", &fx.window_a);
  fx.host.Answer("p", false);
  assert(fx.reads == 0);
  assert(fx.Pump(&fx.window_a) == 1 && fx.buffers.back().rfind("denied|7|", 0) == 0);

  // and it stays no: not asked again, nothing runs, permitted() says so
  fx.Call(runner, "startList", &fx.window_a);
  fx.Call(runner, "startPlan", &fx.window_a);
  assert(fx.asked.size() == 1 && fx.reads == 0);
  assert(fx.Pump(&fx.window_a) == 2);
  fx.Call(runner, "askPermitted", &fx.window_a);
  assert(fx.buffers.back() == "not permitted");

  // nobody to ask counts as no
  GhFixture quiet;
  quiet.consent.ask = nullptr;
  auto other = quiet.MakeRunner("q", {"github"});
  quiet.Call(other, "startList", &quiet.window_a);
  assert(quiet.reads == 0 && quiet.Pump(&quiet.window_a) == 1 && quiet.buffers.back().rfind("denied|", 0) == 0);
}
REGISTER_TEST(test_github_denied_runs_nothing);

void test_github_undeclared_plugin_is_refused()
{
  GhFixture fx;
  auto runner = fx.MakeRunner("p", {});
  fx.Call(runner, "startList", &fx.window_a);
  assert(fx.buffers == std::vector<std::string>{"refused"});
  fx.Call(runner, "askPermitted", &fx.window_a);
  assert(fx.buffers.back() == "not permitted");
  assert(fx.asked.empty() && fx.reads == 0 && fx.Pump(&fx.window_a) == 0);
  // consent given to one plugin is not another's
  auto declared = fx.MakeRunner("d", {"github"});
  fx.Call(declared, "startList", &fx.window_a);
  fx.host.Answer("d", true);
  assert(fx.reads == 1);
  fx.Call(runner, "startList", &fx.window_a);
  assert(fx.buffers.back() == "refused" && fx.reads == 1);

  // with no host at all (a build without it) the module reports nothing available
  ScriptHost::SetGithubHost(nullptr);
  fx.Call(runner, "askPermitted", &fx.window_a);
  assert(fx.buffers.back() == "not permitted");
  ScriptHost::SetGithubHost(&fx.host);
}
REGISTER_TEST(test_github_undeclared_plugin_is_refused);

void test_github_reload_and_dead_runner_drop_answers()
{
  GhFixture fx;
  auto runner = fx.MakeRunner("p", {"github"});
  fx.host.Answer("p", true); // not asking: ignored
  fx.Call(runner, "startList", &fx.window_a);
  fx.host.Answer("p", true);
  assert(fx.reads == 1);

  // reload bumps the generation: the old script's answer is dropped
  fx.host.Reload("p");
  assert(fx.Pump(&fx.window_a) == 0);
  // a request made after the reload is delivered
  auto reloaded = fx.MakeRunner("p", {"github"});
  fx.Call(reloaded, "startList", &fx.window_a);
  assert(fx.Pump(&fx.window_a) == 1);

  // the runner is gone before its answer arrives: nothing is called
  fx.Call(reloaded, "startList", &fx.window_a);
  reloaded = RefCnt<UmkaRunner>();
  assert(fx.Pump(&fx.window_a) == 0);
}
REGISTER_TEST(test_github_reload_and_dead_runner_drop_answers);

void test_github_answers_belong_to_their_window()
{
  GhFixture fx;
  auto runner = fx.MakeRunner("p", {"github"});
  fx.Call(runner, "startList", &fx.window_a);
  fx.host.Answer("p", true);
  assert(fx.Pump(&fx.window_b) == 0);
  fx.host.ForgetWindow(&fx.window_a);
  assert(fx.Pump(&fx.window_a) == 0);

  // a window closed with the question open leaves it to be asked again
  fx.Call(runner, "startList", &fx.window_a);
  GhFixture other;
  auto q = other.MakeRunner("q", {"github"});
  other.Call(q, "startList", &other.window_a);
  assert(other.host.GrantOf("q") == GithubHost::Grant::ASKING);
  other.host.ForgetWindow(&other.window_a);
  assert(other.host.GrantOf("q") == GithubHost::Grant::UNASKED);
  assert(other.reads == 0);
}
REGISTER_TEST(test_github_answers_belong_to_their_window);

void test_github_delivery_is_not_reentrant()
{
  GhFixture fx;
  auto runner = fx.MakeRunner("p", {"github"});
  fx.Call(runner, "startList", &fx.window_a);
  fx.host.Answer("p", true);

  int calls = 0;
  fx.host.Pump(&fx.window_a, [&](const RefCnt<UmkaRunner> &, const GithubResult &) {
    calls++;
    // the handler asks again and pumps: neither is nested in this delivery
    GithubRequest again;
    again.req_id = 99;
    assert(fx.host.Submit(runner, &fx.window_a, again));
    fx.host.Pump(&fx.window_a, [&](const RefCnt<UmkaRunner> &, const GithubResult &) { calls += 100; });
  });
  assert(calls == 1);
  // the new request's answer waits for the next pump
  assert(fx.Pump(&fx.window_a) == 1);
}
REGISTER_TEST(test_github_delivery_is_not_reentrant);

void test_github_reads_on_the_pool()
{
  GhFixture fx;
  MainInbox inbox;
  AsyncJobPool pool(inbox, 1);
  fx.host.pool = &pool;
  auto runner = fx.MakeRunner("p", {"github"});
  fx.Call(runner, "startList", &fx.window_a);
  fx.host.Answer("p", true);
  int delivered = 0;
  for (int i = 0; i < 2000 && !delivered; i++) {
    inbox.Drain();
    delivered = fx.Pump(&fx.window_a);
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  assert(delivered == 1 && fx.reads == 1 && fx.buffers.back().rfind("pulls|7|", 0) == 0);
}
REGISTER_TEST(test_github_reads_on_the_pool);

// The module is a narrow door: five functions that ask, none of which takes a
// program, an argument list or a path, and three that only parse a payload the
// script already has. Every other line declares the parsers' plain-data types:
// a struct header, a field of a plain type, or a closing brace.
void test_github_module_has_no_exec_surface()
{
  std::string source = UmkaHostApi::GithubModuleSource();
  std::vector<std::string> lines;
  const std::regex type_line(
    R"(^(type [A-Z][A-Za-z]*\* = struct \{|  [a-z][A-Za-z]*: (int|str|bool|\[\](str|[A-Z][A-Za-z]*))|\})$)");
  size_t at = 0;
  while (at < source.size()) {
    size_t end = source.find('\n', at);
    std::string line = source.substr(at, end - at);
    if (line.rfind("fn ", 0) == 0) {
      lines.push_back(line);
    } else if (!line.empty() && !std::regex_match(line, type_line)) {
      fprintf(stderr, "github.um has a line that is neither a fn nor a plain type: '%s'\n", line.c_str());
      assert(!"github.um line outside the allowed shapes");
    }
    at = end + 1;
  }
  assert(lines == (std::vector<std::string>{
    "fn available*(): bool",
    "fn permitted*(): bool",
    "fn listPulls*(reqId: int): bool",
    "fn listIssues*(reqId: int): bool",
    "fn planMerge*(reqId: int, upto: int, method: str): bool",
    "fn __github_parsePulls(payload: str): Pulls",
    "fn __github_parseIssues(payload: str): Issues",
    "fn __github_parsePlan(payload: str): []str",
    "fn parsePulls*(payload: str): Pulls { return __github_parsePulls(payload) }",
    "fn parseIssues*(payload: str): Issues { return __github_parseIssues(payload) }",
    "fn parsePlan*(payload: str): []str { return __github_parsePlan(payload) }",
  }));
  // a plan's method is the only string a script passes, and PlanMerge accepts three
  GhFixture fx;
  auto runner = fx.MakeRunner("p", {"github"});
  fx.Call(runner, "startPlan", &fx.window_a);
  fx.host.Answer("p", true);
  GithubRequest bad;
  bad.kind = GithubRequest::PLAN;
  bad.upto = 2;
  bad.method = "squash; rm -rf /";
  assert(fx.host.Submit(runner, &fx.window_a, bad));
  fx.buffers.clear();
  fx.Pump(&fx.window_a);
  assert(fx.buffers.size() == 2 && fx.buffers[0].rfind("plan|8|", 0) == 0);
  assert(fx.buffers[1].rfind("error|0|", 0) == 0 && fx.buffers[1].find("rm -rf") == std::string::npos);
}
REGISTER_TEST(test_github_module_has_no_exec_surface);

// extensions/pr-stack plans from GitHub when it may and from pasted text when it
// can't, and the two make the same plan.
void test_pr_stack_extension_in_both_modes()
{
  auto script = FS::ReadRawFileString("extensions/pr-stack/main.um");
  auto toml = FS::ReadRawFileString("extensions/pr-stack/plugin.toml");
  if (!script || !toml) TestSkip("not run from the repository root");
  auto manifest = ExtHost::ParseManifest(*toml);
  assert(manifest);
  if (manifest->capabilities != CapsOf({"github"})) TestSkip("pr-stack doesn't read GitHub in this version");

  // with GitHub: the plan arrives after the user agrees
  GhFixture fx;
  auto runner = fx.MakeRunner("pr-stack", CapNames(manifest->capabilities), script->c_str());
  fx.Call(runner, "planMerge", &fx.window_a);
  assert(fx.buffers.empty() && fx.asked == std::vector<std::string>{"pr-stack"});
  fx.host.Answer("pr-stack", true);
  assert(fx.Pump(&fx.window_a) == 1 && fx.buffers.size() == 1);
  std::string from_github = fx.buffers[0];
  assert(from_github.find("Merge plan for o/r") != std::string::npos);
  assert(from_github.find("gh pr ready 2") != std::string::npos);

  // refused: told how to paste instead, then it falls back to the pasted text
  GhFixture refused;
  auto again = refused.MakeRunner("pr-stack", CapNames(manifest->capabilities), script->c_str());
  refused.Call(again, "planMerge", &refused.window_a);
  refused.host.Answer("pr-stack", false);
  assert(refused.Pump(&refused.window_a) == 1 && refused.buffers.empty());
  Buffer pasted;
  pasted.Insert({0, 0}, "repo o/r\n1\ta\tmain\tfalse\n2\tb\ta\ttrue");
  ScriptHost::SetActiveEditor(&pasted, [] { return BufferCurs{}; }, [] { return BufferCurs{}; }, {});
  refused.Call(again, "planMerge", &refused.window_a);
  ScriptHost::SetActiveEditor(nullptr, {}, {}, {});
  assert(refused.buffers.size() == 1 && refused.asked.size() == 1);
  assert(refused.buffers[0] == from_github);

  // without the permission: paste mode as before, nothing asked
  GhFixture plain;
  auto paste_only = plain.MakeRunner("pr-stack", {}, script->c_str());
  ScriptHost::SetActiveEditor(&pasted, [] { return BufferCurs{}; }, [] { return BufferCurs{}; }, {});
  plain.Call(paste_only, "planMerge", &plain.window_a);
  ScriptHost::SetActiveEditor(nullptr, {}, {}, {});
  assert(plain.asked.empty() && plain.reads == 0 && plain.buffers.size() == 1 && plain.buffers[0] == from_github);
}
REGISTER_TEST(test_pr_stack_extension_in_both_modes);

void test_github_issues_text_is_one_row_per_issue()
{
  PrRepo repo{"o/r", "main"};
  IssueInfo odd;
  odd.number = 3; odd.title = "a\tb\nc"; odd.author = ""; odd.labels = {"x\ny"};
  odd.url = "u3"; odd.updated_at_s = 86400;
  std::string text = GithubIssuesText(repo, {odd});
  assert(text == "repo o/r\n3\ta b c\t\tx y\tu3\t86400\n");
}
REGISTER_TEST(test_github_issues_text_is_one_row_per_issue);

void test_github_issues_request_delivers_the_list()
{
  GhFixture fx;
  auto runner = fx.MakeRunner("issues", {"github"});
  GithubRequest request;
  request.kind = GithubRequest::ISSUES;
  request.req_id = 5;
  fx.Enter(runner, &fx.window_a);
  assert(fx.host.Submit(runner, &fx.window_a, request));
  fx.Leave();
  assert(fx.asked == std::vector<std::string>{"issues"});
  fx.host.Answer("issues", true);
  assert(fx.Pump(&fx.window_a) == 1);
  assert(fx.buffers.size() == 1);
  assert(fx.buffers[0] == "issues|5|repo o/r\n12\tCrash on save\tann\tbug,ui;core\thttps://github.com/o/r/issues/12\t86400\n");
}
REGISTER_TEST(test_github_issues_request_delivers_the_list);

void test_github_issues_denied_and_failed()
{
  GhFixture fx;
  auto runner = fx.MakeRunner("issues", {"github"});
  GithubRequest request;
  request.kind = GithubRequest::ISSUES;
  request.req_id = 6;
  fx.Enter(runner, &fx.window_a);
  fx.host.Submit(runner, &fx.window_a, request);
  fx.Leave();
  fx.host.Answer("issues", false);
  assert(fx.Pump(&fx.window_a) == 1);
  assert(fx.buffers.size() == 1 && fx.buffers[0].rfind("denied|6|", 0) == 0);

  // A granted plugin whose gh fails gets the error, not a denial. A new
  // fixture, because this one's grant is now DENIED for good.
  GhFixture failing;
  failing.host.read_issues = [](const PrConfig &, const std::string &, PrRepo &, std::vector<IssueInfo> &) {
    return PrError{PrError::NOT_AUTHENTICATED, "gh is not logged in; run `gh auth login`"};
  };
  auto again = failing.MakeRunner("issues", {"github"});
  failing.Enter(again, &failing.window_a);
  failing.host.Submit(again, &failing.window_a, request);
  failing.Leave();
  failing.host.Answer("issues", true);
  assert(failing.Pump(&failing.window_a) == 1);
  assert(failing.buffers.size() == 1 && failing.buffers[0].rfind("error|6|", 0) == 0);
}
REGISTER_TEST(test_github_issues_denied_and_failed);

void test_github_module_lists_issues()
{
  GhFixture fx;
  auto runner = fx.MakeRunner("issues-plugin", {"github"});
  fx.Call(runner, "startIssues", &fx.window_a);
  assert(fx.asked == std::vector<std::string>{"issues-plugin"});
  fx.host.Answer("issues-plugin", true);
  assert(fx.Pump(&fx.window_a) == 1);
  assert(fx.buffers.size() == 2 && fx.buffers[0] == "issues accepted");
  assert(fx.buffers[1].rfind("issues|9|repo o/r\n", 0) == 0);
}
REGISTER_TEST(test_github_module_lists_issues);

void test_github_module_refuses_issues_without_permission()
{
  GhFixture fx;
  auto runner = fx.MakeRunner("no-permission", {});
  fx.Call(runner, "startIssues", &fx.window_a);
  assert(fx.buffers == std::vector<std::string>{"issues refused"});
  assert(fx.asked.empty());
}
REGISTER_TEST(test_github_module_refuses_issues_without_permission);

void test_github_answer_marks_plugin_panels_stale()
{
  std::map<std::string, ExtHost::PanelState> panels;
  panels["github-issues/issues"].plugin = "github-issues";
  panels["github-issues/issues"].needs_render = false;
  panels["other/board"].plugin = "other";
  panels["other/board"].needs_render = false;
  ExtHost::MarkPanelsStale(panels, "github-issues");
  assert(panels["github-issues/issues"].needs_render);
  assert(!panels["other/board"].needs_render);
}
REGISTER_TEST(test_github_answer_marks_plugin_panels_stale);

// extensions/github-issues: Refresh asks GitHub, the answer fills the panel's
// list, and a row opens a buffer with the issue's details.
void test_github_issues_extension()
{
  auto script = FS::ReadRawFileString("extensions/github-issues/main.um");
  auto toml = FS::ReadRawFileString("extensions/github-issues/plugin.toml");
  if (!script || !toml) TestSkip("not run from the repository root");
  auto manifest = ExtHost::ParseManifest(*toml);
  assert(manifest);
  assert(manifest->capabilities == CapsOf({"github"}));
  assert(manifest->panels.size() == 1 && manifest->panels[0].id == "issues");
  assert(manifest->panels[0].render_fn == "renderIssues");

  GhFixture fx;
  auto runner = fx.MakeRunner("github-issues", CapNames(manifest->capabilities), script->c_str());

  // Refresh asks the user first, then the answer is held until they agree.
  fx.Enter(runner, &fx.window_a);
  assert(runner->CallEntryWithStrArgs("onPanelEvent", {"issues", "refresh"}));
  fx.Leave();
  assert(fx.asked == std::vector<std::string>{"github-issues"});
  fx.host.Answer("github-issues", true);
  assert(fx.Pump(&fx.window_a) == 1);

  // A row opens the issue's details in a new buffer.
  fx.Enter(runner, &fx.window_a);
  assert(runner->CallEntryWithStrArgs("onPanelEvent", {"issues", "open:0"}));
  fx.Leave();
  assert(fx.buffers.size() == 1);
  assert(fx.buffers[0].find("#12 Crash on save") != std::string::npos);
  assert(fx.buffers[0].find("Author: ann") != std::string::npos);
  assert(fx.buffers[0].find("Labels: bug,ui;core") != std::string::npos);
  assert(fx.buffers[0].find("https://github.com/o/r/issues/12") != std::string::npos);

  // A row past the end opens nothing.
  fx.Enter(runner, &fx.window_a);
  assert(runner->CallEntryWithStrArgs("onPanelEvent", {"issues", "open:5"}));
  fx.Leave();
  assert(fx.buffers.size() == 1);
}
REGISTER_TEST(test_github_issues_extension);

// Lua tests for redactor.github / github
void test_lua_github_module_lists_pulls()
{
  GhFixture fx;
  const char *script = R"(
    local github = require("redactor.github")
    local editor = require("redactor.editor")

    local M = {}

    function M.start()
      if not github.available() then
        editor.newBuffer("not available")
        return
      end
      if not github.permitted() then
        editor.newBuffer("not permitted")
        return
      end
      if github.listPulls(42) then
        editor.newBuffer("pulls requested")
      end
    end

    function onGithubResult(kind, reqId, payload)
      if kind == "pulls" then
        local data = github.parsePulls(payload)
        editor.newBuffer(string.format("PULLS|%d|%s|%d|%s", reqId, data.repo, #data.pulls, data.pulls[2].head))
      else
        editor.newBuffer("unexpected: " .. kind)
      end
    end

    return M
  )";

  auto runner = fx.MakeLuaRunner("lua-pr-plugin", {"github"}, script);
  fx.CallLua(runner, "start", &fx.window_a);
  assert(fx.buffers.size() == 1 && fx.buffers[0] == "pulls requested");
  assert(fx.asked == std::vector<std::string>{"lua-pr-plugin"});

  fx.host.Answer("lua-pr-plugin", true);
  assert(fx.Pump(&fx.window_a) == 1);
  assert(fx.buffers.size() == 2);
  assert(fx.buffers[1] == "PULLS|42|o/r|2|b");
}
REGISTER_TEST(test_lua_github_module_lists_pulls);

void test_lua_github_module_lists_issues()
{
  GhFixture fx;
  const char *script = R"(
    local github = require("github") -- test alias
    local editor = require("editor")

    local M = {}

    function M.start()
      github.list_issues(101) -- test snake_case alias
    end

    function M.onGithubResult(kind, reqId, payload)
      if kind == "issues" then
        local data = github.parse_issues(payload)
        local iss = data.issues[1]
        editor.newBuffer(string.format("ISSUES|%d|%s|%d|%s|%s|%d", reqId, data.repo, iss.number, iss.title, iss.labels[1], iss.updatedAt))
      end
    end

    return M
  )";

  auto runner = fx.MakeLuaRunner("lua-issues-plugin", {"github"}, script);
  fx.CallLua(runner, "start", &fx.window_a);
  assert(fx.asked == std::vector<std::string>{"lua-issues-plugin"});

  fx.host.Answer("lua-issues-plugin", true);
  assert(fx.Pump(&fx.window_a) == 1);
  assert(fx.buffers.size() == 1);
  assert(fx.buffers[0] == "ISSUES|101|o/r|12|Crash on save|bug|86400");
}
REGISTER_TEST(test_lua_github_module_lists_issues);

void test_lua_github_module_plans_merge()
{
  GhFixture fx;
  const char *script = R"(
    local github = require("redactor.github")
    local editor = require("redactor.editor")

    function startPlan()
      github.planMerge(202, 2, "squash")
    end

    function onGithubResult(kind, reqId, payload)
      if kind == "plan" then
        local steps = github.parsePlan(payload)
        editor.newBuffer(string.format("PLAN|%d|%d", reqId, #steps))
      end
    end
  )";

  auto runner = fx.MakeLuaRunner("lua-plan-plugin", {"github"}, script);
  fx.CallLua(runner, "startPlan", &fx.window_a);
  assert(fx.asked == std::vector<std::string>{"lua-plan-plugin"});

  fx.host.Answer("lua-plan-plugin", true);
  assert(fx.Pump(&fx.window_a) == 1);
  assert(fx.buffers.size() == 1);
  assert(fx.buffers[0].rfind("PLAN|202|", 0) == 0);
}
REGISTER_TEST(test_lua_github_module_plans_merge);

void test_lua_github_module_refuses_without_permission()
{
  GhFixture fx;
  const char *script = R"(
    local github = require("redactor.github")
    local editor = require("redactor.editor")

    function testNoPerm()
      local perm = github.permitted()
      local ok = github.listPulls(1)
      editor.newBuffer(string.format("perm:%s ok:%s", tostring(perm), tostring(ok)))
    end
  )";

  auto runner = fx.MakeLuaRunner("no-permission", {}, script);
  fx.CallLua(runner, "testNoPerm", &fx.window_a);
  assert(fx.buffers.size() == 1 && fx.buffers[0] == "perm:false ok:false");
  assert(fx.asked.empty());
}
REGISTER_TEST(test_lua_github_module_refuses_without_permission);

void test_lua_github_module_denied_by_user()
{
  GhFixture fx;
  const char *script = R"(
    local github = require("redactor.github")
    local editor = require("redactor.editor")

    function start()
      github.listPulls(55)
    end

    function onGithubResult(kind, reqId, payload)
      editor.newBuffer(string.format("%s|%d", kind, reqId))
    end
  )";

  auto runner = fx.MakeLuaRunner("denied-plugin", {"github"}, script);
  fx.CallLua(runner, "start", &fx.window_a);
  assert(fx.asked == std::vector<std::string>{"denied-plugin"});

  fx.host.Answer("denied-plugin", false);
  assert(fx.Pump(&fx.window_a) == 1);
  assert(fx.buffers.size() == 1 && fx.buffers[0] == "denied|55");
}
REGISTER_TEST(test_lua_github_module_denied_by_user);


// A reload drops what the old script asked for, in every host that answers asynchronously.
// ExtHost::ReloadHosts is the one call every reload path makes, so this covers the Lua
// reload too: a Lua plugin's github and tasks answers are dropped once it is reloaded.
void test_reload_hosts_drops_old_script_answers()
{
  GhFixture fx;
  ExtHost host;
  host.github.config = &fx.cfg;
  host.github.read = fx.host.read;
  host.github.cwd_of = fx.host.cwd_of;
  host.github.consent = &host.consent;
  host.consent.ask = fx.consent.ask;

  int window_storage = 0;
  void *window = &window_storage;
  auto runner = fx.MakeLuaRunner("p", {"github", "tasks"}, "local x = 1");

  int github_delivered = 0;
  int task_delivered = 0;
  auto no_umka_github = [](const RefCnt<UmkaRunner> &, const GithubResult &) {};
  auto count_github = [&](const RefCnt<LuaRunner> &, const GithubResult &) { github_delivered++; };
  auto no_umka_task = [](const RefCnt<UmkaRunner> &, const TaskResult &) {};
  auto count_task = [&](const RefCnt<LuaRunner> &, const TaskResult &, int) { task_delivered++; };

  // Both asked for, both answered (no pool: the jobs run inline), then the plugin is reloaded
  // before the window pumps: neither answer reaches the reloaded script.
  GithubRequest list;
  list.kind = GithubRequest::LIST;
  list.req_id = 1;
  assert(host.github.Submit(runner, window, list));
  host.github.Answer("p", true);
  TaskRequest task;
  task.command = "echo";
  task.args = {"hi"};
  AllowTasks(host.tasks, host.consent);
  assert(host.tasks.Submit(runner, window, task) > 0);

  host.ReloadHosts("p");
  host.github.Pump(window, no_umka_github, count_github);
  host.tasks.Pump(window, no_umka_task, count_task);
  assert(github_delivered == 0 && task_delivered == 0);

  // The same asks made after the reload are delivered.
  assert(host.github.Submit(runner, window, list));
  assert(host.tasks.Submit(runner, window, task) > 0);
  host.github.Pump(window, no_umka_github, count_github);
  host.tasks.Pump(window, no_umka_task, count_task);
  assert(github_delivered == 1 && task_delivered == 1);
}
REGISTER_TEST(test_reload_hosts_drops_old_script_answers);
