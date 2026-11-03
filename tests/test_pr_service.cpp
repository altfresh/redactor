#include "test_common.hpp"
#include "Redactor/PrService.hpp"
#include "Redactor/Config.hpp"
#include "Redactor/PrConfirm.hpp"
#include "cJSON.h"
#include <deque>
#include <filesystem>
#include <fstream>
#include <sstream>

// Answers each gh call with the next scripted result and keeps the calls.
struct PrFakeRunner : IProcessRunner
{
  std::deque<ProcessResult> script;
  std::vector<std::vector<std::string>> calls;

  auto Run(const ProcessSpec &spec) -> ProcessResult override
  {
    calls.push_back(spec.argv);
    if (script.empty()) return {};
    ProcessResult r = script.front();
    script.pop_front();
    return r;
  }
  void Say(int exit, std::string output)
  {
    ProcessResult r;
    r.started = true;
    r.exit = exit;
    r.output = std::move(output);
    script.push_back(r);
  }
};

static PrInfo pr_test_info(int number, const char *head, const char *base, bool draft = false)
{
  PrInfo pr;
  pr.number = number;
  pr.head = head;
  pr.base = base;
  pr.head_oid = std::string("oid") + std::to_string(number);
  pr.draft = draft;
  pr.mergeable = PrMergeable::MERGEABLE;
  return pr;
}

static PrStack pr_test_chain(std::initializer_list<PrInfo> prs)
{
  PrStack stack;
  stack.prs = prs;
  return stack;
}

// The only way a token is made: the dialog, confirmed.
static PrConfirmed pr_test_confirm(PrPlan plan)
{
  PrConfirmDialog dialog;
  std::vector<PrConfirmed> got;
  assert(dialog.Request(std::move(plan), "test", "just now",
    [&](PrDecision decision, PrConfirmed token) {
      assert(decision == PrDecision::CONFIRMED);
      got.push_back(std::move(token));
    }));
  dialog.Confirm();
  assert(got.size() == 1 && got[0].Live());
  return std::move(got[0]);
}

void test_pr_parse()
{
  std::vector<PrInfo> prs;
  assert(!ParsePrs("[]", prs) && prs.empty());

  PrError err = ParsePrs(R"([
    {"number":12,"title":"Add x","headRefName":"x","baseRefName":"main","headRefOid":"abc",
     "isDraft":true,"mergeable":"CONFLICTING","isCrossRepository":false,"statusCheckRollup":[]},
    {"number":13,"title":"Fork","headRefName":"y","baseRefName":"x","headRefOid":"def",
     "isDraft":false,"mergeable":"MERGEABLE","isCrossRepository":true,
     "statusCheckRollup":[{"status":"COMPLETED","conclusion":"SUCCESS"},{"status":"IN_PROGRESS"}]},
    {"number":14,"headRefName":"z","baseRefName":"y","statusCheckRollup":[
      {"status":"COMPLETED","conclusion":"FAILURE"}]},
    {"number":15,"headRefName":"w","baseRefName":"z","statusCheckRollup":[
      {"status":"COMPLETED","conclusion":"SUCCESS"},{"state":"SUCCESS"}]}
  ])", prs);
  assert(!err);
  assert(prs.size() == 4);
  assert(prs[0].number == 12 && prs[0].draft && prs[0].head_oid == "abc");
  assert(prs[0].mergeable == PrMergeable::CONFLICTING && prs[0].checks == PrChecks::NONE);
  assert(prs[1].cross_repo && prs[1].checks == PrChecks::PENDING);
  assert(prs[2].checks == PrChecks::FAILING && prs[2].mergeable == PrMergeable::UNKNOWN);
  assert(prs[3].checks == PrChecks::PASSING);

  assert(ParsePrs("not json", prs).kind == PrError::BAD_OUTPUT && prs.empty());
  assert(ParsePrs("{}", prs).kind == PrError::BAD_OUTPUT);
  assert(ParsePrs(R"([{"number":1}])", prs).kind == PrError::BAD_OUTPUT);
}
REGISTER_TEST(test_pr_parse);

void test_pr_build_stacks()
{
  // a chain on main, a second stack, an orphan
  std::vector<PrInfo> prs = {
    pr_test_info(3, "c", "b"), pr_test_info(1, "a", "main"), pr_test_info(2, "b", "a"),
    pr_test_info(10, "p", "main"), pr_test_info(20, "o", "gone"),
  };
  PrStacks s = BuildStacks(prs, "main");
  assert(s.stacks.size() == 2);
  assert(s.stacks[0].linear && s.stacks[0].prs.size() == 3);
  assert(s.stacks[0].prs[0].number == 1 && s.stacks[0].prs[1].number == 2 && s.stacks[0].prs[2].number == 3);
  assert(s.stacks[1].prs.size() == 1 && s.stacks[1].prs[0].number == 10);
  assert(s.orphans.size() == 1 && s.orphans[0].number == 20);

  // a fork
  s = BuildStacks({pr_test_info(1, "a", "main"), pr_test_info(2, "b", "a"), pr_test_info(3, "c", "a")}, "main");
  assert(s.stacks.size() == 1 && !s.stacks[0].linear && s.stacks[0].prs.size() == 3);

  // a cycle nobody roots: both are orphans, and nothing loops
  s = BuildStacks({pr_test_info(1, "a", "b"), pr_test_info(2, "b", "a")}, "main");
  assert(s.stacks.empty() && s.orphans.size() == 2);

  // a cycle hanging off a stack is visited once
  s = BuildStacks({pr_test_info(1, "a", "main"), pr_test_info(2, "b", "a"), pr_test_info(3, "a2", "b"),
                   pr_test_info(4, "b", "a2")}, "main");
  size_t total = s.orphans.size();
  for (auto &st : s.stacks) total += st.prs.size();
  assert(total == 4);

  assert(BuildStacks({}, "main").stacks.empty());
}
REGISTER_TEST(test_pr_build_stacks);

void test_pr_plan_merge()
{
  PrStack stack = pr_test_chain({pr_test_info(1, "a", "main"), pr_test_info(2, "b", "a", true), pr_test_info(3, "c", "b")});
  PrPlan plan = PlanMerge(stack, 3, "o/r", "squash");
  assert(plan.blocked.empty() && plan.digest != 0);
  assert(plan.prs == (std::vector<int>{1, 2, 3}));
  // merge, poll | ready, merge, poll | merge, poll
  assert(plan.steps.size() == 7);
  assert(plan.steps[0].kind == PrStep::MERGE && plan.steps[0].pr == 1);
  assert(plan.steps[1].kind == PrStep::POLL);
  assert(plan.steps[2].kind == PrStep::READY && plan.steps[2].pr == 2);
  assert(DisplayLine(plan.steps[2]) == "gh pr ready 2");
  assert(plan.steps[3].kind == PrStep::MERGE && plan.steps[3].pr == 2);
  assert(DisplayLine(plan.steps[0]) ==
    "gh api -X PUT repos/o/r/pulls/1/merge-async -f merge_method=squash -f merge_action=direct_merge -f sha=oid1");
  assert(DisplayLine(plan.steps[1]) == "gh api repos/o/r/pulls/1/merge-async/{uuid}");

  // only up to the chosen PR
  PrPlan part = PlanMerge(stack, 1, "o/r", "merge");
  assert(part.steps.size() == 2 && part.prs.size() == 1);
  assert(DisplayLine(part.steps[0]).find("merge_method=merge") != std::string::npos);

  // the display is shell-quoted, so what's shown is what runs
  PrPlan odd = PlanMerge(pr_test_chain({pr_test_info(1, "a", "main")}), 1, "o/r", "squash", "/opt/my gh/gh");
  assert(DisplayLine(odd.steps[0]).rfind("'/opt/my gh/gh' api", 0) == 0);
  PrStep quote;
  quote.argv = {"echo", "it's", ""};
  assert(DisplayLine(quote) == "echo 'it'\\''s' ''");

  // nothing is planned for what can't be merged
  PrStack forked = stack;
  forked.linear = false;
  assert(PlanMerge(forked, 3, "o/r", "squash").Empty());
  assert(!PlanMerge(forked, 3, "o/r", "squash").blocked.empty());
  PrStack fork_pr = pr_test_chain({pr_test_info(1, "a", "main")});
  fork_pr.prs[0].cross_repo = true;
  assert(PlanMerge(fork_pr, 1, "o/r", "squash").Empty());
  PrStack conflicting = pr_test_chain({pr_test_info(1, "a", "main")});
  conflicting.prs[0].mergeable = PrMergeable::CONFLICTING;
  assert(PlanMerge(conflicting, 1, "o/r", "squash").Empty());
  assert(PlanMerge(stack, 99, "o/r", "squash").Empty());
  assert(PlanMerge(stack, 1, "o/r;rm", "squash").Empty());
  assert(PlanMerge(stack, 1, "o/r", "yolo").Empty());
  // a conflict above the chosen PR doesn't matter
  stack.prs[2].mergeable = PrMergeable::CONFLICTING;
  assert(!PlanMerge(stack, 2, "o/r", "squash").Empty());
}
REGISTER_TEST(test_pr_plan_merge);

void test_pr_merge_responses()
{
  std::string uuid;
  assert(PrParseMergeStart(R"({"uuid":"ab-12_Z"})", uuid) && uuid == "ab-12_Z");
  // the shape GitHub really answers with (seen on #258)
  assert(PrParseMergeStart(R"({"status":"pending","details":{"message":"Merge request enqueued.","uuid":"c10b54d8-ac3d","merge_method":"merge"}})", uuid));
  assert(uuid == "c10b54d8-ac3d");
  assert(!PrParseMergeStart(R"({"uuid":"a/b"})", uuid));
  assert(!PrParseMergeStart(R"({"uuid":"a b; rm"})", uuid));
  assert(!PrParseMergeStart("garbage", uuid));
  assert(!PrParseMergeStart("{}", uuid));
  assert(PrParseMergePoll(R"({"status":"pending"})") == PrAsyncState::PENDING);
  assert(PrParseMergePoll(R"({"status":"MERGED"})") == PrAsyncState::MERGED);
  assert(PrParseMergePoll(R"({"status":"enqueued"})") == PrAsyncState::ENQUEUED);
  assert(PrParseMergePoll(R"({"status":"failed"})") == PrAsyncState::FAILED);
  assert(PrParseMergePoll(R"({"status":"???"})") == PrAsyncState::FAILED);
  assert(PrParseMergePoll("garbage") == PrAsyncState::FAILED);
}
REGISTER_TEST(test_pr_merge_responses);

static const char *PR_UUID_JSON = R"({"status":"pending","details":{"uuid":"u1"}})";
static const char *PR_PENDING = R"({"status":"pending"})";
static const char *PR_MERGED = R"({"status":"merged"})";

void test_pr_run_flow()
{
  PrStack stack = pr_test_chain({pr_test_info(1, "a", "main"), pr_test_info(2, "b", "a", true)});
  PrPlan plan = PlanMerge(stack, 2, "o/r", "squash");
  PrFakeRunner fake;
  fake.Say(0, PR_UUID_JSON);  // merge 1
  fake.Say(0, PR_PENDING);
  fake.Say(0, PR_PENDING);
  fake.Say(0, PR_MERGED);
  fake.Say(0, "");            // ready 2
  fake.Say(0, R"({"status":"pending","details":{"uuid":"u2"}})");
  fake.Say(0, PR_MERGED);

  PrRun run;
  PrConfig cfg;
  run.Start(pr_test_confirm(plan), plan, cfg, "", fake, nullptr, 0);
  // the merge call went out, now the first poll waits to be due
  assert(fake.calls.size() == 1 && run.State() == PrRunState::WAITING);
  U64 t = 0;
  for (int guard = 0; guard < 100 && !run.Finished(); guard++) {
    run.Tick(t);
    t += 500;
  }
  assert(run.State() == PrRunState::MERGED);
  assert(fake.calls.size() == 7 && fake.script.empty());
  // the id from the merge went into its polls, and only there
  assert(fake.calls[1].back() == "repos/o/r/pulls/1/merge-async/u1");
  assert(fake.calls[6].back() == "repos/o/r/pulls/2/merge-async/u2");
  assert(fake.calls[4] == (std::vector<std::string>{"gh", "pr", "ready", "2"}));
}
REGISTER_TEST(test_pr_run_flow);

void test_pr_run_backoff_and_budget()
{
  PrPlan plan = PlanMerge(pr_test_chain({pr_test_info(1, "a", "main")}), 1, "o/r", "squash");
  PrFakeRunner fake;
  fake.Say(0, PR_UUID_JSON);
  for (int i = 0; i < 20; i++) fake.Say(0, PR_PENDING);
  PrRun run;
  PrConfig cfg;
  cfg.poll_timeout_s = 10;
  run.Start(pr_test_confirm(plan), plan, cfg, "", fake, nullptr, 0);

  auto calls_at = [&](U64 t) { run.Tick(t); return fake.calls.size(); };
  assert(calls_at(0) == 2);      // first poll at once; next due at 1s
  assert(calls_at(999) == 2);
  assert(calls_at(1000) == 3);   // next due 2s later
  assert(calls_at(2999) == 3);
  assert(calls_at(3000) == 4);   // 4s
  assert(calls_at(6999) == 4);
  assert(calls_at(7000) == 5);   // 8s
  assert(calls_at(14999) == 5);
  assert(run.Active());
  assert(calls_at(15000) == 6);  // past the 10 s budget: gives up
  assert(run.State() == PrRunState::FAILED);
  assert(calls_at(99999) == 6);
}
REGISTER_TEST(test_pr_run_backoff_and_budget);

void test_pr_run_stops_on_trouble()
{
  PrStack stack = pr_test_chain({pr_test_info(1, "a", "main"), pr_test_info(2, "b", "a")});
  PrPlan plan = PlanMerge(stack, 2, "o/r", "squash");
  PrConfig cfg;

  auto run_with = [&](std::function<void(PrFakeRunner &)> script, PrRunState expect, size_t calls) {
    PrFakeRunner fake;
    script(fake);
    PrRun run;
    run.Start(pr_test_confirm(plan), plan, cfg, "", fake, nullptr, 0);
    for (U64 t = 0; t < 50000 && !run.Finished(); t += 1000) run.Tick(t);
    assert(run.State() == expect);
    assert(fake.calls.size() == calls);
    assert(!run.Message().empty());
  };

  // each refusal is tried again (merge, poll, retry merge...), up to two more times
  run_with([](PrFakeRunner &f) { f.Say(0, PR_UUID_JSON); f.Say(0, R"({"status":"failed"})"); }, PrRunState::FAILED, 3);
  run_with([](PrFakeRunner &f) { f.Say(1, "HTTP 422"); }, PrRunState::FAILED, 2);
  run_with([](PrFakeRunner &f) { f.Say(1, "a"); f.Say(1, "b"); f.Say(1, "HTTP 422"); }, PrRunState::FAILED, 3);
  // a moved head is never retried: the pinned sha could not succeed
  run_with([](PrFakeRunner &f) { f.Say(1, "HTTP 400 Pull request head branch was modified."); }, PrRunState::FAILED, 1);
  run_with([](PrFakeRunner &f) { f.Say(0, "{\"uuid\":\"../x\"}"); }, PrRunState::FAILED, 1);
  run_with([](PrFakeRunner &f) { f.Say(0, PR_UUID_JSON); f.Say(1, "boom"); }, PrRunState::FAILED, 2);
  run_with([](PrFakeRunner &f) { f.Say(0, PR_UUID_JSON); f.Say(0, "{\"status\":\"mystery\"}"); }, PrRunState::FAILED, 3);
  run_with([](PrFakeRunner &f) { f.Say(0, PR_UUID_JSON); f.Say(0, R"({"status":"enqueued"})"); }, PrRunState::QUEUED, 2);
  run_with([](PrFakeRunner &f) { ProcessResult r; r.started = true; r.timed_out = true; f.script.push_back(r); }, PrRunState::FAILED, 1);
  run_with([](PrFakeRunner &) {}, PrRunState::FAILED, 1); // gh can't be started

  // cancelling between polls stops the rest
  PrFakeRunner fake;
  fake.Say(0, PR_UUID_JSON);
  fake.Say(0, PR_PENDING);
  PrRun run;
  run.Start(pr_test_confirm(plan), plan, cfg, "", fake, nullptr, 0);
  run.Tick(0);
  run.Cancel();
  run.Tick(100000);
  assert(run.State() == PrRunState::CANCELLED && fake.calls.size() == 2);
}
REGISTER_TEST(test_pr_run_stops_on_trouble);

void test_pr_confirmation_gate()
{
  PrPlan plan = PlanMerge(pr_test_chain({pr_test_info(1, "a", "main")}), 1, "o/r", "squash");
  PrConfig cfg;

  // declining hands over a dead token and runs nothing
  {
    PrConfirmDialog dialog;
    std::vector<PrDecision> decisions;
    std::vector<bool> live;
    assert(dialog.Request(plan, "test", "now", [&](PrDecision d, PrConfirmed t) {
      decisions.push_back(d);
      live.push_back(t.Live());
    }));
    assert(dialog.Open());
    assert(!dialog.Request(plan, "other", "now", [](PrDecision, PrConfirmed) {})); // one at a time
    std::string msg = dialog.Message();
    assert(msg.find("o/r") != std::string::npos && msg.find("squash") != std::string::npos);
    assert(msg.find("test") != std::string::npos && msg.find("Pull requests read: now") != std::string::npos);
    dialog.Decline();
    dialog.Decline(); // single use
    dialog.Confirm();
    assert(decisions == (std::vector<PrDecision>{PrDecision::DECLINED}) && live == std::vector<bool>{false});
    assert(!dialog.Open());

    PrFakeRunner fake;
    PrRun run;
    assert(run.State() == PrRunState::IDLE && fake.calls.empty());
  }

  // an empty (blocked) plan can't even be asked about
  {
    PrConfirmDialog dialog;
    assert(!dialog.Request(PrPlan(), "test", "now", [](PrDecision, PrConfirmed) {}));
  }

  // a step changed after confirmation aborts the run before any call
  {
    PrFakeRunner fake;
    PrPlan tampered = plan;
    PrConfirmed token = pr_test_confirm(plan);
    tampered.steps[0].argv.push_back("--evil");
    PrRun run;
    run.Start(std::move(token), tampered, cfg, "", fake, nullptr, 0);
    assert(run.State() == PrRunState::ABORTED && fake.calls.empty());
  }
  // a plan swapped for another valid one is not what was confirmed either
  {
    PrFakeRunner fake;
    PrPlan other = PlanMerge(pr_test_chain({pr_test_info(7, "q", "main")}), 7, "o/r", "squash");
    PrRun run;
    run.Start(pr_test_confirm(plan), other, cfg, "", fake, nullptr, 0);
    assert(run.State() == PrRunState::ABORTED && fake.calls.empty());
  }
  // a token is spent by one start
  {
    PrFakeRunner fake;
    fake.Say(0, PR_UUID_JSON);
    PrConfirmed token = pr_test_confirm(plan);
    PrRun first;
    first.Start(std::move(token), plan, cfg, "", fake, nullptr, 0);
    assert(first.State() == PrRunState::WAITING);
    assert(!token.Live());
    PrRun second;
    second.Start(std::move(token), plan, cfg, "", fake, nullptr, 0);
    assert(second.State() == PrRunState::ABORTED && fake.calls.size() == 1);
  }
}
REGISTER_TEST(test_pr_confirmation_gate);

void test_pr_gh_errors()
{
  PrConfig cfg;
  PrRepo repo{"o/r", "main"};
  std::vector<PrInfo> prs;
  PrFakeRunner fake;

  // gh isn't installed
  assert(ListPrs(fake, cfg, "", repo, prs).kind == PrError::GH_MISSING);
  fake.Say(1, "To get started with GitHub CLI, please run:  gh auth login");
  assert(ListPrs(fake, cfg, "", repo, prs).kind == PrError::NOT_AUTHENTICATED);
  fake.Say(1, "GraphQL: Could not resolve to a Repository");
  PrError err = ListPrs(fake, cfg, "", repo, prs);
  assert(err.kind == PrError::FAILED && err.message.find("Could not resolve") != std::string::npos);
  fake.Say(0, "oops");
  assert(ListPrs(fake, cfg, "", repo, prs).kind == PrError::BAD_OUTPUT);
  fake.Say(0, R"([{"number":5,"headRefName":"h","baseRefName":"main"}])");
  assert(!ListPrs(fake, cfg, "", repo, prs) && prs.size() == 1);
  const auto &call = fake.calls.back();
  assert(call[0] == "gh" && call[1] == "pr" && call[2] == "list");
  assert(std::find(call.begin(), call.end(), "--limit") != call.end());

  fake.Say(0, R"({"nameWithOwner":"o/r","defaultBranchRef":{"name":"trunk"}})");
  PrRepo found;
  assert(!DetectRepo(fake, cfg, "/x", found) && found.name == "o/r" && found.default_branch == "trunk");
  fake.Say(0, "{}");
  assert(DetectRepo(fake, cfg, "/x", found).kind == PrError::BAD_OUTPUT);

  cfg.gh_path = "/opt/gh";
  fake.Say(0, "[]");
  assert(!ListPrs(fake, cfg, "", repo, prs) && fake.calls.back()[0] == "/opt/gh");
}
REGISTER_TEST(test_pr_gh_errors);

// The calls run on a pool thread and the state moves only on this one.
void test_pr_run_on_pool()
{
  PrPlan plan = PlanMerge(pr_test_chain({pr_test_info(1, "a", "main")}), 1, "o/r", "squash");
  PrFakeRunner fake;
  fake.Say(0, PR_UUID_JSON);
  fake.Say(0, PR_MERGED);
  MainInbox inbox;
  AsyncJobPool pool(inbox, 1);
  PrRun run;
  PrConfig cfg;
  run.Start(pr_test_confirm(plan), plan, cfg, "", fake, &pool, 0);
  assert(run.State() == PrRunState::RUNNING);
  for (int i = 0; i < 2000 && !run.Finished(); i++) {
    inbox.Drain();
    run.Tick((U64)i);
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  assert(run.State() == PrRunState::MERGED && fake.calls.size() == 2);
}
REGISTER_TEST(test_pr_run_on_pool);

void test_pr_config()
{
  Config config;
  assert(config.pr.gh_path == "gh" && config.pr.merge_method == "squash" && config.pr.poll_timeout_s == 300);
  std::filesystem::path path = std::filesystem::temp_directory_path() / "redactor_pr_config_test.toml";
  {
    std::ofstream(path) << "[pr]\ngh_path = \"/x/gh\"\nmerge_method = \"merge\"\npoll_timeout_s = 60\n";
  }
  auto loaded = Config::Load(path.string());
  assert(std::holds_alternative<Config>(loaded));
  Config c = std::get<Config>(loaded);
  assert(c.pr.gh_path == "/x/gh" && c.pr.merge_method == "merge" && c.pr.poll_timeout_s == 60);
  std::string why;
  assert(c.Validate(why));
  assert(c.Save(path.string()));
  auto again = Config::Load(path.string());
  assert(std::holds_alternative<Config>(again) && std::get<Config>(again).pr.merge_method == "merge");
  std::filesystem::remove(path);

  c.pr.merge_method = "fast-forward";
  assert(!c.Validate(why) && why.find("merge_method") != std::string::npos);
  c.pr.merge_method = "squash";
  c.pr.poll_timeout_s = 1;
  assert(!c.Validate(why));
}
REGISTER_TEST(test_pr_config);

#if !defined(_WIN32) && !defined(__EMSCRIPTEN__)
void test_pr_real_runner()
{
  IProcessRunner &runner = RealProcessRunner();
  auto spec = [](std::vector<std::string> argv, std::string cwd = "", int timeout_ms = 60000) {
    ProcessSpec s;
    s.argv = std::move(argv);
    s.cwd = std::move(cwd);
    s.timeout_ms = timeout_ms;
    return s;
  };
  ProcessResult r = runner.Run(spec({"echo", "hello world"}));
  assert(r.started && r.exit == 0 && !r.timed_out && r.output == "hello world\n");

  // stderr is in the output too, and the exit status comes through
  r = runner.Run(spec({"sh", "-c", "echo out; echo err >&2; exit 3"}));
  assert(r.started && r.exit == 3);
  assert(r.output.find("out") != std::string::npos && r.output.find("err") != std::string::npos);

  // arguments are never interpreted by a shell
  r = runner.Run(spec({"echo", "$(echo hi); `x` *"}));
  assert(r.output == "$(echo hi); `x` *\n");

  r = runner.Run(spec({"/definitely/not/a/program"}));
  assert(!r.started);

  r = runner.Run(spec({"pwd"}, "/", 5000));
  assert(r.started && r.output == "/\n");

  ProcessSpec slow;
  slow.argv = {"sleep", "30"};
  slow.timeout_ms = 200;
  U64 start = PrNowMs();
  r = runner.Run(slow);
  assert(r.started && r.timed_out);
  assert(PrNowMs() - start < 5000);

  // a program that ignores SIGTERM is killed anyway
  slow.argv = {"sh", "-c", "trap '' TERM; sleep 30"};
  start = PrNowMs();
  r = runner.Run(slow);
  assert(r.timed_out && PrNowMs() - start < 10000);
}
REGISTER_TEST(test_pr_real_runner);
#endif

// Nothing but the PR code may reach for a real process runner.
void test_pr_real_runner_only_where_allowed()
{
  namespace fs = std::filesystem;
  fs::path dir = fs::path(__FILE__).parent_path().parent_path() / "src";
  if (!fs::exists(dir)) TestSkip("sources not found next to the test files");
  for (const auto &entry : fs::recursive_directory_iterator(dir)) {
    if (!entry.is_regular_file()) continue;
    std::string name = entry.path().filename().string();
    if (name.rfind("GhCli", 0) == 0 || (name.rfind("Pr", 0) == 0 && (name.find("PrService") == 0 || name.find("PrView") == 0 || name.find("PrConfirm") == 0))) continue;
    std::ifstream in(entry.path());
    std::stringstream text;
    text << in.rdbuf();
    assert(text.str().find("RealProcessRunner") == std::string::npos);
  }
}
REGISTER_TEST(test_pr_real_runner_only_where_allowed);

void test_pr_view_helpers()
{
  PrInfo pr = pr_test_info(1, "a", "main", true);
  pr.checks = PrChecks::FAILING;
  pr.mergeable = PrMergeable::CONFLICTING;
  pr.cross_repo = true;
  std::vector<PrBadge> badges = PrBadges(pr);
  assert(badges.size() == 4 && badges[0].text == "draft" && badges[1].text == "checks fail");
  assert(badges[2].text == "conflict" && badges[3].text == "fork");
  assert(PrBadges(pr_test_info(2, "b", "a")).empty());

  assert(PrBlockReason(pr_test_info(1, "a", "main"), true).empty());
  assert(!PrBlockReason(pr_test_info(1, "a", "main"), false).empty());
  assert(!PrBlockReason(pr, true).empty());

  assert(PrAgeLabel(1) == "just now" && PrAgeLabel(40) == "40 s ago");
  assert(PrAgeLabel(180) == "3 min ago" && PrAgeLabel(7300) == "2 h ago");

  PrStack stack = pr_test_chain({pr_test_info(1, "a", "main", true), pr_test_info(2, "b", "a")});
  PrPlan plan = PlanMerge(stack, 2, "o/r", "squash");
  std::string cmd = PrTerminalCommand(plan);
  assert(cmd.rfind("gh pr ready 1 && gh api -X PUT repos/o/r/pulls/1/merge-async", 0) == 0);
  assert(cmd.find("{uuid}") == std::string::npos && cmd.find(" && ") != std::string::npos);

  assert(PrErrorHint({PrError::NOT_AUTHENTICATED, "x"}).find("gh auth login") != std::string::npos);
  assert(PrErrorHint({PrError::FAILED, "boom"}) == "boom");
  assert(PrErrorHint({}).empty());
}
REGISTER_TEST(test_pr_view_helpers);

// ListPrs against the fake, on a pool thread, its answer drained on this one.
void test_pr_list_on_pool()
{
  struct Job { PrError err; std::vector<PrInfo> prs; bool done = false; };
  RefCnt<Job> job = RefCnt<Job>::Make();
  PrFakeRunner fake;
  fake.Say(0, R"([{"number":4,"headRefName":"h","baseRefName":"main"}])");
  MainInbox inbox;
  AsyncJobPool pool(inbox, 1);
  PrConfig cfg;
  pool.Enqueue([job, &fake, cfg]() { job->err = ListPrs(fake, cfg, "", {"o/r", "main"}, job->prs); },
               [job]() { job->done = true; });
  for (int i = 0; i < 2000 && !job->done; i++) {
    inbox.Drain();
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  assert(job->done && !job->err && job->prs.size() == 1 && job->prs[0].number == 4);
}
REGISTER_TEST(test_pr_list_on_pool);

void test_pr_confirm_message_wraps()
{
  PrPlan plan = PlanMerge(pr_test_chain({pr_test_info(1, "a", "main")}), 1, "o/r", "squash");
  PrConfirmDialog dialog;
  assert(dialog.Request(plan, "test", "now", [](PrDecision, PrConfirmed) {}));
  std::string msg = dialog.Message();
  // no line is long, and joining the pieces back gives the command as planned
  std::stringstream lines(msg);
  std::string line, joined;
  bool in_commands = false;
  while (std::getline(lines, line)) {
    assert(line.size() < 90);
    if (line.rfind("  ", 0) == 0) {
      in_commands = true;
      std::string piece = line.substr(line.rfind("      ", 0) == 0 ? 6 : 2);
      if (piece.size() >= 2 && piece.compare(piece.size() - 2, 2, " \\") == 0) piece.erase(piece.size() - 2), piece += ' ';
      joined += piece;
      if (line.size() < 2 || line.compare(line.size() - 2, 2, " \\") != 0) joined += '\n';
    }
  }
  assert(in_commands);
  for (const PrStep &step : plan.steps) assert(joined.find(DisplayLine(step) + "\n") != std::string::npos);
}
REGISTER_TEST(test_pr_confirm_message_wraps);

void test_pr_json_for_tools()
{
  PrStack stack = pr_test_chain({pr_test_info(1, "a", "main", true), pr_test_info(2, "b", "a")});
  stack.prs[1].mergeable = PrMergeable::CONFLICTING;
  PrStacks stacks;
  stacks.stacks.push_back(stack);
  stacks.orphans.push_back(pr_test_info(9, "o", "gone"));
  cJSON *json = cJSON_Parse(PrStacksJson({"o/r", "main"}, stacks, 42).c_str());
  assert(json && cJSON_IsTrue(cJSON_GetObjectItem(json, "success")));
  assert(std::string(cJSON_GetObjectItem(json, "repo")->valuestring) == "o/r");
  assert(cJSON_GetObjectItem(json, "ageSeconds")->valueint == 42);
  cJSON *first_stack = cJSON_GetArrayItem(cJSON_GetObjectItem(json, "stacks"), 0);
  cJSON *prs = cJSON_GetObjectItem(first_stack, "pullRequests");
  assert(cJSON_GetArraySize(prs) == 2);
  assert(cJSON_GetObjectItem(cJSON_GetArrayItem(prs, 0), "number")->valueint == 1);
  assert(cJSON_IsTrue(cJSON_GetObjectItem(cJSON_GetArrayItem(prs, 0), "draft")));
  assert(cJSON_GetObjectItem(cJSON_GetArrayItem(prs, 1), "manual") != nullptr);
  assert(cJSON_GetArraySize(cJSON_GetObjectItem(json, "notInAStack")) == 1);
  cJSON_Delete(json);

  PrPlan plan = PlanMerge(stack, 1, "o/r", "squash");
  json = cJSON_Parse(PrPlanJson(plan).c_str());
  assert(cJSON_IsTrue(cJSON_GetObjectItem(json, "success")));
  assert(cJSON_GetArraySize(cJSON_GetObjectItem(json, "commands")) == (int)plan.steps.size());
  assert(std::string(cJSON_GetObjectItem(json, "note")->valuestring).find("Nothing was run") != std::string::npos);
  cJSON_Delete(json);

  // a blocked plan says why and has no commands
  json = cJSON_Parse(PrPlanJson(PlanMerge(stack, 2, "o/r", "squash")).c_str());
  assert(!cJSON_IsTrue(cJSON_GetObjectItem(json, "success")));
  assert(cJSON_GetObjectItem(json, "blocked") && cJSON_GetArraySize(cJSON_GetObjectItem(json, "commands")) == 0);
  cJSON_Delete(json);

  json = cJSON_Parse(PrErrorJson({PrError::NOT_AUTHENTICATED, "log in"}).c_str());
  assert(std::string(cJSON_GetObjectItem(json, "error")->valuestring) == "not_authenticated");
  cJSON_Delete(json);
}
REGISTER_TEST(test_pr_json_for_tools);

// The race seen merging #261 and #265: a refusal right after the PR below merged
// goes away a moment later. The same commands run again, after a pause.
void test_pr_run_retries_a_refused_merge()
{
  PrPlan plan = PlanMerge(pr_test_chain({pr_test_info(1, "a", "main")}), 1, "o/r", "squash");
  PrConfig cfg;

  PrFakeRunner fake;
  fake.Say(0, PR_UUID_JSON);
  fake.Say(0, R"({"status":"failed"})");   // GitHub fails the merge...
  fake.Say(0, R"({"status":"pending","details":{"uuid":"u9"}})"); // ...the same command, again
  fake.Say(0, PR_MERGED);
  PrRun run;
  run.Start(pr_test_confirm(plan), plan, cfg, "", fake, nullptr, 0);
  run.Tick(0);                 // poll: failed, retry scheduled
  assert(fake.calls.size() == 2 && run.State() == PrRunState::WAITING);
  run.Tick(4999);
  assert(fake.calls.size() == 2); // not before the pause
  run.Tick(5000);
  assert(fake.calls.size() == 3 && fake.calls[2] == fake.calls[0]); // the very same merge command
  run.Tick(5000);
  assert(run.State() == PrRunState::MERGED);
  assert(fake.calls[3].back() == "repos/o/r/pulls/1/merge-async/u9");

  // and a refused PUT
  PrFakeRunner fake2;
  fake2.Say(1, "HTTP 422");
  fake2.Say(0, PR_UUID_JSON);
  fake2.Say(0, PR_MERGED);
  PrRun run2;
  run2.Start(pr_test_confirm(plan), plan, cfg, "", fake2, nullptr, 0);
  assert(run2.State() == PrRunState::WAITING);
  for (U64 t = 0; t < 20000 && !run2.Finished(); t += 1000) run2.Tick(t);
  assert(run2.State() == PrRunState::MERGED && fake2.calls.size() == 3 && fake2.calls[0] == fake2.calls[1]);
}
REGISTER_TEST(test_pr_run_retries_a_refused_merge);

void test_parse_issues_reads_gh_json()
{
  std::vector<IssueInfo> issues;
  PrError err = ParseIssues(R"([
    {"number":12,"title":"Crash on save","author":{"login":"ann"},
     "labels":[{"name":"bug"},{"name":"ui"}],"url":"https://github.com/o/r/issues/12",
     "updatedAt":"2026-10-14T12:34:56Z"},
    {"number":13,"title":"Typo","author":null,"labels":[],"url":"https://github.com/o/r/issues/13",
     "updatedAt":"2026-10-01T00:00:00Z"}])", issues);
  assert(!err);
  assert(issues.size() == 2);
  assert(issues[0].number == 12 && issues[0].title == "Crash on save");
  assert(issues[0].author == "ann");
  assert((issues[0].labels == std::vector<std::string>{"bug", "ui"}));
  assert(issues[0].url == "https://github.com/o/r/issues/12");
  U64 when = 0;
  assert(ParseUtcSeconds("2026-10-14T12:34:56Z", when) && issues[0].updated_at_s == when);
  // a deleted account (null author) and no labels are fine
  assert(issues[1].author.empty() && issues[1].labels.empty());
}
REGISTER_TEST(test_parse_issues_reads_gh_json);

void test_parse_issues_rejects_bad_output()
{
  std::vector<IssueInfo> issues;
  assert(ParseIssues("not json", issues).kind == PrError::BAD_OUTPUT);
  assert(ParseIssues(R"({"number":1})", issues).kind == PrError::BAD_OUTPUT);
  assert(ParseIssues(R"([{"title":"no number","updatedAt":"2026-10-14T00:00:00Z"}])", issues).kind == PrError::BAD_OUTPUT);
  // a bad date only leaves the row undated; the issue stays in the list
  assert(!ParseIssues(R"([{"number":1,"title":"t","updatedAt":"yesterday"}])", issues) && issues.size() == 1 && issues[0].updated_at_s == 0);
  assert(!ParseIssues("[]", issues) && issues.empty());
}
REGISTER_TEST(test_parse_issues_rejects_bad_output);

void test_list_issues_asks_gh_for_open_issues()
{
  PrFakeRunner runner;
  runner.Say(0, R"([{"number":7,"title":"t","author":{"login":"a"},"labels":[],"url":"u","updatedAt":"2026-10-14T00:00:00Z"}])");
  PrRepo repo{"o/r", "main"};
  std::vector<IssueInfo> issues;
  assert(!ListIssues(runner, PrConfig{}, ".", repo, issues));
  assert(issues.size() == 1 && issues[0].number == 7);
  const std::vector<std::string> want = {"gh", "issue", "list", "-R", "o/r", "--state", "open", "--limit", "200", "--json",
    "number,title,author,labels,url,updatedAt"};
  assert(runner.calls.size() == 1 && runner.calls[0] == want);
}
REGISTER_TEST(test_list_issues_asks_gh_for_open_issues);

void test_list_issues_reports_not_logged_in()
{
  PrFakeRunner runner;
  runner.Say(1, "To get started with GitHub CLI, please run:  gh auth login");
  PrRepo repo{"o/r", "main"};
  std::vector<IssueInfo> issues;
  assert(ListIssues(runner, PrConfig{}, ".", repo, issues).kind == PrError::NOT_AUTHENTICATED);
}
REGISTER_TEST(test_list_issues_reports_not_logged_in);

void test_utc_dates_parse()
{
  U64 t = 0;
  assert(ParseUtcSeconds("1970-01-02T00:00:00Z", t) && t == 86400);
  assert(ParseUtcSeconds("2000-02-29T23:59:59Z", t));
  assert(!ParseUtcSeconds("2000-02-29 23:59:59", t));
}
REGISTER_TEST(test_utc_dates_parse);
