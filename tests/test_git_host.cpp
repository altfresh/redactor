#include "test_common.hpp"
#include "Basics/FS.hpp"
#include "TextEngine/Buffer.hpp"
#include "Ext/Extension.hpp"
#include "Ext/GitHost.hpp"
#include "Ext/UmkaHostApi.hpp"
#include "Ext/UmkaRunner.hpp"
#include "Ext/LuaRunner.hpp"
#include "Ext/LuaHostApi.hpp"
#include <thread>

static const char *GIT_SCRIPT = R"(
import (
  "editor.um"
  "git.um"
)

fn askAvailable*() {
  if git::available() {
    editor::newBuffer("available")
  } else {
    editor::newBuffer("not available")
  }
}

fn askPermitted*() {
  if git::permitted() {
    editor::newBuffer("permitted")
  } else {
    editor::newBuffer("not permitted")
  }
}

fn callGetStatus*() {
  if git::getStatus(101) {
    editor::newBuffer("status queued")
  } else {
    editor::newBuffer("status refused")
  }
}

fn callGetBranches*() {
  git::getBranches(102)
}

fn callGetCommits*() {
  git::getCommits(103, 5, "HEAD")
}

fn callGetStashes*() {
  git::getStashes(104)
}

fn callGetDiff*() {
  git::getDiff(105, "file.txt", false)
}

fn callStageFile*() {
  git::stageFile(106, "file.txt")
}

fn callUnstageFile*() {
  git::unstageFile(107, "file.txt")
}

fn callStageAll*() {
  git::stageAll(108)
}

fn callCommit*() {
  git::commit(109, "test commit")
}

fn callSwitchBranch*() {
  git::switchBranch(110, "dev")
}

fn callCreateBranch*() {
  git::createBranch(111, "feature")
}

fn callStash*() {
  git::stash(112, "wip")
}

fn callStashPop*() {
  git::stashPop(113, "stash@{0}")
}

fn callStashDrop*() {
  git::stashDrop(114, "stash@{0}")
}

fn callFetch*() {
  git::fetch(115, "origin")
}

fn callPull*() {
  git::pull(116, "origin", "main")
}

fn callPush*() {
  git::push(117, "origin", "main", true)
}

fn onGitResult*(kind: str, reqId: int, payload: str) {
  editor::newBuffer(sprintf("%s|%d|%s", kind, reqId, payload))
}
)";

struct GitFixture
{
  GitHost host;
  ConsentGate consent;
  std::vector<std::string> asked;
  std::vector<std::string> buffers;
  std::vector<std::pair<std::string, std::string>> diffs; // (title, patch) from editor::openDiff
  int window_a = 0, window_b = 0;
  std::vector<std::string> history_calls;   // "path|maxCount" as the host passed them to GitService
  std::vector<std::string> file_diff_calls; // "hash|path"

  GitFixture()
  {
    host.cwd_of = [](void *) { return std::string("."); };
    host.consent = &consent;
    consent.ask = [this](void *, const std::string &plugin, Capability) { asked.push_back(plugin); };
    host.detect_repo = [](std::string_view) { return std::optional<std::string>("/fake/repo"); };

    host.get_branches = [](std::string_view, std::string &cur) {
      cur = "main";
      return std::vector<std::string>{"main", "dev"};
    };

    host.get_commit_diff = [](std::string_view, std::string_view hash) { return "commit " + std::string(hash) + "\n"; };

    host.get_ahead_behind = [](std::string_view) {
      GitAheadBehind ab;
      ab.ahead = 1;
      ab.behind = 2;
      ab.upstream_branch = "origin/main";
      ab.has_upstream = true;
      return ab;
    };

    host.get_status = [](std::string_view) {
      GitFileStatus s1;
      s1.path = "src/main.cpp";
      s1.state = GitFileStatus::State::MODIFIED;
      s1.is_staged = false;
      GitFileStatus s2;
      s2.path = "README.md";
      s2.state = GitFileStatus::State::STAGED;
      s2.is_staged = true;
      return std::vector<GitFileStatus>{s1, s2};
    };

    host.get_commits = [](std::string_view, int, std::string_view) {
      GitCommitInfo c;
      c.hash = "abcdef1234567890";
      c.short_hash = "abcdef1";
      c.author = "Alice";
      c.date = "2026-10-14";
      c.summary = "Fix bug";
      return std::vector<GitCommitInfo>{c};
    };

    host.get_stashes = [](std::string_view) {
      GitStashEntry s;
      s.index_str = "stash@{0}";
      s.date = "2026-10-14";
      s.message = "WIP changes";
      return std::vector<GitStashEntry>{s};
    };

    host.get_file_diff = [](std::string_view, std::string_view path, bool /*staged*/) {
      return "diff --git a/" + std::string(path) + " b/" + std::string(path) + "\n+new line";
    };
    host.get_commit_diff = [](std::string_view, std::string_view h) {
      return "commit " + std::string(h) + "\n+new line";
    };

    host.get_file_history = [this](std::string_view, std::string_view p, int max_c) {
      history_calls.push_back(std::string(p) + "|" + std::to_string(max_c));
      GitCommitInfo c;
      c.hash = "abcdef1234567890";
      c.short_hash = "abcdef1";
      c.author = "Alice";
      c.date = "2026-10-14";
      c.summary = "Fix bug";
      return std::vector<GitCommitInfo>{c};
    };
    host.get_commit_file_diff = [this](std::string_view, std::string_view h, std::string_view p) {
      file_diff_calls.push_back(std::string(h) + "|" + std::string(p));
      return "commit " + std::string(h) + " " + std::string(p) + "\n+new line";
    };

    host.stage_file = [](std::string_view, std::string_view) { return true; };
    host.unstage_file = [](std::string_view, std::string_view) { return true; };
    host.stage_all = [](std::string_view) { return true; };
    host.commit_fn = [](std::string_view, std::string_view) { return true; };
    host.switch_branch = [](std::string_view, std::string_view) { return true; };
    host.create_branch = [](std::string_view, std::string_view) { return true; };
    host.stash_fn = [](std::string_view, std::string_view) { return std::pair{true, "Saved working directory"}; };
    host.stash_pop = [](std::string_view, std::string_view) { return std::pair{true, "Dropped stash@{0}"}; };
    host.stash_drop = [](std::string_view, std::string_view) { return std::pair{true, "Dropped stash@{0}"}; };
    host.fetch_fn = [](std::string_view, std::string_view) { return std::pair{true, "fetch ok"}; };
    host.pull_fn = [](std::string_view, std::string_view, std::string_view) { return std::pair{true, "Already up to date."}; };
    host.push_fn = [](std::string_view, std::string_view, std::string_view, bool) { return std::pair{true, "Everything up-to-date"}; };

    ScriptHost::SetGitHost(&host);
    ScriptHost::SetOpenDiffFn([this](RedactorWindow *, std::string title, std::string patch) {
      diffs.emplace_back(std::move(title), std::move(patch));
    });
  }

  ~GitFixture()
  {
    ScriptHost::SetGitHost(nullptr);
    ScriptHost::SetOpenDiffFn(nullptr);
  }

  auto MakeRunner(const std::string &name, std::vector<std::string> permissions, const char *script = GIT_SCRIPT)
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

  auto MakeLuaRunner(const std::string &name, std::vector<std::string> permissions, const std::string &script)
    -> RefCnt<LuaRunner>
  {
    RefCnt<LuaRunner> runner = RefCnt<LuaRunner>::Make();
    runner->plugin_name = name;
    runner->capabilities = CapsOf(permissions);
    assert(runner->Init(name));
    assert(runner->RegisterHostModules());
    assert(runner->LoadScript("main.lua", script));
    return runner;
  }

  void CallLua(const RefCnt<LuaRunner> &runner, const char *fn, void *window)
  {
    EnterLua(runner, window);
    assert(runner->CallEntry(fn));
    LeaveLua();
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

  int Pump(void *window)
  {
    int delivered = 0;
    host.Pump(window,
      [&](const RefCnt<UmkaRunner> &runner, const GitResult &result) {
        delivered++;
        Enter(runner, window);
        assert(runner->CallEntryWithArgs("onGitResult",
          {UmkaArg::Str(result.kind), UmkaArg::Int(result.req_id), UmkaArg::Str(result.payload)}));
        Leave();
      },
      [&](const RefCnt<LuaRunner> &runner, const GitResult &result) {
        delivered++;
        EnterLua(runner, window);
        assert(runner->CallGitResult(result.kind, result.req_id, result.payload));
        LeaveLua();
      });
    return delivered;
  }
};

void test_git_manifest_permissions()
{
  auto manifest = ExtHost::ParseManifest("[plugin]\nname = \"p\"\nmain = \"main.um\"\npermissions = [\"git\", \"github\"]\n");
  assert(manifest && (manifest->capabilities == CapsOf({"git", "github"})));

  UmkaRunner runner;
  runner.capabilities = CapsOf({"git"});
  assert(runner.Has(Capability::GIT) && !runner.Has(Capability::TASKS) && !runner.Has(Capability::FILES));
}
REGISTER_TEST(test_git_manifest_permissions);

void test_git_host_availability_and_permission()
{
  GitFixture fix;
  auto unprivileged = fix.MakeRunner("unpriv", {});
  fix.Call(unprivileged, "askAvailable", &fix.window_a);
  assert(!fix.buffers.empty() && fix.buffers.back() == "available");
  fix.Call(unprivileged, "askPermitted", &fix.window_a);
  assert(!fix.buffers.empty() && fix.buffers.back() == "not permitted");

  auto privileged = fix.MakeRunner("priv", {"git"});
  fix.Call(privileged, "askPermitted", &fix.window_a);
  assert(!fix.buffers.empty() && fix.buffers.back() == "permitted");
}
REGISTER_TEST(test_git_host_availability_and_permission);

void test_git_host_consent_workflow()
{
  GitFixture fix;
  auto runner = fix.MakeRunner("git-plugin", {"git"});

  // 1. Submit when unasked asks the shared ConsentGate
  fix.Call(runner, "callGetStatus", &fix.window_a);
  assert(fix.buffers.back() == "status queued");
  assert(fix.asked.size() == 1 && fix.asked[0] == "git-plugin");
  assert(fix.host.GrantOf("git-plugin") == GitHost::Grant::ASKING);

  // 2. Deny consent
  fix.host.Answer("git-plugin", false);
  assert(fix.host.GrantOf("git-plugin") == GitHost::Grant::DENIED);

  int delivered = fix.Pump(&fix.window_a);
  assert(delivered == 1);
  assert(fix.buffers.back().rfind("denied|101|", 0) == 0);

  // 3. Subsequent submit when denied finishes immediately with denied
  fix.Call(runner, "callGetStatus", &fix.window_a);
  delivered = fix.Pump(&fix.window_a);
  assert(delivered == 1);
  assert(fix.buffers.back().rfind("denied|101|", 0) == 0);
}
REGISTER_TEST(test_git_host_consent_workflow);

// Git rides the same gate as tasks and SQLite: the gate holds the grant, asks with the GIT
// capability, and an answer through the gate releases the request.
void test_git_host_uses_shared_consent_gate()
{
  GitFixture fix;
  auto runner = fix.MakeRunner("git-plugin", {"git"});
  Capability asked_cap = Capability::COUNT;
  fix.consent.ask = [&](void *, const std::string &, Capability cap) { asked_cap = cap; };

  fix.Call(runner, "callGetStatus", &fix.window_a);
  assert(asked_cap == Capability::GIT);
  assert(fix.consent.GrantOf("git-plugin", Capability::GIT) == ConsentGate::Grant::ASKING);
  assert(fix.consent.GrantOf("git-plugin", Capability::GITHUB) == ConsentGate::Grant::UNASKED);

  fix.host.Answer("git-plugin", true);
  assert(fix.consent.GrantOf("git-plugin", Capability::GIT) == ConsentGate::Grant::GRANTED);
  assert(fix.host.GrantOf("git-plugin") == GitHost::Grant::GRANTED);
  assert(fix.Pump(&fix.window_a) == 1);
  assert(fix.buffers.back().rfind("status|101|", 0) == 0);

  // No gate at all: nobody can be asked, so the request is refused.
  GitFixture bare;
  bare.host.consent = nullptr;
  auto other = bare.MakeRunner("bare-plugin", {"git"});
  bare.Call(other, "callGetStatus", &bare.window_a);
  assert(bare.Pump(&bare.window_a) == 1);
  assert(bare.buffers.back().rfind("denied|101|", 0) == 0);
}
REGISTER_TEST(test_git_host_uses_shared_consent_gate);

void test_git_host_trusted_plugin_skips_consent()
{
  GitFixture fix;
  fix.consent.trusted.insert("git-plugin");
  auto runner = fix.MakeRunner("git-plugin", {"git"});

  fix.Call(runner, "callGetStatus", &fix.window_a);
  assert(fix.asked.empty());
  assert(fix.host.GrantOf("git-plugin") == GitHost::Grant::GRANTED);
  assert(fix.Pump(&fix.window_a) == 1);
  assert(fix.buffers.back().rfind("status|101|", 0) == 0);

  // A refusal can't revoke a bundled plugin, and an untrusted plugin still asks.
  fix.host.Answer("git-plugin", false);
  assert(fix.host.GrantOf("git-plugin") == GitHost::Grant::GRANTED);
  auto other = fix.MakeRunner("other-plugin", {"git"});
  fix.Call(other, "callGetStatus", &fix.window_a);
  assert(fix.asked.size() == 1 && fix.asked[0] == "other-plugin");
}
REGISTER_TEST(test_git_host_trusted_plugin_skips_consent);

void test_git_host_discard_and_show_commit()
{
  GitFixture fix;
  fix.consent.trusted.insert("git-plugin");
  std::vector<std::string> discarded;
  fix.host.discard_file = [&](std::string_view, std::string_view p) { discarded.emplace_back(p); return true; };
  fix.host.get_commit_diff = [](std::string_view, std::string_view h) { return "commit " + std::string(h); };
  auto runner = fix.MakeRunner("git-plugin", {"git"}, R"(
import (
  "editor.um"
  "git.um"
)
fn go*(path: str) { git::discardFile(1, path) }
fn show*(hash: str) { git::showCommit(2, hash) }
fn onGitResult*(kind: str, reqId: int, payload: str) { editor::newBuffer(sprintf("%s|%d|%s", kind, reqId, payload)) }
)");

  fix.Enter(runner, &fix.window_a);
  assert(runner->CallEntryWithStrArgs("go", {"src/a.cpp"}));
  assert(runner->CallEntryWithStrArgs("go", {"../outside"}));
  assert(runner->CallEntryWithStrArgs("go", {"/etc/passwd"}));
  assert(runner->CallEntryWithStrArgs("show", {"abc123"}));
  fix.Leave();
  assert(fix.Pump(&fix.window_a) == 4);
  assert(discarded == std::vector<std::string>{"src/a.cpp"}); // paths outside the repo never reach git
  assert(fix.buffers[fix.buffers.size() - 4] == "discard|1|ok");
  assert(fix.buffers[fix.buffers.size() - 3].rfind("error|1|", 0) == 0);
  assert(fix.buffers[fix.buffers.size() - 2].rfind("error|1|", 0) == 0);
  assert(fix.buffers.back() == "diff|2|commit abc123");
}
REGISTER_TEST(test_git_host_discard_and_show_commit);

void test_git_host_open_file_resolves_against_the_repo()
{
  GitFixture fix;
  fix.consent.trusted.insert("git-plugin");
  auto runner = fix.MakeRunner("git-plugin", {"git"}, R"(
import (
  "editor.um"
  "git.um"
)
fn open*(path: str) {
  if git::openFile(path) {
    editor::newBuffer(path + "|true")
  } else {
    editor::newBuffer(path + "|false")
  }
}
)");
  std::vector<std::string> opened;
  ScriptHost::SetActiveWindow((RedactorWindow *)&fix.window_a, nullptr, nullptr,
    [&](RedactorWindow *, std::string p) { opened.push_back(p); },
    [&](RedactorWindow *, std::string c) { fix.buffers.push_back(c); });
  ScriptHost::SetActiveRunner(runner);
  assert(runner->CallEntryWithStrArgs("open", {"src/a.cpp"}));
  assert(runner->CallEntryWithStrArgs("open", {"../x"}));
  assert(runner->CallEntryWithStrArgs("open", {"/etc/passwd"}));
  fix.Leave();
  assert(opened == std::vector<std::string>{"/fake/repo/src/a.cpp"});
  assert(fix.buffers[fix.buffers.size() - 3] == "src/a.cpp|true");
  assert(fix.buffers[fix.buffers.size() - 2] == "../x|false");
  assert(fix.buffers.back() == "/etc/passwd|false");

  // An unasked plugin gets nothing
  GitFixture other;
  auto stranger = other.MakeRunner("git-plugin", {"git"}, R"(
import (
  "git.um"
)
fn open*() { git::openFile("a.txt") }
)");
  opened.clear();
  ScriptHost::SetActiveWindow((RedactorWindow *)&other.window_a, nullptr, nullptr,
    [&](RedactorWindow *, std::string p) { opened.push_back(p); }, nullptr);
  ScriptHost::SetActiveRunner(stranger);
  assert(stranger->CallEntryWithStrArgs("open", {}));
  other.Leave();
  assert(opened.empty());
}
REGISTER_TEST(test_git_host_open_file_resolves_against_the_repo);

// A window with no folder open has no project: its git requests are refused,
// instead of running in whatever folder the app was started from.
void test_git_host_refused_without_a_folder()
{
  GitFixture fix;
  int git_calls = 0;
  fix.host.cwd_of = [](void *) { return std::string(); };
  fix.host.detect_repo = [&](std::string_view) {
    git_calls++;
    return std::optional<std::string>("/fake/repo");
  };
  fix.host.stage_all = [&](std::string_view) {
    git_calls++;
    return true;
  };
  auto runner = fix.MakeRunner("git-plugin", {"git"});
  fix.Call(runner, "callStageAll", &fix.window_a);
  fix.host.Answer("git-plugin", true);
  assert(fix.Pump(&fix.window_a) == 1);
  assert(fix.buffers.back() == "error|108|No folder is open");
  assert(fix.host.RepoFilePath(*runner, &fix.window_a, "README.md").empty());
  assert(git_calls == 0);
}
REGISTER_TEST(test_git_host_refused_without_a_folder);

void test_git_host_granted_and_all_operations()
{
  GitFixture fix;
  auto runner = fix.MakeRunner("git-plugin", {"git"});

  // Call status, prompt consent, and grant it
  fix.Call(runner, "callGetStatus", &fix.window_a);
  fix.host.Answer("git-plugin", true);
  assert(fix.host.GrantOf("git-plugin") == GitHost::Grant::GRANTED);

  int delivered = fix.Pump(&fix.window_a);
  assert(delivered == 1);
  std::string status_result = fix.buffers.back();
  assert(status_result.rfind("status|101|branch\tmain\t1\t2\torigin/main\n", 0) == 0);
  assert(status_result.find("file\t0\tmodified\tsrc/main.cpp\n") != std::string::npos);
  assert(status_result.find("file\t1\tstaged\tREADME.md\n") != std::string::npos);

  // Test branches
  fix.Call(runner, "callGetBranches", &fix.window_a);
  assert(fix.Pump(&fix.window_a) == 1);
  assert(fix.buffers.back() == "branches|102|current\tmain\nbranch\tmain\nbranch\tdev\n");

  // Test commits
  fix.Call(runner, "callGetCommits", &fix.window_a);
  assert(fix.Pump(&fix.window_a) == 1);
  assert(fix.buffers.back() == "commits|103|abcdef1234567890\tabcdef1\tAlice\t2026-10-14\tFix bug\n");

  // Test stashes
  fix.Call(runner, "callGetStashes", &fix.window_a);
  assert(fix.Pump(&fix.window_a) == 1);
  assert(fix.buffers.back() == "stashes|104|stash@{0}\t2026-10-14\tWIP changes\n");

  // Test diff
  fix.Call(runner, "callGetDiff", &fix.window_a);
  assert(fix.Pump(&fix.window_a) == 1);
  assert(fix.buffers.back() == "diff|105|diff --git a/file.txt b/file.txt\n+new line");

  // Test stage file
  fix.Call(runner, "callStageFile", &fix.window_a);
  assert(fix.Pump(&fix.window_a) == 1);
  assert(fix.buffers.back() == "stage|106|ok");

  // Test unstage file
  fix.Call(runner, "callUnstageFile", &fix.window_a);
  assert(fix.Pump(&fix.window_a) == 1);
  assert(fix.buffers.back() == "unstage|107|ok");

  // Test stage all
  fix.Call(runner, "callStageAll", &fix.window_a);
  assert(fix.Pump(&fix.window_a) == 1);
  assert(fix.buffers.back() == "stage_all|108|ok");

  // Test commit
  fix.Call(runner, "callCommit", &fix.window_a);
  assert(fix.Pump(&fix.window_a) == 1);
  assert(fix.buffers.back() == "commit|109|ok");

  // Test switch branch
  fix.Call(runner, "callSwitchBranch", &fix.window_a);
  assert(fix.Pump(&fix.window_a) == 1);
  assert(fix.buffers.back() == "switch_branch|110|ok");

  // Test create branch
  fix.Call(runner, "callCreateBranch", &fix.window_a);
  assert(fix.Pump(&fix.window_a) == 1);
  assert(fix.buffers.back() == "create_branch|111|ok");

  // Test stash
  fix.Call(runner, "callStash", &fix.window_a);
  assert(fix.Pump(&fix.window_a) == 1);
  assert(fix.buffers.back() == "stash|112|Saved working directory");

  // Test stash pop
  fix.Call(runner, "callStashPop", &fix.window_a);
  assert(fix.Pump(&fix.window_a) == 1);
  assert(fix.buffers.back() == "stash_pop|113|Dropped stash@{0}");

  // Test stash drop
  fix.Call(runner, "callStashDrop", &fix.window_a);
  assert(fix.Pump(&fix.window_a) == 1);
  assert(fix.buffers.back() == "stash_drop|114|Dropped stash@{0}");

  // Test fetch
  fix.Call(runner, "callFetch", &fix.window_a);
  assert(fix.Pump(&fix.window_a) == 1);
  assert(fix.buffers.back() == "fetch|115|fetch ok");

  // Test pull
  fix.Call(runner, "callPull", &fix.window_a);
  assert(fix.Pump(&fix.window_a) == 1);
  assert(fix.buffers.back() == "pull|116|Already up to date.");

  // Test push
  fix.Call(runner, "callPush", &fix.window_a);
  assert(fix.Pump(&fix.window_a) == 1);
  assert(fix.buffers.back() == "push|117|Everything up-to-date");
}
REGISTER_TEST(test_git_host_granted_and_all_operations);

void test_git_host_not_a_repo()
{
  GitFixture fix;
  fix.host.detect_repo = [](std::string_view) { return std::nullopt; };
  auto runner = fix.MakeRunner("git-plugin", {"git"});

  fix.Call(runner, "callGetStatus", &fix.window_a);
  fix.host.Answer("git-plugin", true);

  int delivered = fix.Pump(&fix.window_a);
  assert(delivered == 1);
  assert(fix.buffers.back() == "error|101|Not a git repository");
}
REGISTER_TEST(test_git_host_not_a_repo);

void test_git_host_reload_and_forget_window()
{
  GitFixture fix;
  auto runner = fix.MakeRunner("git-plugin", {"git"});
  fix.Call(runner, "callGetStatus", &fix.window_a);
  assert(fix.host.GrantOf("git-plugin") == GitHost::Grant::ASKING);

  // Forget window removes pending requests and resets asking grant if no other window waits
  fix.host.ForgetWindow(&fix.window_a);
  assert(fix.host.GrantOf("git-plugin") == GitHost::Grant::UNASKED);
  assert(fix.Pump(&fix.window_a) == 0);

  // Reload invalidates old generations
  fix.Call(runner, "callGetStatus", &fix.window_a);
  fix.host.Reload("git-plugin");
  fix.host.Answer("git-plugin", true);
  // Old generation result was queued with gen 0, Reload bumped gen to 1
  assert(fix.Pump(&fix.window_a) == 0);
}
REGISTER_TEST(test_git_host_reload_and_forget_window);

void test_git_host_async_job_pool()
{
  GitFixture fix;
  MainInbox inbox;
  AsyncJobPool pool(inbox, 2);
  fix.host.pool = &pool;

  auto runner = fix.MakeRunner("async-plugin", {"git"});
  fix.Call(runner, "callGetStatus", &fix.window_a);
  fix.host.Answer("async-plugin", true);

  // Wait for job pool to complete background worker thread task
  int attempts = 0;
  while (attempts++ < 100) {
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
    inbox.Drain();
    if (fix.Pump(&fix.window_a) > 0) break;
  }

  assert(!fix.buffers.empty());
  assert(fix.buffers.back().rfind("status|101|branch\tmain", 0) == 0);
}
REGISTER_TEST(test_git_host_async_job_pool);

void test_git_extension()
{
  auto script = FS::ReadRawFileString("extensions/git/main.um");
  auto toml = FS::ReadRawFileString("extensions/git/plugin.toml");
  if (!script || !toml) TestSkip("not run from the repository root");
  auto manifest = ExtHost::ParseManifest(*toml);
  assert(manifest);
  assert(manifest->capabilities == CapsOf({"git"}));
  assert(manifest->panels.size() == 1 && manifest->panels[0].id == "git");
  assert(manifest->panels[0].render_fn == "renderGitPanel");

  GitFixture fx;
  auto runner = fx.MakeRunner("git", CapNames(manifest->capabilities), script->c_str());

  // 1. Opening the panel loads status by itself, which triggers the consent request
  fx.Enter(runner, &fx.window_a);
  ScriptHost::SetCurrentPanel("git/git");
  assert(runner->CallEntryWithStrArgs("renderGitPanel", {"git"}));
  ScriptHost::SetCurrentPanel("");
  fx.Leave();
  assert(fx.asked == std::vector<std::string>{"git"});

  // 2. Grant consent and pump result
  fx.host.Answer("git", true);
  assert(fx.Pump(&fx.window_a) == 1);

  // 3. Render panel with status view (already loaded: no second request)
  fx.Enter(runner, &fx.window_a);
  ScriptHost::SetCurrentPanel("git/git");
  assert(runner->CallEntryWithStrArgs("renderGitPanel", {"git"}));
  DeclarativeWidget root;
  assert(ScriptHost::TakePanelRoot(root));
  ScriptHost::SetCurrentPanel("");
  fx.Leave();

  // Root should be a column with header and commit form and staged/unstaged
  assert(root.kind == WidgetKind::COLUMN);
  assert(!root.children.empty());
  assert(fx.Pump(&fx.window_a) == 0);

  // 4. Test stage file event
  fx.Enter(runner, &fx.window_a);
  assert(runner->CallEntryWithStrArgs("onPanelEvent", {"git", "stage:src/main.cpp"}));
  fx.Leave();
  // Delivering stage result triggers refresh() which queues status in synchronous mode
  assert(fx.Pump(&fx.window_a) == 1); // stage result delivered
  assert(fx.Pump(&fx.window_a) == 1); // follow-up refresh status delivered

  // 5. Test switch to branches view
  fx.Enter(runner, &fx.window_a);
  assert(runner->CallEntryWithStrArgs("onPanelEvent", {"git", "mode_branches"}));
  fx.Leave();
  assert(fx.Pump(&fx.window_a) == 1); // branches result delivered

  // Render branches view
  fx.Enter(runner, &fx.window_a);
  ScriptHost::SetCurrentPanel("git/git");
  assert(runner->CallEntryWithStrArgs("renderGitPanel", {"git"}));
  assert(ScriptHost::TakePanelRoot(root));
  ScriptHost::SetCurrentPanel("");
  fx.Leave();

  // 6. A diff request opens the diff viewer, in a tab named for the file
  fx.Enter(runner, &fx.window_a);
  assert(runner->CallEntryWithStrArgs("onPanelEvent", {"git", "diff_s:README.md"}));
  fx.Leave();
  assert(fx.Pump(&fx.window_a) == 1);
  assert(fx.diffs.size() == 1);
  assert(fx.diffs.back().first == "README.md (staged)");
  assert(fx.diffs.back().second.find("diff --git") != std::string::npos);

  // ...and a commit in one named for its short hash
  fx.Enter(runner, &fx.window_a);
  assert(runner->CallEntryWithStrArgs("onPanelEvent", {"git", "show:0123456789abcdef0123"}));
  fx.Leave();
  assert(fx.Pump(&fx.window_a) == 1);
  assert(fx.diffs.size() == 2);
  assert(fx.diffs.back().first == "Commit 0123456");

  // 7. Test commit with input text
  std::map<std::pair<std::string, std::string>, std::string> panel_text_store;
  auto norm = [](const std::string &panel, const std::string &id) {
    std::string p = (panel == "git" || panel == "git/git") ? "git" : panel;
    return std::pair{p, id};
  };
  ScriptHost::SetPanelTextAccessors(
    [&](const std::string &panel, const std::string &id) {
      return panel_text_store[norm(panel, id)];
    },
    [&](const std::string &panel, const std::string &id, const std::string &text) {
      panel_text_store[norm(panel, id)] = text;
      return true;
    }
  );

  panel_text_store[norm("git", "commit_msg")] = "feat: initial commit";
  fx.Enter(runner, &fx.window_a);
  ScriptHost::SetCurrentPanel("git/git");
  assert(runner->CallEntryWithStrArgs("onPanelEvent", {"git", "commit"}));
  ScriptHost::SetCurrentPanel("");
  fx.Leave();

  assert(fx.Pump(&fx.window_a) == 1); // commit result delivered -> clears input and triggers refresh
  assert((panel_text_store[norm("git", "commit_msg")].empty()));
  assert(fx.Pump(&fx.window_a) == 1); // refresh status delivered

  // 8. Test branch switch
  fx.Enter(runner, &fx.window_a);
  assert(runner->CallEntryWithStrArgs("onPanelEvent", {"git", "switch:dev"}));
  fx.Leave();
  assert(fx.Pump(&fx.window_a) == 1); // switch_branch result delivered -> triggers refresh
  assert(fx.Pump(&fx.window_a) == 1); // refresh status delivered

  // 9. Test stashes view and stash pop
  fx.Enter(runner, &fx.window_a);
  assert(runner->CallEntryWithStrArgs("onPanelEvent", {"git", "mode_stashes"}));
  fx.Leave();
  assert(fx.Pump(&fx.window_a) == 1); // stashes result delivered

  // Render stashes view
  fx.Enter(runner, &fx.window_a);
  ScriptHost::SetCurrentPanel("git/git");
  assert(runner->CallEntryWithStrArgs("renderGitPanel", {"git"}));
  assert(ScriptHost::TakePanelRoot(root));
  ScriptHost::SetCurrentPanel("");
  fx.Leave();

  // Pop stash
  fx.Enter(runner, &fx.window_a);
  assert(runner->CallEntryWithStrArgs("onPanelEvent", {"git", "pop_stash:stash@{0}"}));
  fx.Leave();
  assert(fx.Pump(&fx.window_a) == 1); // stash_pop delivered -> triggers refresh and, in the Stashes view, a stash list reload
  assert(fx.Pump(&fx.window_a) == 2); // refresh status and stash list delivered

  // 10. Test fetch, pull, push
  fx.Enter(runner, &fx.window_a);
  assert(runner->CallEntryWithStrArgs("onPanelEvent", {"git", "fetch"}));
  fx.Leave();
  assert(fx.Pump(&fx.window_a) == 1); // fetch delivered -> triggers refresh
  assert(fx.Pump(&fx.window_a) == 1); // refresh status delivered

  fx.Enter(runner, &fx.window_a);
  assert(runner->CallEntryWithStrArgs("onPanelEvent", {"git", "pull"}));
  fx.Leave();
  assert(fx.Pump(&fx.window_a) == 1); // pull delivered -> triggers refresh
  assert(fx.Pump(&fx.window_a) == 1); // refresh status delivered

  fx.Enter(runner, &fx.window_a);
  assert(runner->CallEntryWithStrArgs("onPanelEvent", {"git", "push"}));
  fx.Leave();
  assert(fx.Pump(&fx.window_a) == 1); // push delivered -> triggers refresh
  assert(fx.Pump(&fx.window_a) == 1); // refresh status delivered

  ScriptHost::SetPanelTextAccessors(nullptr, nullptr);
}
REGISTER_TEST(test_git_extension);

void test_lua_git_manifest_permissions()
{
  LuaRunner runner;
  runner.capabilities = CapsOf({"git"});
  assert(runner.Has(Capability::GIT) && !runner.Has(Capability::GITHUB));
}
REGISTER_TEST(test_lua_git_manifest_permissions);

void test_lua_git_host_availability_and_permission()
{
  GitFixture fix;

  static const char *SCRIPT = R"(
    local git = require("redactor.git")
    local editor = require("redactor.editor")

    function askAvailable()
      if git.available() then
        editor.newBuffer("available")
      else
        editor.newBuffer("not available")
      end
    end

    function askPermitted()
      if git.permitted() then
        editor.newBuffer("permitted")
      else
        editor.newBuffer("not permitted")
      end
    end
  )";

  auto unpriv = fix.MakeLuaRunner("unpriv-lua", {}, SCRIPT);
  fix.CallLua(unpriv, "askAvailable", &fix.window_a);
  assert(!fix.buffers.empty() && fix.buffers.back() == "available");
  fix.CallLua(unpriv, "askPermitted", &fix.window_a);
  assert(!fix.buffers.empty() && fix.buffers.back() == "not permitted");

  auto priv = fix.MakeLuaRunner("priv-lua", {"git"}, SCRIPT);
  fix.CallLua(priv, "askPermitted", &fix.window_a);
  assert(!fix.buffers.empty() && fix.buffers.back() == "permitted");
}
REGISTER_TEST(test_lua_git_host_availability_and_permission);

void test_lua_git_open_file_and_editor_open_diff()
{
  GitFixture fix;
  fix.consent.trusted.insert("lua-git");
  static const char *SCRIPT = R"(
    local git = require("redactor.git")
    local editor = require("redactor.editor")

    function openInside() editor.newBuffer(tostring(git.openFile("src/a.cpp"))) end
    function openOutside() editor.newBuffer(tostring(git.openFile("../x"))) end
    function openAbsolute() editor.newBuffer(tostring(git.openFile("/etc/passwd"))) end
    function showDiff() editor.openDiff("My diff", "diff --git a/f b/f\n") end
  )";
  std::vector<std::string> opened;
  auto run = [&](const RefCnt<LuaRunner> &runner, const char *fn) {
    ScriptHost::SetActiveWindow((RedactorWindow *)&fix.window_a, nullptr, nullptr,
      [&](RedactorWindow *, std::string p) { opened.push_back(p); },
      [&](RedactorWindow *, std::string c) { fix.buffers.push_back(c); });
    LuaHostApi::SetActiveRunner(runner);
    assert(runner->CallEntry(fn));
    LuaHostApi::SetActiveRunner({});
    ScriptHost::SetActiveWindow(nullptr, {}, {}, {}, {});
  };

  auto trusted = fix.MakeLuaRunner("lua-git", {"git"}, SCRIPT);
  run(trusted, "openInside");
  assert(opened == std::vector<std::string>{"/fake/repo/src/a.cpp"});
  assert(fix.buffers.back() == "true");
  run(trusted, "openOutside");
  assert(fix.buffers.back() == "false");
  run(trusted, "openAbsolute");
  assert(fix.buffers.back() == "false");
  assert(opened.size() == 1);

  run(trusted, "showDiff");
  assert(fix.diffs.size() == 1 && fix.diffs.back().first == "My diff");
  assert(fix.diffs.back().second == "diff --git a/f b/f\n");

  // A plugin that was never allowed Git opens nothing
  auto stranger = fix.MakeLuaRunner("lua-stranger", {"git"}, SCRIPT);
  run(stranger, "openInside");
  assert(fix.buffers.back() == "false");
  assert(opened.size() == 1);
}
REGISTER_TEST(test_lua_git_open_file_and_editor_open_diff);

void test_lua_git_host_consent_workflow()
{
  GitFixture fix;

  static const char *SCRIPT = R"(
    local git = require("redactor.git")
    local editor = require("redactor.editor")

    function callGetStatus()
      if git.getStatus(201) then
        editor.newBuffer("status queued")
      else
        editor.newBuffer("status refused")
      end
    end

    function onGitResult(kind, reqId, payload)
      editor.newBuffer(kind .. "|" .. tostring(reqId) .. "|" .. payload)
    end
  )";

  auto runner = fix.MakeLuaRunner("git-lua-plugin", {"git"}, SCRIPT);

  // 1. Submit triggers consent prompt
  fix.CallLua(runner, "callGetStatus", &fix.window_a);
  assert(fix.buffers.back() == "status queued");
  assert(fix.asked.size() == 1 && fix.asked[0] == "git-lua-plugin");
  assert(fix.host.GrantOf("git-lua-plugin") == GitHost::Grant::ASKING);

  // 2. Deny consent
  fix.host.Answer("git-lua-plugin", false);
  assert(fix.host.GrantOf("git-lua-plugin") == GitHost::Grant::DENIED);

  int delivered = fix.Pump(&fix.window_a);
  assert(delivered == 1);
  assert(fix.buffers.back().rfind("denied|201|", 0) == 0);

  // 3. Subsequent submit when denied finishes immediately
  fix.CallLua(runner, "callGetStatus", &fix.window_a);
  delivered = fix.Pump(&fix.window_a);
  assert(delivered == 1);
  assert(fix.buffers.back().rfind("denied|201|", 0) == 0);
}
REGISTER_TEST(test_lua_git_host_consent_workflow);

void test_lua_git_host_all_operations_and_parsers()
{
  GitFixture fix;

  static const char *SCRIPT = R"(
    local git = require("redactor.git")
    local editor = require("redactor.editor")

    function runAll()
      assert(git.getStatus(301))
      assert(git.getBranches(302))
      assert(git.getCommits(303, 5, "HEAD"))
      assert(git.getStashes(304))
      assert(git.getDiff(305, "file.txt", false))
      assert(git.stageFile(306, "file.txt"))
      assert(git.unstageFile(307, "file.txt"))
      assert(git.discardFile(308, "file.txt"))
      assert(git.showCommit(309, "abcdef"))
      assert(git.stageAll(310))
      assert(git.commit(311, "test commit"))
      assert(git.switchBranch(312, "dev"))
      assert(git.createBranch(313, "feature"))
      assert(git.stash(314, "wip"))
      assert(git.stashPop(315, "stash@{0}"))
      assert(git.stashDrop(316, "stash@{0}"))
      assert(git.fetch(317, "origin"))
      assert(git.pull(318, "origin", "main"))
      assert(git.push(319, "origin", "main", true))
    end

    function onGitResult(kind, reqId, payload)
      if kind == "status" then
        local s = git.parseStatus(payload)
        assert(s.branch == "main")
        assert(s.ahead == 1)
        assert(s.behind == 2)
        assert(s.upstream == "origin/main")
        assert(#s.files == 2)
        assert(s.files[1].path == "src/main.cpp")
        assert(s.files[1].staged == false)
        assert(s.files[2].path == "README.md")
        assert(s.files[2].staged == true)
        editor.newBuffer("status_parsed")
      elseif kind == "branches" then
        local b = git.parseBranches(payload)
        assert(b.current == "main")
        assert(#b.branches == 2)
        assert(b.branches[1] == "main")
        assert(b.branches[2] == "dev")
        editor.newBuffer("branches_parsed")
      elseif kind == "commits" then
        local c = git.parseCommits(payload)
        assert(#c == 1)
        assert(c[1].hash == "abcdef1234567890")
        assert(c[1].shortHash == "abcdef1")
        assert(c[1].author == "Alice")
        assert(c[1].summary == "Fix bug")
        editor.newBuffer("commits_parsed")
      elseif kind == "stashes" then
        local st = git.parseStashes(payload)
        assert(#st == 1)
        assert(st[1].index == "stash@{0}")
        assert(st[1].message == "WIP changes")
        editor.newBuffer("stashes_parsed")
      elseif kind == "diff" then
        if reqId == 309 then
          assert(payload == "commit abcdef")
          editor.newBuffer("show_commit|ok")
        else
          editor.newBuffer("diff|ok")
        end
      else
        editor.newBuffer(kind .. "|ok")
      end
    end
  )";

  fix.host.discard_file = [](std::string_view, std::string_view) { return true; };
  fix.host.get_commit_diff = [](std::string_view, std::string_view h) { return "commit " + std::string(h); };

  auto runner = fix.MakeLuaRunner("git-all-lua", {"git"}, SCRIPT);

  fix.CallLua(runner, "runAll", &fix.window_a);
  assert(fix.asked.size() == 1 && fix.asked[0] == "git-all-lua");

  fix.host.Answer("git-all-lua", true);
  int delivered = fix.Pump(&fix.window_a);
  assert(delivered == 19);

  // Verify parser callbacks and operation results were logged
  bool has_status = false, has_branches = false, has_commits = false, has_stashes = false;
  bool has_stage = false, has_unstage = false, has_discard = false, has_show_commit = false;
  bool has_stage_all = false, has_commit = false, has_switch = false, has_create = false;
  bool has_stash = false, has_stash_pop = false, has_stash_drop = false;
  bool has_fetch = false, has_pull = false, has_push = false, has_diff = false;

  for (const auto &b : fix.buffers) {
    if (b == "status_parsed") has_status = true;
    if (b == "branches_parsed") has_branches = true;
    if (b == "commits_parsed") has_commits = true;
    if (b == "stashes_parsed") has_stashes = true;
    if (b == "stage|ok") has_stage = true;
    if (b == "unstage|ok") has_unstage = true;
    if (b == "discard|ok") has_discard = true;
    if (b == "show_commit|ok") has_show_commit = true;
    if (b == "stage_all|ok") has_stage_all = true;
    if (b == "commit|ok") has_commit = true;
    if (b == "switch_branch|ok") has_switch = true;
    if (b == "create_branch|ok") has_create = true;
    if (b == "stash|ok") has_stash = true;
    if (b == "stash_pop|ok") has_stash_pop = true;
    if (b == "stash_drop|ok") has_stash_drop = true;
    if (b == "fetch|ok") has_fetch = true;
    if (b == "pull|ok") has_pull = true;
    if (b == "push|ok") has_push = true;
    if (b == "diff|ok") has_diff = true;
  }

  assert(has_status && has_branches && has_commits && has_stashes);
  assert(has_stage && has_unstage && has_discard && has_show_commit);
  assert(has_stage_all && has_commit && has_switch && has_create);
  assert(has_stash && has_stash_pop && has_stash_drop);
  assert(has_fetch && has_pull && has_push && has_diff);
}
REGISTER_TEST(test_lua_git_host_all_operations_and_parsers);

void test_lua_git_host_reload()
{
  GitFixture fix;
  static const char *SCRIPT = R"(
    local git = require("redactor.git")
    local editor = require("redactor.editor")

    function callGetStatus()
      git.getStatus(401)
    end

    function onGitResult(kind, reqId, payload)
      editor.newBuffer("received")
    end
  )";

  auto runner = fix.MakeLuaRunner("lua-reload-test", {"git"}, SCRIPT);
  fix.CallLua(runner, "callGetStatus", &fix.window_a);
  fix.host.Answer("lua-reload-test", true);

  // Reload before pump: pending result should be dropped due to generation mismatch
  fix.host.Reload("lua-reload-test");
  int delivered = fix.Pump(&fix.window_a);
  assert(delivered == 0);
}
REGISTER_TEST(test_lua_git_host_reload);

void test_git_host_file_history_and_commit_file_diff()
{
  GitFixture fix;
  fix.consent.trusted.insert("git-plugin");
  auto runner = fix.MakeRunner("git-plugin", {"git"}, R"(
import (
  "editor.um"
  "git.um"
)
fn history*(path: str) { git::getFileHistory(201, path, 5) }
fn showFile*(hash: str, path: str) { git::showCommitFile(202, hash, path) }
fn onGitResult*(kind: str, reqId: int, payload: str) { editor::newBuffer(sprintf("%s|%d|%s", kind, reqId, payload)) }
)");

  fix.Enter(runner, &fix.window_a);
  assert(runner->CallEntryWithStrArgs("history", {"src/a.cpp"}));
  assert(runner->CallEntryWithStrArgs("history", {"../outside"}));
  assert(runner->CallEntryWithStrArgs("showFile", {"abc123", "src/a.cpp"}));
  assert(runner->CallEntryWithStrArgs("showFile", {"abc123", "/etc/passwd"}));
  fix.Leave();
  assert(fix.Pump(&fix.window_a) == 4);

  // Paths outside the repository never reach GitService
  assert(fix.history_calls == std::vector<std::string>{"src/a.cpp|5"});
  assert(fix.file_diff_calls == std::vector<std::string>{"abc123|src/a.cpp"});
  assert(fix.buffers[fix.buffers.size() - 4] == "file_history|201|abcdef1234567890\tabcdef1\tAlice\t2026-10-14\tFix bug\n");
  assert(fix.buffers[fix.buffers.size() - 3].rfind("error|201|", 0) == 0);
  assert(fix.buffers[fix.buffers.size() - 2] == "diff|202|commit abc123 src/a.cpp\n+new line");
  assert(fix.buffers.back().rfind("error|202|", 0) == 0);
}
REGISTER_TEST(test_git_host_file_history_and_commit_file_diff);

void test_git_host_active_file_and_open_conflict()
{
  GitFixture fix;
  fix.consent.trusted.insert("git-plugin");
  std::vector<void *> active_windows;
  std::vector<std::string> conflicts;
  fix.host.active_file = [&](void *w) { active_windows.push_back(w); return std::string("src/main.cpp"); };
  fix.host.open_conflict = [&](void *, const std::string &abs) { conflicts.push_back(abs); };
  const char *script = R"(
import (
  "editor.um"
  "git.um"
)
fn active*() { editor::newBuffer("active|" + git::activeFile()) }
fn conflict*(path: str) {
  if git::openConflict(path) {
    editor::newBuffer(path + "|true")
  } else {
    editor::newBuffer(path + "|false")
  }
}
)";
  auto runner = fix.MakeRunner("git-plugin", {"git"}, script);
  fix.Enter(runner, &fix.window_a);
  assert(runner->CallEntry("active"));
  assert(runner->CallEntryWithStrArgs("conflict", {"src/a.cpp"}));
  assert(runner->CallEntryWithStrArgs("conflict", {"../x"}));
  fix.Leave();
  assert(fix.buffers.size() == 3);
  assert(fix.buffers[0] == "active|src/main.cpp");
  assert(fix.buffers[1] == "src/a.cpp|true");
  assert(fix.buffers[2] == "../x|false");
  assert(active_windows.size() == 1 && active_windows[0] == (void *)&fix.window_a);
  assert(conflicts == std::vector<std::string>{"/fake/repo/src/a.cpp"});

  // A plugin the user never allowed sees no active file and opens nothing
  auto stranger = fix.MakeRunner("stranger", {"git"}, script);
  fix.Enter(stranger, &fix.window_a);
  assert(stranger->CallEntry("active"));
  assert(stranger->CallEntryWithStrArgs("conflict", {"src/a.cpp"}));
  fix.Leave();
  assert(fix.buffers[3] == "active|");
  assert(fix.buffers[4] == "src/a.cpp|false");
  assert(conflicts.size() == 1);
}
REGISTER_TEST(test_git_host_active_file_and_open_conflict);

void test_git_host_changed_notification()
{
  GitFixture fix;
  auto runner = fix.MakeRunner("git-plugin", {"git"}, R"(
import (
  "editor.um"
  "git.um"
)
fn ask*() { git::getStatus(1) }
fn onGitChanged*() { editor::newBuffer("changed") }
)");
  assert(runner->HasEntry("onGitChanged"));
  auto silent = fix.MakeRunner("silent", {"git"}, "fn onGitResult*(kind: str, reqId: int, payload: str) {}\n");
  assert(!silent->HasEntry("onGitChanged"));

  // The plugin asks for Git, so the user is asked and nothing is delivered yet
  fix.Call(runner, "ask", &fix.window_a);
  assert(fix.asked == std::vector<std::string>{"git-plugin"});
  int calls = 0;
  auto deliver = [&](const RefCnt<UmkaRunner> &r) {
    calls++;
    fix.Enter(r, &fix.window_a);
    assert(r->CallEntry("onGitChanged"));
    fix.Leave();
  };
  fix.host.NotifyChanged(&fix.window_a);
  fix.host.PumpChanged(&fix.window_a, deliver);
  assert(calls == 0);

  // Granted: one change, one call; other windows' changes are not this window's
  fix.host.Answer("git-plugin", true);
  fix.host.NotifyChanged(&fix.window_a);
  fix.host.PumpChanged(&fix.window_a, deliver);
  assert(calls == 1);
  fix.host.PumpChanged(&fix.window_a, deliver);
  assert(calls == 1);
  fix.host.NotifyChanged(&fix.window_b);
  fix.host.PumpChanged(&fix.window_a, deliver);
  assert(calls == 1);
  fix.host.PumpChanged(&fix.window_b, deliver);
  assert(calls == 2);
  assert(fix.buffers.size() == 2 && fix.buffers.back() == "changed");
}
REGISTER_TEST(test_git_host_changed_notification);

void test_lua_git_file_history_active_file_and_conflict()
{
  GitFixture fix;
  fix.consent.trusted.insert("lua-git");
  std::vector<std::string> conflicts;
  fix.host.active_file = [](void *) { return std::string("src/main.cpp"); };
  fix.host.open_conflict = [&](void *, const std::string &abs) { conflicts.push_back(abs); };
  static const char *SCRIPT = R"(
    local git = require("redactor.git")
    local editor = require("redactor.editor")

    function active() editor.newBuffer("active|" .. git.activeFile()) end
    function history() git.getFileHistory(301, "src/a.cpp", 5) end
    function showFile() git.showCommitFile(302, "abc123", "src/a.cpp") end
    function conflict() editor.newBuffer(tostring(git.openConflict("src/a.cpp"))) end
    function onGitResult(kind, reqId, payload) editor.newBuffer(kind .. "|" .. reqId .. "|" .. payload) end
    function onGitChanged() editor.newBuffer("changed") end
  )";

  auto trusted = fix.MakeLuaRunner("lua-git", {"git"}, SCRIPT);
  assert(trusted->HasEntry("onGitChanged"));
  fix.CallLua(trusted, "active", &fix.window_a);
  assert(fix.buffers.back() == "active|src/main.cpp");
  fix.CallLua(trusted, "conflict", &fix.window_a);
  assert(fix.buffers.back() == "true");
  assert(conflicts == std::vector<std::string>{"/fake/repo/src/a.cpp"});

  fix.CallLua(trusted, "history", &fix.window_a);
  fix.CallLua(trusted, "showFile", &fix.window_a);
  assert(fix.Pump(&fix.window_a) == 2);
  assert(fix.history_calls == std::vector<std::string>{"src/a.cpp|5"});
  assert(fix.file_diff_calls == std::vector<std::string>{"abc123|src/a.cpp"});
  assert(fix.buffers[fix.buffers.size() - 2].rfind("file_history|301|abcdef1234567890", 0) == 0);
  assert(fix.buffers.back().rfind("diff|302|commit abc123 src/a.cpp", 0) == 0);

  // A changed notification reaches the Lua plugin, which asked for Git
  int lua_calls = 0;
  fix.host.NotifyChanged(&fix.window_a);
  fix.host.PumpChanged(&fix.window_a, {}, [&](const RefCnt<LuaRunner> &r) {
    lua_calls++;
    fix.EnterLua(r, &fix.window_a);
    assert(r->CallEntry("onGitChanged"));
    fix.LeaveLua();
  });
  assert(lua_calls == 1);
  assert(fix.buffers.back() == "changed");

  // A plugin that was never allowed sees no active file and opens nothing
  auto stranger = fix.MakeLuaRunner("lua-stranger", {"git"}, SCRIPT);
  fix.CallLua(stranger, "active", &fix.window_a);
  assert(fix.buffers.back() == "active|");
  fix.CallLua(stranger, "conflict", &fix.window_a);
  assert(fix.buffers.back() == "false");
  assert(conflicts.size() == 1);
}
REGISTER_TEST(test_lua_git_file_history_active_file_and_conflict);

// Decision 6 (strict script arguments): the same bad git calls are refused the same way in
// Lua (at call time) and Umka (missing and wrong-typed at compile time, max_count at call time).
void test_script_git_arguments_are_strict()
{
  GitFixture fix;
  fix.host.trusted_plugins.insert("strict-lua");
  fix.host.trusted_plugins.insert("strict-umka");

  static const char *LUA = R"(
    local git = require("redactor.git")
    function missingPath() git.getDiff(1) end
    function wrongTypePath() git.getDiff(1, 42, false) end
    function wrongTypeReqId() git.getStatus("7") end
    function missingMaxCount() git.getCommits(1) end
    function wrongTypeMaxCount() git.getCommits(1, "5", "HEAD") end
    function zeroMaxCount() git.getCommits(1, 0, "HEAD") end
    function negativeMaxCount() git.getCommits(1, -3, "HEAD") end
    function zeroHistory() git.getFileHistory(1, "a.cpp", 0) end
    function good() git.getCommits(1, 5, "HEAD") end
    function onGitResult() end
  )";
  auto lua = fix.MakeLuaRunner("strict-lua", {"git"}, LUA);
  for (const char *fn : {"missingPath", "wrongTypePath", "wrongTypeReqId", "missingMaxCount", "wrongTypeMaxCount"}) {
    fix.EnterLua(lua, &fix.window_a);
    assert(!lua->CallEntry(fn));
    fix.LeaveLua();
    assert(lua->last_error.find("must be") != std::string::npos);
  }
  for (const char *fn : {"zeroMaxCount", "negativeMaxCount", "zeroHistory"}) {
    fix.EnterLua(lua, &fix.window_a);
    assert(!lua->CallEntry(fn));
    fix.LeaveLua();
    assert(lua->last_error.find("max_count must be positive") != std::string::npos);
  }

  // Umka: the signatures reject a missing or wrong-typed argument when the script compiles.
  const char *umka_bad[] = {
    "fn run*() { git::getDiff(1) }",
    "fn run*() { git::getDiff(1, 42, false) }",
    "fn run*() { git::getStatus(\"7\") }",
    "fn run*() { git::getCommits(1) }",
    "fn run*() { git::getCommits(1, \"5\", \"HEAD\") }",
  };
  for (const char *body : umka_bad) {
    std::string script = std::string("import \"git.um\"\n") + body + "\n";
    RefCnt<UmkaRunner> runner = RefCnt<UmkaRunner>::Make();
    runner->plugin_name = "strict-umka";
    runner->capabilities = CapsOf({"git"});
    assert(runner->Init("main.um", script));
    assert(UmkaHostApi::RegisterAllHostModules(*runner));
    assert(!runner->Compile());
  }

  static const char *UMKA = R"(
import "git.um"
fn zeroMaxCount*() { git::getCommits(1, 0, "HEAD") }
fn negativeMaxCount*() { git::getCommits(1, -3, "HEAD") }
fn zeroHistory*() { git::getFileHistory(1, "a.cpp", 0) }
fn good*() { git::getCommits(1, 5, "HEAD") }
fn onGitResult*(kind: str, reqId: int, payload: str) {}
)";
  // A runtime error ends the Umka program (its fiber dies), so each case gets a fresh runner.
  for (const char *fn : {"zeroMaxCount", "negativeMaxCount", "zeroHistory"}) {
    auto failing = fix.MakeRunner("strict-umka", {"git"}, UMKA);
    fix.Enter(failing, &fix.window_a);
    assert(!failing->CallEntry(fn));
    fix.Leave();
    assert(failing->last_error.find("max_count must be positive") != std::string::npos);
  }
  auto umka = fix.MakeRunner("strict-umka", {"git"}, UMKA);

  // Nothing was queued by any refused call, and a valid one still goes through in both.
  assert(fix.Pump(&fix.window_a) == 0);
  fix.CallLua(lua, "good", &fix.window_a);
  fix.Call(umka, "good", &fix.window_a);
  assert(fix.Pump(&fix.window_a) == 2);
}
REGISTER_TEST(test_script_git_arguments_are_strict);
