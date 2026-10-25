# GitHub Issues Panel Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** A read-only sidebar panel, shipped as the `extensions/github-issues` plugin, that lists the open issues of the project's GitHub repository. A row opens a buffer with the issue's details.

**Architecture:** Extend the existing GitHub host (`GithubHost`, which serves `extensions/pr-stack`) with an `ISSUES` request kind. The worker runs `gh issue list` through an injectable reader, so consent, the worker thread, reload handling and the `onGithubResult` path are reused unchanged. The plugin's panel is refreshed when an answer arrives.

**Tech Stack:** C++17 (cJSON for parsing, the existing `IProcessRunner` for `gh`), Umka scripts for the plugin, the project's `unit_tests` binary (`tests/test_*.cpp`, `REGISTER_TEST`).

**Spec:** `docs/superpowers/specs/2026-10-14-github-issues-panel-design.md`

## Global Constraints

- Read-only. No `gh` call may create, edit, comment, close or label anything.
- The `gh` call is exactly `gh issue list -R <repo> --state open --limit 200 --json number,title,author,labels,url,updatedAt`.
- The permission is `"github"`. One consent grant per plugin covers both pull requests and issues.
- The consent text reads "read your pull requests and issues".
- The list holds at most 200 rows. A list of exactly 200 rows shows "Showing the first 200 open issues."
- The issues payload is one line per issue after the `repo <name>` line, with six tab-separated fields: `number`, `title`, `author`, `labels` (comma-joined), `url`, `updated` (`YYYY-MM-DD`, UTC). Tabs and newlines in a title or label become spaces. Commas in a label become semicolons.
- No issue body is requested. No browser is opened.

## Deviations From the Spec

These were decided while planning; they are small and all in service of the spec's goals.

1. **Issue read lives in `PrService.{hpp,cpp}`, not a new `IssueService` file.** `pr_str`, `pr_classify` and `pr_run_logged` are `static` in `PrService.cpp`. Keeping the issue code beside them reuses them instead of copying them.
2. **The payload's last field is the date `YYYY-MM-DD`, not `updated_at_s`.** Umka has no clock, so "relative age" can't be computed in the plugin. The host formats the date (UTC) and the panel shows it. `IssueInfo` still keeps `updated_at_s` in Unix seconds.

## File Structure

- Modify `src/Redactor/PrService.hpp` and `src/Redactor/PrService.cpp`: `IssueInfo`, issue parsing, date helpers, `ListIssues`, `IssueReadWithGh`.
- Modify `src/Ext/GithubHost.hpp` and `src/Ext/GithubHost.cpp`: `ISSUES` kind, injectable issue reader, `GithubIssuesText`, worker branch, consent text.
- Modify `src/Ext/UmkaHostApi.cpp`: `listIssues` binding and the `github.um` declaration.
- Modify `src/Ext/Extension.hpp` and `src/Ext/Extension.cpp`: `MarkPanelsStale`, called from `PumpGithub`.
- Create `extensions/github-issues/plugin.toml`, `main.um`, `README.md`.
- Modify `docs/plugins/umka-api.md`: document `listIssues`.
- Modify `tests/test_pr_service.cpp`, `tests/test_github_host.cpp`: new tests.

Source lists: `src/Redactor/PrService.cpp` and `src/Ext/GithubHost.cpp` are already included by their `_amalgam.cpp` files and the build picks them up; no CMake change is needed. Confirm with `grep -n "PrService.cpp\|GithubHost.cpp" src/*/_amalgam.cpp` before you start.

## Build and Test Commands

- Build: `cmake --build build --target unit_tests -j8`
- Run all unit tests: `./build/unit_tests`
- Verify the build dir first with `ls build/unit_tests`. If it's missing, configure with the project's usual command before building.

---

### Task 1: Read and parse issues (PrService)

**Files:**
- Modify: `src/Redactor/PrService.hpp` (add after `ListPrs` declaration, around line 137)
- Modify: `src/Redactor/PrService.cpp` (add after `ListPrs`, around line 479)
- Test: `tests/test_pr_service.cpp` (append)

**Interfaces:**
- Consumes: `PrRepo`, `PrError`, `IProcessRunner`, `ProcessSpec`, `ProcessResult`, `PrConfig` (existing); `pr_str`, `pr_classify`, `pr_run_logged` (static in `PrService.cpp`, same file).
- Produces (used by Tasks 2 and 3):
  - `struct IssueInfo { int number; std::string title; std::string author; std::vector<std::string> labels; std::string url; U64 updated_at_s; }`
  - `auto ParseIssues(std::string_view json, std::vector<IssueInfo> &out) -> PrError`
  - `auto ListIssues(IProcessRunner &runner, const PrConfig &cfg, const std::string &cwd, const PrRepo &repo, std::vector<IssueInfo> &out) -> PrError`
  - `auto IssueReadWithGh(const PrConfig &cfg, const std::string &cwd, PrRepo &repo, std::vector<IssueInfo> &out) -> PrError`
  - `auto ParseUtcSeconds(std::string_view iso, U64 &out) -> bool`
  - `auto FormatUtcDate(U64 epoch_s) -> std::string`

- [ ] **Step 1: Write the failing tests**

Append to `tests/test_pr_service.cpp`:

```cpp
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
  assert(FormatUtcDate(issues[0].updated_at_s) == "2026-10-14");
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
  assert(ParseIssues(R"([{"number":1,"title":"t","updatedAt":"yesterday"}])", issues).kind == PrError::BAD_OUTPUT);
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
  const std::vector<std::string> want = {"gh", "issue", "list", "-R", "o/r", "--state", "open", "--limit", "200",
    "--json", "number,title,author,labels,url,updatedAt"};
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

void test_utc_dates_round_trip()
{
  U64 t = 0;
  assert(ParseUtcSeconds("1970-01-02T00:00:00Z", t) && t == 86400);
  assert(FormatUtcDate(t) == "1970-01-02");
  assert(ParseUtcSeconds("2000-02-29T23:59:59Z", t));
  assert(FormatUtcDate(t) == "2000-02-29");
  assert(!ParseUtcSeconds("2000-02-29 23:59:59", t));
}
REGISTER_TEST(test_utc_dates_round_trip);
```

- [ ] **Step 2: Run the tests to verify they fail**

Run: `cmake --build build --target unit_tests -j8`
Expected: compile errors: `ParseIssues`, `ListIssues`, `IssueInfo`, `FormatUtcDate`, `ParseUtcSeconds` not declared.

- [ ] **Step 3: Add the declarations**

In `src/Redactor/PrService.hpp`, after the `ListPrs` declaration (line 136-137), add:

```cpp
// ---------------------------------------------------------------- issues
// An open issue as `gh issue list` describes it. The body is not read.
struct IssueInfo
{
  int number = 0;
  std::string title;
  std::string author; // login; empty for a deleted account
  std::vector<std::string> labels;
  std::string url;
  U64 updated_at_s = 0; // Unix seconds, UTC
};

auto ParseIssues(std::string_view json, std::vector<IssueInfo> &out) -> PrError;
auto ListIssues(IProcessRunner &runner, const PrConfig &cfg, const std::string &cwd,
                const PrRepo &repo, std::vector<IssueInfo> &out) -> PrError;
auto IssueReadWithGh(const PrConfig &cfg, const std::string &cwd, PrRepo &repo, std::vector<IssueInfo> &out) -> PrError;
// "2026-10-14T12:34:56Z" to Unix seconds. False for any other shape.
auto ParseUtcSeconds(std::string_view iso, U64 &out) -> bool;
// Unix seconds to "2026-10-14", in UTC.
auto FormatUtcDate(U64 epoch_s) -> std::string;
```

- [ ] **Step 4: Implement**

In `src/Redactor/PrService.cpp`, after `ListPrs` (line 479), add:

```cpp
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
```

Check that `PrService.cpp` includes `<cstdio>` (for `std::sscanf`/`snprintf`) and `<cstring>` if needed; add `#include <cstdio>` at the top if missing.

- [ ] **Step 5: Run the tests to verify they pass**

Run: `cmake --build build --target unit_tests -j8 && ./build/unit_tests`
Expected: the four new tests pass, and no existing test fails.

- [ ] **Step 6: Commit**

Commit to the `github-issues-panel` branch with GitButler, staging only these files: `src/Redactor/PrService.hpp`, `src/Redactor/PrService.cpp`, `tests/test_pr_service.cpp`. Use `but diff` to get their IDs, then `but commit github-issues-panel -m "Read open GitHub issues with gh issue list"` with those IDs. Do not include other agents' uncommitted files.

---

### Task 2: Issues request in the GitHub host

**Files:**
- Modify: `src/Ext/GithubHost.hpp`
- Modify: `src/Ext/GithubHost.cpp`
- Modify: consent text, found with `grep -rn "wants to read your pull requests" src/` (in `src/Redactor/GithubWiring.cpp` or the ask_consent callback)
- Test: `tests/test_github_host.cpp`

**Interfaces:**
- Consumes (from Task 1): `IssueInfo`, `IssueReadWithGh`, `FormatUtcDate`, `PrRepo`, `PrError`.
- Produces (used by Task 3 and Task 4):
  - `GithubRequest::Kind` gains `ISSUES`.
  - `GithubHost::IssueReader` = `std::function<PrError(const PrConfig &, const std::string &cwd, PrRepo &, std::vector<IssueInfo> &)>`
  - `GithubHost::read_issues` (member, defaults to `IssueReadWithGh`)
  - `auto GithubIssuesText(const PrRepo &repo, const std::vector<IssueInfo> &issues) -> std::string` (free function, next to `GithubPullsText`)
  - Answer kind `"issues"`; payload format per Global Constraints.

- [ ] **Step 1: Write the failing tests**

In `tests/test_github_host.cpp`, first add the issue reader to `GhFixture`'s constructor, right after the existing `host.read = ...` lambda:

```cpp
    host.read_issues = [this](const PrConfig &, const std::string &, PrRepo &repo, std::vector<IssueInfo> &issues) {
      repo = {"o/r", "main"};
      IssueInfo bug;
      bug.number = 12; bug.title = "Crash\ton save"; bug.author = "ann";
      bug.labels = {"bug", "ui,core"}; bug.url = "https://github.com/o/r/issues/12";
      bug.updated_at_s = 86400;
      issues = {bug};
      return PrError{};
    };
```

Then append to the file:

```cpp
void test_github_issues_text_is_one_row_per_issue()
{
  PrRepo repo{"o/r", "main"};
  IssueInfo odd;
  odd.number = 3; odd.title = "a\tb\nc"; odd.author = ""; odd.labels = {"x\ny"};
  odd.url = "u3"; odd.updated_at_s = 86400;
  std::string text = GithubIssuesText(repo, {odd});
  assert(text == "repo o/r\n3\ta b c\t\tx y\tu3\t1970-01-02\n");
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
  assert(fx.buffers[0] == "issues|5|repo o/r\n12\tCrash a save\tann\tbug,ui;core\thttps://github.com/o/r/issues/12\t1970-01-02\n");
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

  fx.host.read_issues = [](const PrConfig &, const std::string &, PrRepo &, std::vector<IssueInfo> &) {
    return PrError{PrError::NOT_AUTHENTICATED, "gh is not logged in; run `gh auth login`"};
  };
  fx.Enter(runner, &fx.window_a);
  fx.host.Submit(runner, &fx.window_a, request);
  fx.Leave();
  assert(fx.Pump(&fx.window_a) == 1);
  assert(fx.buffers.size() == 2 && fx.buffers[1].rfind("error|6|", 0) == 0);
}
REGISTER_TEST(test_github_issues_denied_and_failed);
```

The fixture title is `"Crash\ton save"`, so the payload shows `Crash a save` (tab replaced by one space). The second `fx.Pump` in the denied test delivers only the new answer, since the first was consumed by the earlier Pump.

- [ ] **Step 2: Run the tests to verify they fail**

Run: `cmake --build build --target unit_tests -j8`
Expected: compile errors for `ISSUES`, `read_issues`, `GithubIssuesText`.

- [ ] **Step 3: Implement the header**

In `src/Ext/GithubHost.hpp`:

Change the `Kind` enum:

```cpp
  enum Kind { LIST, PLAN, ISSUES };
```

Add to `struct GithubHost`, after the `read` member:

```cpp
  using IssueReader = std::function<PrError(const PrConfig &, const std::string &cwd, PrRepo &, std::vector<IssueInfo> &)>;
  IssueReader read_issues; // the real gh read unless a test sets its own
```

Update the comment above `GithubRequest` so it says kind "issues" is answered with the issues payload, and add a declaration after `GithubPullsText`:

```cpp
// What the script gets as the payload of an "issues" answer: the repo line,
// then one tab-separated line per issue (see docs/plugins/umka-api.md).
auto GithubIssuesText(const PrRepo &repo, const std::vector<IssueInfo> &issues) -> std::string;
```

- [ ] **Step 4: Implement the host**

In `src/Ext/GithubHost.cpp`, in the constructor, after the `read = ...` assignment:

```cpp
  read_issues = [](const PrConfig &cfg, const std::string &cwd, PrRepo &repo, std::vector<IssueInfo> &out) {
    return IssueReadWithGh(cfg, cwd, repo, out);
  };
```

After `GithubPullsText`, add:

```cpp
auto GithubIssuesText(const PrRepo &repo, const std::vector<IssueInfo> &issues) -> std::string
{
  // A tab or newline in a title would split the row, so it becomes a space;
  // a comma in a label would split the label list, so it becomes a semicolon.
  auto one_line = [](std::string s, char bad, char with) {
    for (char &c : s) {
      if (c == '\t' || c == '\n' || c == '\r' || c == bad) c = with;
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
            FormatUtcDate(issue.updated_at_s) + "\n";
  }
  return text;
}
```

Note: `one_line(issue.title, '\0', ' ')` replaces tabs, newlines and carriage returns with spaces; the `'\0'` argument is a placeholder that never matches. Label `one_line(label, ',', ';')` also converts commas. Make sure `issue.url` also has no tab/newline; GitHub URLs never do, so it stays unchanged.

In `Start`, replace the `work` lambda's opening so the issues branch runs first. The existing lambda body for PR kinds stays as it was:

```cpp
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
```

The rest of the existing lambda (from `if (request.kind == GithubRequest::LIST)` on) stays the same, but the lines that set `out.req_id` and `GithubResult &out = job->result;` must not be duplicated. The original opened with `PrRepo repo; std::vector<PrInfo> prs; PrError err = reader(...); GithubResult &out = job->result; out.req_id = ...; if (err) ...`. Keep exactly one `out` and one `req_id` assignment as shown above.

- [ ] **Step 5: Update the consent text**

Find the string: `grep -rn "wants to read your pull requests" src/`. Change it to "wants to read your pull requests and issues". Also update the comment in `GithubHost.hpp` line 14 ("read the open pull requests") and line 54 to mention issues.

- [ ] **Step 6: Run the tests to verify they pass**

Run: `cmake --build build --target unit_tests -j8 && ./build/unit_tests`
Expected: the three new tests pass. The existing `test_pr_stack_extension_in_both_modes` and the other GitHub host tests still pass.

- [ ] **Step 7: Commit**

Commit `src/Ext/GithubHost.hpp`, `src/Ext/GithubHost.cpp`, the consent-text file, and `tests/test_github_host.cpp` with GitButler, by explicit IDs, to `github-issues-panel`: `"GitHub host: answer an issues request with the open issues"`.

---

### Task 3: listIssues in github.um

**Files:**
- Modify: `src/Ext/UmkaHostApi.cpp` (near `Umka_GithubListPulls`, around line 255; `GithubModuleSource` around line 282; `RegisterGithubModule` around line 290)
- Modify: `docs/plugins/umka-api.md` (the `github.um` section, where `listPulls` is documented)
- Test: `tests/test_github_host.cpp`

**Interfaces:**
- Consumes (from Task 2): `GithubRequest::ISSUES`, `GithubHost::Submit`, answer kind `"issues"`.
- Produces (used by Task 5): `github::listIssues(reqId: int): bool` in Umka.

- [ ] **Step 1: Write the failing test**

In `tests/test_github_host.cpp`, add to `GH_SCRIPT` (after `startPlan`):

```
fn startIssues*() {
  if github::listIssues(9) {
    editor::newBuffer("issues accepted")
  } else {
    editor::newBuffer("issues refused")
  }
}
```

Then append:

```cpp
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
```

Note: the `fx.buffers` order matters. The `startIssues` call writes "issues accepted" immediately, then the answer is delivered after `Pump`, so `buffers[0]` is the immediate line and `buffers[1]` is the answer line. This matches the expected asserts.

- [ ] **Step 2: Run the tests to verify they fail**

Run: `cmake --build build --target unit_tests -j8 && ./build/unit_tests`
Expected: the script compile fails with `listIssues` undefined, or the test fails.

- [ ] **Step 3: Implement the binding**

In `src/Ext/UmkaHostApi.cpp`, after `Umka_GithubListPulls`, add:

```cpp
void Umka_GithubListIssues(UmkaStackSlot *params, UmkaStackSlot *result)
{
  GithubRequest request;
  request.kind = GithubRequest::ISSUES;
  request.req_id = (int)umkaGetParam(params, 0)->intVal;
  RefCnt<UmkaRunner> runner = g_active_runner.Lock();
  bool ok = g_github && runner && g_github->Submit(runner, g_active_window, std::move(request));
  umkaGetResult(params, result)->intVal = ok ? 1 : 0;
}
```

In `GithubModuleSource()`, add the line `"fn listIssues*(reqId: int): bool\n"` after the `listPulls` line.

In `RegisterGithubModule`, add `ok = runner.AddFunc("listIssues", &Umka_GithubListIssues) && ok;` after the `listPulls` line.

Update the comment above `g_github` ("these four functions") to "these functions".

- [ ] **Step 4: Document it**

In `docs/plugins/umka-api.md`, in the `github.um` section, add an entry after `listPulls`:

```
listIssues(reqId: int): bool
  Asks for the open issues of the project's repository. Returns false when the
  plugin doesn't have the "github" permission. The answer comes to
  onGithubResult with kind "issues": the first line is "repo <name>", then one
  tab-separated line per issue: number, title, author, labels (comma-joined),
  url, and the date last updated (YYYY-MM-DD, UTC). The user is asked once per
  session, the same as for listPulls.
```

- [ ] **Step 5: Run the tests to verify they pass**

Run: `cmake --build build --target unit_tests -j8 && ./build/unit_tests`
Expected: the two new tests pass. `test_github_module_has_no_exec_surface` still passes.

- [ ] **Step 6: Commit**

Commit `src/Ext/UmkaHostApi.cpp`, `docs/plugins/umka-api.md`, `tests/test_github_host.cpp` with GitButler by explicit IDs: `"github.um: listIssues"`.

---

### Task 4: Re-render panels when a GitHub answer arrives

**Files:**
- Modify: `src/Ext/Extension.hpp` (in `struct ExtHost`, near `PumpGithub` declaration)
- Modify: `src/Ext/Extension.cpp` (`ExtHost::PumpGithub`, around line 430)
- Test: `tests/test_github_host.cpp`

**Interfaces:**
- Consumes: `ExtHost::PanelState` (existing, nested in `ExtHost`), `ExtHost::panels`.
- Produces: `static void ExtHost::MarkPanelsStale(std::map<std::string, ExtHost::PanelState> &panels, const std::string &plugin)`.

- [ ] **Step 1: Write the failing test**

Append to `tests/test_github_host.cpp`:

```cpp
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
```

- [ ] **Step 2: Run the test to verify it fails**

Run: `cmake --build build --target unit_tests -j8`
Expected: `MarkPanelsStale` not a member of `ExtHost`.

- [ ] **Step 3: Implement**

In `src/Ext/Extension.hpp`, after the `PanelState` struct and the `panels` member, add:

```cpp
  // A GitHub answer for `plugin` arrived: its panels show data that has just
  // changed, so they are rendered again on their next frame.
  static void MarkPanelsStale(std::map<std::string, PanelState> &panels, const std::string &plugin);
```

In `src/Ext/Extension.cpp`, add before `ExtHost::PumpGithub`:

```cpp
void ExtHost::MarkPanelsStale(std::map<std::string, PanelState> &panels, const std::string &plugin)
{
  for (auto &[key, state] : panels) {
    if (state.plugin == plugin) state.needs_render = true;
  }
}
```

In `ExtHost::PumpGithub`, inside the lambda, after the `if (!runner->CallEntryWithArgs("onGithubResult", ...)) { ... }` block and before `UmkaHostApi::SetActiveRunner({});`, add:

```cpp
    MarkPanelsStale(panels, runner->plugin_name);
```

- [ ] **Step 4: Run the tests to verify they pass**

Run: `cmake --build build --target unit_tests -j8 && ./build/unit_tests`
Expected: the new test passes; no other test fails.

- [ ] **Step 5: Commit**

Commit `src/Ext/Extension.hpp`, `src/Ext/Extension.cpp`, `tests/test_github_host.cpp` with GitButler by explicit IDs: `"Panels redraw when a GitHub answer arrives"`.

---

### Task 5: The github-issues extension

**Files:**
- Create: `extensions/github-issues/plugin.toml`
- Create: `extensions/github-issues/main.um`
- Create: `extensions/github-issues/README.md`
- Test: `tests/test_github_host.cpp`

**Interfaces:**
- Consumes (Task 3): `github::listIssues(reqId: int): bool`, `github::permitted()`, `github::available()`; the `"issues"` / `"error"` / `"denied"` answer kinds (Task 2); `panel::setRoot`, `ui::newButton`, `ui::newText`, `ui::newColumn`, `ui::addChild`; `editor::newBuffer`.
- Produces: the plugin's panel `issues` (render function `renderIssues`), command `githubIssues.refresh`.

- [ ] **Step 1: Write the failing test**

Append to `tests/test_github_host.cpp`:

```cpp
// extensions/github-issues: Refresh asks GitHub, the answer fills the panel's
// list, and a row opens a buffer with the issue's details.
void test_github_issues_extension()
{
  auto script = FS::ReadRawFileString("extensions/github-issues/main.um");
  auto toml = FS::ReadRawFileString("extensions/github-issues/plugin.toml");
  if (!script || !toml) return; // not run from the repository root
  auto manifest = ExtHost::ParseManifest(*toml);
  assert(manifest);
  assert(manifest->permissions == std::vector<std::string>{"github"});
  assert(manifest->panels.size() == 1 && manifest->panels[0].id == "issues");
  assert(manifest->panels[0].render_fn == "renderIssues");

  GhFixture fx;
  auto runner = fx.MakeRunner("github-issues", manifest->permissions, script->c_str());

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
  assert(fx.buffers[0].find("#12 Crash a save") != std::string::npos);
  assert(fx.buffers[0].find("Author: ann") != std::string::npos);
  assert(fx.buffers[0].find("Labels: bug,ui;core") != std::string::npos);
  assert(fx.buffers[0].find("https://github.com/o/r/issues/12") != std::string::npos);

  // A row past the end, or an empty list, opens nothing.
  fx.Enter(runner, &fx.window_a);
  assert(runner->CallEntryWithStrArgs("onPanelEvent", {"issues", "open:5"}));
  fx.Leave();
  assert(fx.buffers.size() == 1);
}
REGISTER_TEST(test_github_issues_extension);
```

The asserted text depends on the fixture's issue (title `"Crash\ton save"`, author `ann`, labels `bug`, `ui,core`). The row shows `#12 Crash a save`, and the buffer's labels line shows `bug,ui;core`.

- [ ] **Step 2: Run the test to verify it fails**

Run: `cmake --build build --target unit_tests -j8 && ./build/unit_tests`
Expected: the test returns early if the files are missing, so first confirm the files exist after step 3; before that, the test is a no-op. Create the files in step 3, then run the test and see the failures if any.

- [ ] **Step 3: Create the manifest**

Create `extensions/github-issues/plugin.toml`:

```toml
[plugin]
name = "github-issues"
version = "1.0.0"
description = "Lists the open GitHub issues of the project's repository in a sidebar panel"
author = "Community"
main = "main.um"
permissions = ["github"]

[[commands]]
id = "githubIssues.refresh"
title = "GitHub Issues: Refresh"
category = "GitHub Issues"
entry = "refresh"

[[panels]]
id = "issues"
title = "Issues"
render = "renderIssues"
```

- [ ] **Step 4: Create the script**

Create `extensions/github-issues/main.um`:

```
// GitHub issues panel: lists the open issues of the project's repository.
// Read-only: Refresh asks GitHub (through github.um) and a row opens the
// issue's details in a new buffer. Nothing is written to GitHub.
//
// The host sends one tab-separated line per issue after a "repo <name>" line:
// number, title, author, labels (comma-joined), url, updated date.

import (
  "commands.um"
  "editor.um"
  "github.um"
  "panel.um"
  "ui.um"
)

const reqIssues = 1
const maxRows = 200
const newline = 10
const tab = 9

var repoName = ""
var rows: []str
var status = "Press Refresh to load the issues."

fn splitBy(s: str, sep: int): []str {
  var parts: []str
  start := 0
  for i := 0; i < len(s); i++ {
    if int(s[i]) == sep {
      parts = append(parts, slice(s, start, i))
      start = i + 1
    }
  }
  parts = append(parts, slice(s, start))
  return parts
}

fn parseIndex(s: str): int {
  n := 0
  for i := 0; i < len(s); i++ {
    n = n*10 + int(s[i]) - int('0')
  }
  return n
}

fn refresh*() {
  status = "Loading..."
  if !github::listIssues(reqIssues) {
    status = "GitHub is not available to this plugin."
  }
}

fn onGithubResult*(kind: str, reqId: int, payload: str) {
  if kind == "issues" {
    lines := splitBy(payload, newline)
    repoName = ""
    if len(lines) > 0 {
      repoName = slice(lines[0], 5)
    }
    var fresh: []str
    for i := 1; i < len(lines); i++ {
      if lines[i] != "" {
        fresh = append(fresh, lines[i])
      }
    }
    rows = fresh
    status = ""
    if len(rows) == 0 {
      status = "No open issues."
    } else if len(rows) == maxRows {
      status = "Showing the first 200 open issues."
    }
  } else if kind == "error" || kind == "denied" {
    status = payload
  }
}

fn openIssue(index: int) {
  if index >= len(rows) {
    return
  }
  f := splitBy(rows[index], tab)
  if len(f) < 6 {
    return
  }
  editor::newBuffer("#" + f[0] + " " + f[1] + "\n" +
    "Author: " + f[2] + "\n" +
    "Labels: " + f[3] + "\n" +
    "Updated: " + f[5] + "\n" +
    f[4] + "\n")
}

// Button ids are "refresh" or "open:<row index>", built by renderIssues.
fn onPanelEvent*(panel: str, id: str) {
  if id == "refresh" {
    refresh()
  } else if len(id) > 5 && slice(id, 0, 5) == "open:" {
    openIssue(parseIndex(slice(id, 5)))
  }
}

fn renderIssues*(panel: str) {
  root := ui::newColumn()
  ui::addChild(root, ui::newButton("refresh", "Refresh"))
  if status != "" {
    ui::addChild(root, ui::newText(status))
  }
  if repoName != "" {
    ui::addChild(root, ui::newText(repoName))
  }
  for i := 0; i < len(rows); i++ {
    f := splitBy(rows[i], tab)
    if len(f) < 6 {
      continue
    }
    ui::addChild(root, ui::newButton("open:" + sprintf("%d", i), "#" + f[0] + " " + f[1]))
    ui::addChild(root, ui::newText(f[2] + " · " + f[3] + " · " + f[5]))
  }
  panel::setRoot(root)
}
```

Notes for the implementer: Umka supports `:=`, `var x: []str`, and `if/else if`. The `·` is a plain UTF-8 separator. If the Umka compiler rejects `int('-')`-style char literals, use numeric codes as `parseIndex` already does with `int('0')` (the same form the kanban plugin uses). Check the Umka module's `commands.um` import: the manifest's `[[commands]]` entry `refresh` calls the exported `refresh*`. If `commands.um` has no use here, drop its import (kanban keeps it; it's safe to keep).

- [ ] **Step 5: Create the README**

Create `extensions/github-issues/README.md`:

```markdown
# GitHub Issues

A sidebar panel that lists the open issues of the project's GitHub repository.

- **Refresh** asks GitHub for the list. The first time, Redactor asks you to allow this plugin to read your pull requests and issues. Refresh is the only way it contacts GitHub.
- **Click a row** to open a buffer with the issue's number, title, author, labels, last-updated date and URL.

It is read-only. It can't create, edit, comment on or close issues. It needs `gh` installed and logged in, and a GitHub repository open. The list shows at most 200 open issues.
```

- [ ] **Step 6: Run the tests to verify they pass**

Run: `cmake --build build --target unit_tests -j8 && ./build/unit_tests`
Expected: `test_github_issues_extension` passes. If it fails on a script compile error, fix `main.um` syntax against the Umka rules in the kanban plugin and re-run. If it fails on a buffer assertion, print `fx.buffers` to see what the script produced.

- [ ] **Step 7: Commit**

Commit `extensions/github-issues/` and `tests/test_github_host.cpp` with GitButler by explicit IDs: `"GitHub issues panel extension"`.

---

### Task 6: Verify end to end

**Files:** none changed unless a bug is found.

- [ ] **Step 1: Full unit test run**

Run: `cmake --build build --target unit_tests -j8 && ./build/unit_tests`
Expected: all tests pass, including the pre-existing PR, GitHub host and pr-stack tests.

- [ ] **Step 2: Fake `gh` in a scratch directory**

Create `$SCRATCH/fakebin/gh` (where `$SCRATCH` is the session scratchpad) with this content, and make it executable:

```sh
#!/bin/sh
case "$*" in
  "repo view"*) echo '{"nameWithOwner":"o/r","defaultBranchRef":{"name":"main"}}' ;;
  "issue list"*) echo '[{"number":12,"title":"Crash on save","author":{"login":"ann"},"labels":[{"name":"bug"}],"url":"https://github.com/o/r/issues/12","updatedAt":"2026-10-14T12:34:56Z"}]' ;;
  *) echo "unexpected: $*" >&2; exit 2 ;;
esac
```

Also create a second copy, `fakebin-fail/gh`, that prints `To get started with GitHub CLI, please run:  gh auth login` to stdout and exits 1 for every call.

- [ ] **Step 3: Run the app against the fake gh**

Launch Redactor from `build/` with `PATH=$SCRATCH/fakebin:$PATH` and a scratch `HOME`, in the headless X recipe from memory (Xvfb + xdotool, never `pkill -x redactor`). Open a folder that is a GitHub repository (or set up a scratch git repo with an `origin` remote to `o/r`). Open the Issues panel, click Refresh, grant consent, and confirm the row appears. Click it and confirm the detail buffer. Repeat with `fakebin-fail` and confirm the panel shows the sign-in message.

- [ ] **Step 4: Report**

Report the unit test totals and whether the GUI check matched. If the GUI check was not run, say so.

- [ ] **Step 5: Commit**

Nothing to commit unless the check found a bug. If it did, fix it in the relevant task's files, add a regression test, and commit to `github-issues-panel`.

---

## Review Focus

- A title with a tab or newline breaks the payload row. → `test_github_issues_text_is_one_row_per_issue` (Task 2).
- A deleted account (`author: null`) or an issue with no labels. → `test_parse_issues_reads_gh_json` (Task 1).
- `gh` answers with something that is not a list, or a row with no number. → `test_parse_issues_rejects_bad_output` (Task 1).
- Consent denied, or `gh` not logged in, reaches the panel as a message, not as a crash. → `test_github_issues_denied_and_failed` (Task 2).
- An issue with a malformed `updatedAt` is refused, not shown as 1970. → `test_parse_issues_rejects_bad_output` (Task 1).

---

## Self-Review

1. **Spec coverage.** Host read (Task 1), `ISSUES` kind, reader injection and payload (Task 2), `listIssues` and its docs (Task 3), panel redraw on answer (Task 4), plugin with Refresh, rows, detail buffer, 200-row note, and error and denied messages (Task 5), and the test plan (Tasks 1-6, Task 6 is the manual check). The consent-text change is in Task 2 step 5.
2. **Deviations.** Both are listed under "Deviations From the Spec" above.
3. **Type consistency.** `IssueInfo`, `ParseIssues`, `ListIssues`, `IssueReadWithGh`, `FormatUtcDate`, `ParseUtcSeconds`, `GithubIssuesText`, `read_issues`, `IssueReader`, `MarkPanelsStale` are each defined in one task and used with the same names and signatures.
4. **Placeholders.** None intended. Task 5's Umka notes flag one thing to check at run time (char-literal syntax), with the working alternative given.
