# GitHub Issues Panel (extension) — Design

Date: 2026-10-14
Status: Draft, awaiting review

## Goal

A read-only sidebar panel that lists the open issues of the project's GitHub
repository. Selecting an issue opens a buffer with its details. The feature
ships as a plugin, `extensions/github-issues`, on top of the existing GitHub
host that serves `extensions/pr-stack`. Nothing is written to GitHub.

Success: with a GitHub repository open and `gh` authenticated, the user clicks
Refresh in the Issues panel, grants consent once, sees the open issues, and
clicking one opens a buffer with its number, title, author, labels and URL.

## Non-goals

- Creating, commenting on, editing, closing or labelling issues.
- Opening a browser. Issue URLs are shown as text.
- Automatic polling. The list refreshes on Refresh, on the panel's first
  display after a folder is opened, and after a plugin reload.
- Issue bodies. The list reads metadata only.

## Architecture

The approach is to extend the existing GitHub host (`src/Ext/GithubHost`),
not to add a second host. The consent prompt, the worker thread, reload and
generation handling, and the `onGithub*` callback path all stay as they are.

### 1. Host read — `src/Redactor/IssueService.{hpp,cpp}` (new)

- `ListIssues(IProcessRunner&, const PrConfig&, const std::string& cwd,
  const PrRepo&, std::vector<IssueInfo>&) -> PrError` runs
  `gh issue list -R <repo> --state open --limit 200 --json
  number,title,author,labels,url,updatedAt`. It uses `pr_classify` for error
  mapping, the same as `ListPrs`.
- `ParseIssues(std::string_view json, std::vector<IssueInfo>&) -> PrError`
  is separate from the process call so it can be unit-tested with canned
  JSON.
- `IssueReadWithGh(cfg, cwd, repo, out)` calls `DetectRepo` (from
  `PrService`) and then `ListIssues`, the same shape as `PrReadWithGh`.
- `IssueInfo { int number; std::string title; std::string author;
  std::vector<std::string> labels; std::string url; U64 updated_at_s; }`.
  `updated_at_s` is parsed from the ISO-8601 `updatedAt` field.

### 2. GitHub host — `src/Ext/GithubHost.{hpp,cpp}`

- `GithubRequest::Kind` gains `ISSUES`.
- `GithubHost` gets an injectable `IssueReader`
  (`std::function<PrError(const PrConfig&, const std::string&, PrRepo&,
  std::vector<IssueInfo>&)>`), defaulting to `IssueReadWithGh`. This follows
  the existing `read` member and its test override.
- The worker runs the issues reader when `kind == ISSUES` and delivers an
  answer of kind `"issues"`.
- New function `GithubIssuesText(const PrRepo&, const std::vector<IssueInfo>&)`
  builds the payload. The first line is `repo <name>`. Each following line is
  tab-separated: `number`, `title`, `author`, `labels` (comma-joined), `url`,
  `updated_at_s`. Tabs and newlines inside a title are replaced by spaces.
- The consent text names both kinds: "read your pull requests and issues".
  The grant is still one per plugin.

### 3. Umka API — `github.um` / `UmkaHostApi`

- `listIssues(): bool` is added next to `listPulls`. It submits an `ISSUES`
  request and returns the same ok/false as the others.
- The payload is delivered to the plugin's existing `onGithubResult(kind,
  reqId, payload)`. No new callback.

### 4. Panel re-render — `src/Ext/Extension.cpp`

- `ExtHost::PumpGithub` marks every panel of the plugin that received the
  answer `needs_render = true`, after `CallEntryWithArgs` returns. Panels
  therefore redraw when answers arrive, without any new panel API.
- The re-render is skipped when the plugin is no longer loaded, as the
  existing delivery path already does.

### 5. Plugin — `extensions/github-issues/`

- `plugin.toml`: `permissions = ["github"]`; `[[panels]]` with id `issues`,
  title "Issues", render `renderIssues`; `[[commands]]` "GitHub Issues:
  Refresh" with entry `refresh`.
- `main.um` holds the last result in module-level variables: the repo name,
  the rows, and a status message ("Loading…", "No open issues", or an error
  or denial text).
- `renderIssues` draws a Refresh button and one row per issue
  (`#number title`, with labels and relative age). When the list holds exactly
  200 rows, it adds the note "Showing the first 200 open issues". It reads only
  the stored state and makes no GitHub call.
- `onPanelEvent` on `refresh` calls `listIssues()`. On a row click it opens a
  new buffer. Its content is the issue number, title, author, labels, URL and
  updated date, one per line.
- `onGithubResult`: `"issues"` stores the rows; `"error"` and `"denied"` store
  the message; other kinds are ignored.
- The panel does not call GitHub on its own. Refresh is always a user action,
  so the consent prompt appears only after a click. The command entry does the
  same as the button.

## Errors

Errors reuse the messages from `pr_classify` and `PrErrorHint`: `gh` not found,
`gh` not authenticated, not a GitHub repository, and the output from a bad
response. These arrive as `"error"` and are shown in the panel's status line.
A denied consent arrives as `"denied"` and is shown in the same place.

## Testing

- Unit tests (`tests/`) for `ParseIssues` with canned JSON: normal rows, empty
  labels, a missing author, a title containing a tab, bad JSON.
- Unit tests for `GithubIssuesText`, including the tab and newline escaping.
- Unit tests for `GithubHost::Submit` with `ISSUES`, using a fake `IssueReader`
  and the same consent states the PR tests use (`UNASKED`, `GRANTED`,
  `DENIED`).
- Manual check: a fake `gh` script on `PATH` that answers `repo view` and
  `issue list`. Open a project, open the Issues panel, click Refresh, grant
  consent, and check the rows and the detail buffer. Repeat with `gh` exiting
  non-zero to check the error line.
- No change to the PR path. The existing PR tests must still pass.

## Open points

- Labels are shown comma-joined, with no colours. Colours would need the
  label colour from `gh`, which is not requested here.
- A title is cut to the panel width. The full title is in the detail buffer.
- `--limit 200` matches the PR list. A repository with more than 200 open
  issues shows the first 200 and the panel says so.
