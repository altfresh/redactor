#include "AgentView.hpp"
#include "Acp/AcpClient.hpp"
#include "Acp/UsageHistory.hpp"
#include "Acp/ClaudeCodeConfig.hpp"
#include "Basics/Box.hpp"
#include "Basics/FS.hpp"
#include "Basics/Paths.hpp"
#include "Basics/StringSearch.hpp"
#include "Basics/TempStringBuf.hpp"
#include "Ext/HighlightScopes.hpp"
#include "Ext/Treesitter.hpp"
#include "TextEngine/Buffer.hpp"
#include "RedactorApp.hpp"
#include "RedactorWindow.hpp"
#include "TextEngine/Editor.hpp"
#include "SDL3_ttf/SDL_ttf.h"
#include <algorithm>
#include <cctype>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <functional>
#include <utility>

static constexpr size_t PLAN_FOLD_DONE = 3; // more completed plan steps than this fold into one row
static constexpr Rgba AGENT_TEXT       = 0xDDDDDDFF;
static constexpr Rgba AGENT_DIM        = 0x8A8A8AFF;
static constexpr Rgba AGENT_NOTICE     = 0xE0AF68FF;
static constexpr Rgba AGENT_ERROR      = 0xF7768EFF;
static constexpr Rgba AGENT_LINK       = 0x7AA2F7FF;
static constexpr Rgba AGENT_USER_BG    = 0x3B4252FF;
static constexpr Rgba AGENT_CARD_BG    = 0x2B2B2BFF;
static constexpr Rgba AGENT_BORDER     = 0x444444FF;
static constexpr Rgba AGENT_HOVER      = 0x444444FF;
static constexpr Rgba AGENT_RUNNING    = 0xE0AF68FF;
static constexpr Rgba AGENT_DONE       = 0x9ECE6AFF;
static constexpr Rgba AGENT_FAILED     = 0xF7768EFF;

void MaximizeOrRestore(SDL_Window *window);
void RequestCloseWindow(RedactorWindow &window);

static constexpr int COLLAPSED_LINES = 4;

static bool _AgentSamePath(const std::string &a, const std::string &b)
{
  std::error_code ec;
  auto norm = [&](const std::string &p) { return std::filesystem::absolute(p, ec).lexically_normal(); };
  return a == b || norm(a) == norm(b);
}

// The editor showing `path` as a file, if one is open (not a review tab).
static Editor *_AgentFindEditor(RedactorApp &app, const std::string &path)
{
  for (auto &ed : app.editor_controller.editors) {
    if (ed->file_target.is_file && !ed->review && _AgentSamePath(ed->file_target.filename, path)) {
      return ed.get();
    }
  }
  return nullptr;
}

std::vector<AgentChoice> AgentChoices(const Config &config)
{
  // The adapter's behaviour changes between releases (0.66 -> 0.90 in five
  // weeks), so the default is pinned (Config::DEFAULT_CLAUDE_ACP_PACKAGE).
  // To bump it: run `REDACTOR_AGENT_PACKAGE=<pkg>@<new> tests/real_agent.sh`
  // first, then change the default in Config.hpp and the redactor.toml comment.
  std::string claude_package =
    config.claude_acp_package.empty() ? Config::DEFAULT_CLAUDE_ACP_PACKAGE : config.claude_acp_package;
  std::vector<AgentChoice> choices = {
    // Claude Code through its ACP adapter, which uses the `claude` login.
    {"Claude Code", {"npx", "-y", claude_package}},
    {"OpenCode", {"opencode", "acp"}},
  };
  if (!config.agent_cmd.empty()) {
    choices.insert(choices.begin(), {"Custom", config.agent_cmd});
  }
  return choices;
}

// Files Claude Code reads its memory, hooks, permissions and MCP servers from;
// the Config picker opens them in tabs (creating a missing one).
struct _AgentConfigFile
{
  const char *label;
  std::string path;
  const char *stub; // written when the file doesn't exist yet
};

static std::vector<_AgentConfigFile> _AgentConfigFiles(const std::string &cwd)
{
  std::string home;
  if (const char *h = getenv("HOME")) home = h;
  if (const char *h = getenv("USERPROFILE"); h && home.empty()) home = h;
  std::vector<_AgentConfigFile> files = {
    {"Project memory (CLAUDE.md)", cwd + "/CLAUDE.md", "# Project notes for Claude\n\n"},
    {"Project settings (hooks, permissions)", cwd + "/.claude/settings.json", "{\n}\n"},
    {"MCP servers (.mcp.json)", cwd + "/.mcp.json", "{\n  \"mcpServers\": {}\n}\n"},
  };
  if (!home.empty()) {
    files.push_back({"Your memory (~/.claude/CLAUDE.md)", home + "/.claude/CLAUDE.md", "# Notes for Claude\n\n"});
    files.push_back({"Your settings (~/.claude/settings.json)", home + "/.claude/settings.json", "{\n}\n"});
  }
  return files;
}

// The hooks, skills and subagents Claude Code loads, listed after the files in
// the Config picker (a row opens the file it comes from).
static std::vector<ClaudeConfigEntry> _AgentConfigEntries(const std::string &cwd)
{
  std::string home;
  if (const char *h = getenv("HOME")) home = h;
  if (const char *h = getenv("USERPROFILE"); h && home.empty()) home = h;
  return ScanClaudeConfig(home, cwd);
}

static std::string _AgentConfigEntryLabel(const ClaudeConfigEntry &entry)
{
  const char *kind = entry.kind == ClaudeConfigEntry::Kind::HOOK ? "Hook" : entry.kind == ClaudeConfigEntry::Kind::SKILL ? "Skill" : "Subagent";
  return std::string(kind) + " (" + entry.source + "): " + entry.text;
}

static std::string _AgentReviewPrefix(U64 view_id)
{
  return "agent:" + std::to_string(view_id) + ":";
}

static std::string _AgentReviewTabName(U64 view_id, const std::string &tool_call_id)
{
  return _AgentReviewPrefix(view_id) + tool_call_id;
}

// The open review tab of the agent's edit, if any (not yet saved or rejected).
static Editor *_AgentFindReview(RedactorApp &app, U64 view_id, const std::string &tool_call_id)
{
  std::string tab_name = _AgentReviewTabName(view_id, tool_call_id);
  for (auto &ed : app.editor_controller.editors) {
    if (ed->review && !ed->review->finished && ed->review->tab_name == tab_name) return ed.get();
  }
  return nullptr;
}

static std::string _AgentWithoutCR(std::string_view text)
{
  std::string out;
  out.reserve(text.size());
  for (char c : text) if (c != '\r') out += c;
  return out;
}

// Shows an edit the agent asks permission for as Accept/Reject hunks in a
// review tab (as the Claude Code bridge does). Saving there allows the edit;
// if the user rejected hunks or changed the text first, their version
// replaces the agent's once it's applied. Rejecting rejects it. Closing the
// tab leaves the question to the panel's buttons.
static void _AgentOpenEditReview(RedactorWindow &window, U64 view_id, const AcpPermissionRequest &request,
                                 const AcpToolCall *tool)
{
  RedactorApp &app = *window.app;
  if (!tool || tool->diffs.empty() || !app.lsp_service) return;
  const std::string &path = tool->diffs[0].path;
  for (const auto &diff : tool->diffs) {
    if (diff.path != path) return; // one tab answers one question: single-file edits only
  }
  std::string original = FS::ReadRawFileString(path).value_or("");
  std::optional<std::string> proposed = AcpApplyDiffs(original, tool->diffs, path);
  if (!proposed || *proposed == original) return;

  auto ed = Box<Editor>::Make(*app.lsp_service, app.hl, window.res.pack, app.ext_registry);
  ed->StartReview(path, _AgentReviewTabName(view_id, request.tool_call_id), app.ext_registry.FindByPath(path),
                  original, *proposed);
  ed->review->write_file = false; // the agent applies its own edit once allowed
  ed->review->on_finish = [&window, view_id, tool_call_id = request.tool_call_id,
                           path, proposed = _AgentWithoutCR(*proposed)](ReviewOutcome outcome, const std::string &written) {
    // Closed undecided: the panel still asks. Also skip reviews left over
    // from a session that has since been closed.
    AgentView *view = window.FindAgentView(view_id);
    if (outcome == ReviewOutcome::CLOSED || !view || !view->client) return;
    AcpClient &agent = *view->client;
    if (outcome == ReviewOutcome::REJECTED) {
      agent.AnswerPermissionFor(tool_call_id, false);
      return;
    }
    if (!agent.AnswerPermissionFor(tool_call_id, true)) return;
    if (_AgentWithoutCR(written) != proposed) {
      agent.OverrideEditResult(tool_call_id, path, written);
    }
  };
  OpenEditorTab(window, std::move(ed));
}

static void _AgentCloseReviews(RedactorApp &app, U64 view_id)
{
  // Reviews of the old session's edits can't be answered any more.
  std::string prefix = _AgentReviewPrefix(view_id);
  for (;;) {
    Editor *stale = nullptr;
    for (auto &ed : app.editor_controller.editors) {
      if (ed->review && !ed->review->finished && ed->review->tab_name.rfind(prefix, 0) == 0) {
        stale = ed.get();
        break;
      }
    }
    if (!stale) break;
    CloseEditorEverywhere(app, stale);
  }
}

AgentView &RedactorWindow::ActiveAgentView()
{
  if (this->agent_views.empty()) {
    this->agent_views.push_back(Box<AgentView>::Make());
    this->agent_views.back()->id = this->next_agent_id++;
    this->active_agent = 0;
  }
  if (this->active_agent >= this->agent_views.size()) this->active_agent = this->agent_views.size() - 1;
  return *this->agent_views[this->active_agent];
}

AgentView *RedactorWindow::FindAgentView(U64 id)
{
  for (auto &view : this->agent_views) {
    if (view->id == id) return view.get();
  }
  return nullptr;
}

std::string AgentView::Title() const
{
  std::string title = this->history.empty() ? this->choice : this->history.front();
  for (char &c : title) if (c == '\n' || c == '\t') c = ' ';
  return title.empty() ? "Agent" : title;
}

void StartAgent(RedactorWindow &window, const std::string &choice)
{
  RedactorApp &app = *window.app;
  AgentView &view = window.ActiveAgentView();
  _AgentCloseReviews(app, view.id);

  std::vector<AgentChoice> choices = AgentChoices(app.config);
  if (!choice.empty()) {
    view.choice = choice;
    app.agent_choice = choice;
    app.crash_recovery.SetSessionState("agent.choice", choice);
  } else if (view.choice.empty()) {
    if (app.agent_choice.empty()) {
      app.agent_choice = app.crash_recovery.GetSessionState("agent.choice").value_or("");
    }
    view.choice = app.agent_choice;
  }
  const AgentChoice *chosen = &choices[0];
  for (const auto &candidate : choices) {
    if (candidate.name == view.choice) chosen = &candidate;
  }
  view.choice = chosen->name;
  if (app.agent_choice.empty()) app.agent_choice = view.choice;

  // The open folder; without one, the active file's folder (not Redactor's
  // own working directory, which may be anywhere).
  std::string root = ".";
  if (app.agent_only) {
    root = app.agent_dir;
  } else if (window.file_tree.has_value() && window.file_tree->GetRoot()) {
    root = window.file_tree->GetRoot()->path.string();
  } else if (Editor *ed = window.GetEditor(); ed && ed->file_target.is_file) {
    root = std::filesystem::path(ed->file_target.filename).parent_path().string();
    if (root.empty()) root = ".";
  }
  std::error_code ec;
  std::string cwd = std::filesystem::absolute(root, ec).lexically_normal().string();
  // ACP wants an absolute path without a trailing separator.
  while (cwd.size() > 1 && (cwd.back() == '/' || cwd.back() == '\\')) cwd.pop_back();

  view.client = Box<AcpClient>::Make(chosen->cmd, cwd);
  view.client->usage_history_path = Paths::UserStateFile("agent_usage.json");
  view.client->LoadUsageHistory();
  view.was_busy = false;
  view.finished_unseen = false;
  AcpClientDelegates &delegates = view.client->delegates;
  U64 view_id = view.id;

  // Agents that read and write through the client go through open editors:
  // they see unsaved changes, and their edits land in the buffer (with undo)
  // as well as on disk.
  delegates.readTextFile = [&app](const std::string &path) -> std::optional<std::string> {
    if (Editor *ed = _AgentFindEditor(app, path)) {
      return ed->buffer.GetRange(ed->buffer.GetWholeRange());
    }
    return FS::ReadRawFileString(path);
  };
  delegates.writeTextFile = [&app](const std::string &path, const std::string &content) -> std::string {
    if (Editor *ed = _AgentFindEditor(app, path)) {
      BufferCurs end = ed->buffer.GetEndCursor();
      ed->ApplyTextEdits({LspTextEdit{0, 0, end.line, end.column, content}});
      if (!ed->Save()) {
        return "Couldn't save " + path;
      }
      return "";
    }
    std::error_code dir_ec;
    std::filesystem::create_directories(std::filesystem::path(path).parent_path(), dir_ec);
    std::string data = content;
    if (!FS::WriteRawFile(path, {(U8*)data.data(), data.size()})) {
      return "Couldn't write " + path;
    }
    return "";
  };
  // Agents that edit the disk themselves (opencode does): show their edits in
  // open tabs, unless the tab has unsaved changes of its own.
  delegates.fileChanged = [&app](const std::string &path) {
    if (Editor *ed = _AgentFindEditor(app, path); ed && !ed->is_dirty) {
      ed->ReloadFromFile();
    }
  };
  delegates.permissionAsked = [&window, view_id](const AcpPermissionRequest &request, const AcpToolCall *tool) {
    _AgentOpenEditReview(window, view_id, request, tool);
  };
  // Answered from the panel (or the turn ended): the review tab has nothing
  // left to decide. Finished reviews close on their own (CloseFinishedReviews),
  // and closing one here would free it from inside its own on_finish.
  delegates.permissionSettled = [&app, view_id](const std::string &tool_call_id) {
    if (Editor *ed = _AgentFindReview(app, view_id, tool_call_id)) CloseEditorEverywhere(app, ed);
  };

  view.wrap_cache.clear();
  view.whole_file_stats.clear();
  view.markdown.cache.clear();
  view.expanded.clear();
  view.follow = true;
  view.open_picker = AgentView::PICKER_NONE;
}

bool NewAgentView(RedactorWindow &window, const std::string &choice)
{
  if (window.agent_views.size() >= MAX_AGENT_VIEWS) return false;
  window.ActiveAgentView(); // makes sure the first exists
  auto view = Box<AgentView>::Make();
  view->id = window.next_agent_id++;
  // The new tab runs the agent the active one does, unless told otherwise.
  view->choice = choice.empty() ? window.ActiveAgentView().choice : choice;
  window.agent_views.push_back(std::move(view));
  window.active_agent = window.agent_views.size() - 1;
  StartAgent(window, choice);
  window.ActiveAgentView().prompt_input.focused = true;
  return true;
}

void CloseAgentView(RedactorWindow &window, size_t index)
{
  if (index >= window.agent_views.size()) return;
  _AgentCloseReviews(*window.app, window.agent_views[index]->id);
  window.agent_views.erase(window.agent_views.begin() + index);
  if (window.active_agent > index || window.active_agent >= window.agent_views.size()) {
    if (window.active_agent > 0) window.active_agent--;
  }
}

// Brings the session's tab to the front, in the Agent panel.
static void _AgentShow(RedactorWindow &window, U64 view_id)
{
  for (size_t i = 0; i < window.agent_views.size(); i++) {
    if (window.agent_views[i]->id != view_id) continue;
    window.active_agent = i;
    window.agent_views[i]->finished_unseen = false;
    window.agent_views[i]->prompt_input.focused = true;
    window.layout.show_sidebar = true;
    window.layout.show_sidebar_panel = true;
    window.sidebar_view = SidebarViewKind::AGENT;
  }
}

void AgentView::CollectErrors()
{
  if (!this->client || this->client->new_errors.empty()) return;
  char stamp[16] = "";
  std::time_t now = std::time(nullptr);
  if (struct tm *tm_info = std::localtime(&now)) std::strftime(stamp, sizeof(stamp), "%H:%M:%S", tm_info);
  for (std::string &error : this->client->new_errors) {
    this->error_log.push_back(std::string(stamp) + "  " + std::move(error));
  }
  this->client->new_errors.clear();
  if (this->error_log.size() > MAX_ERROR_LOG) {
    this->error_log.erase(this->error_log.begin(), this->error_log.end() - MAX_ERROR_LOG);
  }
}

void UpdateAgentViews(RedactorWindow &window)
{
  for (size_t i = 0; i < window.agent_views.size(); i++) {
    AgentView &view = *window.agent_views[i];
    if (!view.client) continue;
    view.client->Update();
    view.CollectErrors();
    bool busy = view.client->state == AcpState::PROMPTING;
    bool waiting = !view.client->permissions.empty();
    // What happened behind the user's back: a turn ended, or it wants an answer.
    bool shown = i == window.active_agent && window.sidebar_view == SidebarViewKind::AGENT &&
                 window.layout.show_sidebar_panel;
    if (!shown) {
      U64 view_id = view.id;
      auto open = [&window, view_id]() { _AgentShow(window, view_id); };
      if (waiting && !view.was_waiting) {
        window.ShowToast("\"" + view.Title() + "\" needs you", Toast::Level::WARN, open);
      } else if (view.was_busy && !busy && !waiting) {
        if (i != window.active_agent) view.finished_unseen = true;
        bool failed = view.client->state == AcpState::FAILED || view.client->state == AcpState::EXITED;
        window.ShowToast("\"" + view.Title() + (failed ? "\" stopped" : "\" finished"),
                         failed ? Toast::Level::FAILED : Toast::Level::INFO, open);
      }
    }
    view.was_busy = busy;
    view.was_waiting = waiting;
  }
}

// Splits `text` into lines no wider than max_w, breaking at spaces where it
// can (and anywhere in a word too long for a line of its own).
static void _AgentWrap(TTF_Font *font, std::string_view text, F32 max_w, std::vector<std::string> &out)
{
  out.clear();
  size_t start = 0;
  for (;;) {
    size_t nl = text.find('\n', start);
    std::string line(text.substr(start, nl == std::string_view::npos ? std::string_view::npos : nl - start));
    if (!line.empty() && line.back() == '\r') line.pop_back();
    for (size_t tab; (tab = line.find('\t')) != std::string::npos;) line.replace(tab, 1, "    ");

    std::string_view rest = line;
    if (rest.empty()) out.push_back("");
    while (!rest.empty()) {
      int w = 0;
      size_t fit = rest.size();
      if (font) {
        TTF_MeasureString(font, rest.data(), rest.size(), (int)Math::Max(max_w, 20.0f), &w, &fit);
      }
      if (fit >= rest.size()) {
        out.emplace_back(rest);
        break;
      }
      size_t cut = fit, skip = 0;
      size_t space = rest.rfind(' ', fit);
      if (space != std::string_view::npos && space > 0) {
        cut = space;
        skip = 1;
      } else {
        // Inside a word: don't split a UTF-8 sequence, and always make progress.
        while (cut > 0 && ((U8)rest[cut] & 0xC0) == 0x80) cut--;
        if (cut == 0) {
          cut = 1;
          while (cut < rest.size() && ((U8)rest[cut] & 0xC0) == 0x80) cut++;
        }
      }
      out.emplace_back(rest.substr(0, cut));
      rest.remove_prefix(cut + skip);
    }

    if (nl == std::string_view::npos) break;
    start = nl + 1;
  }
}

static const std::vector<std::string> &_AgentLines(AgentView &view, UiBuilder &ui, U64 key,
                                                   const std::string &text, F32 width)
{
  AgentView::WrapCache &cache = view.wrap_cache[key];
  if (cache.width != width || cache.text != text) {
    cache.text = text;
    cache.width = width;
    _AgentWrap(ui.res->GetFont("font.ui"), text, width, cache.lines);
  }
  return cache.lines;
}

static void _AgentPutLines(UiBuilder &ui, const std::vector<std::string> &lines, Rgba color,
                           size_t max_lines = (size_t)-1)
{
  size_t count = Math::Min(lines.size(), max_lines);
  for (size_t i = 0; i < count; i++) {
    ui.MediaText("font.ui", lines[i].empty() ? std::string_view(" ") : std::string_view(lines[i]), color);
  }
}

static bool _AgentButton(UiBuilder &ui, std::string_view label, std::string_view id, Rgba color = AGENT_TEXT)
{
  bool clicked = false;
  ui.BeginRow();
    ui.SetID(id);
    ui.SetPointerCursor();
    ui.SetPadding(8, 3);
    ui.SetColor(ui.IsHovered() ? AGENT_HOVER : 0x383838FF);
    ui.SetBorder(0x555555FF);
    clicked = ui.IsClicked();
    ui.MediaText("font.ui", label, color);
  ui.End();
  return clicked;
}

// Copy / Edit / Retry under a message. `actions` are the buttons to show, in
// order; returns the clicked one's name, else "".
static std::string _AgentMessageActions(UiBuilder &ui, size_t index, std::initializer_list<const char *> actions)
{
  std::string clicked;
  ui.InsertGap(0, 4);
  ui.BeginRow();
    ui.SetDims(ui.DimProp(1), ui.DimAuto());
    for (const char *action : actions) {
      if (_AgentButton(ui, action, TempStringBuf::Fmt("agent_msg_%s_%zu", action, index).data, AGENT_DIM)) {
        clicked = action;
      }
      ui.InsertGap(6, 0);
    }
  ui.End();
  return clicked;
}

static void _AgentDot(UiBuilder &ui, Rgba color)
{
  ui.BeginColumn();
    ui.SetDims(ui.DimAuto(), ui.DimProp(1));
    ui.SetAlign(0.5f, 0.5f);
    ui.BeginColumn();
      ui.SetDims(ui.DimPx(8), ui.DimPx(8));
      ui.SetColor(color);
    ui.End();
  ui.End();
}

static void _AgentOpenLocation(RedactorWindow &window, const AcpLocation &location)
{
  window.PushNavLocation();
  TryOpenFile(window, location.path);
  if (location.line > 0) {
    if (Editor *ed = window.GetEditor()) {
      ed->cursor_a = {location.line - 1, 0};
      ed->cursor_b = ed->cursor_a;
      ed->CenterScrollToCursor();
    }
  }
}

// Draws markdown `text` wrapped to `width`, at most max_lines lines. Returns
// how many lines it has in all.
static size_t _AgentPutMarkdown(AgentView &view, RedactorWindow &window, UiBuilder &ui, const AcpClient &agent,
                                U64 key, const std::string &text, F32 width, Rgba color,
                                size_t max_lines = (size_t)-1, bool selectable = false)
{
  MarkdownView::Options options;
  options.color = color;
  options.dim = color == AGENT_DIM; // thinking and tool output: gray, code not colored
  options.max_lines = max_lines;
  options.selectable = selectable;
  if (selectable && view.selection_key == key) options.selection = view.text_selection;
  // Relative paths in a reply are the agent's, from its working directory.
  options.on_link = [&window, &agent](const std::string &link) { MarkdownView::OpenLink(window, link, {agent.cwd}); };
  return view.markdown.Put(window, ui, key, text, width, options);
}

// How wide the UI builder makes a text element: its layout font's width.
static F32 _AgentElementWidth(AgentView &view, UiBuilder &ui, U8 style, std::string_view text)
{
  return view.markdown.ElementWidth(ui, style, text);
}

static std::string _AgentRelPath(const AcpClient &agent, const std::string &path)
{
  if (path.size() > agent.cwd.size() + 1 && path.compare(0, agent.cwd.size(), agent.cwd) == 0 &&
      (path[agent.cwd.size()] == '/' || path[agent.cwd.size()] == '\\')) {
    return path.substr(agent.cwd.size() + 1);
  }
  return path;
}

static std::vector<std::string_view> _AgentSplitLines(std::string_view text)
{
  std::vector<std::string_view> lines;
  while (!text.empty()) {
    size_t nl = text.find('\n');
    lines.push_back(text.substr(0, nl));
    if (nl == std::string_view::npos) break;
    text.remove_prefix(nl + 1);
  }
  return lines;
}

// Lines added and removed, roughly: what's left after dropping the lines both
// texts start and end with. Agents send anything from the edited snippet to
// the whole file, which counted as is would claim the whole file changed.
static std::pair<size_t, size_t> _AgentDiffStat(const std::string &old_text, const std::string &new_text)
{
  auto old_lines = _AgentSplitLines(old_text), new_lines = _AgentSplitLines(new_text);
  size_t head = 0;
  while (head < old_lines.size() && head < new_lines.size() && old_lines[head] == new_lines[head]) head++;
  size_t tail = 0;
  while (tail < old_lines.size() - head && tail < new_lines.size() - head &&
         old_lines[old_lines.size() - 1 - tail] == new_lines[new_lines.size() - 1 - tail]) tail++;
  return {new_lines.size() - head - tail, old_lines.size() - head - tail};
}

// The line (1-based) where an edit first changes the file: where a click on it opens.
static int _AgentFirstDiffLine(const std::string &old_text, const std::string &new_text)
{
  auto old_lines = _AgentSplitLines(old_text), new_lines = _AgentSplitLines(new_text);
  size_t head = 0;
  while (head < old_lines.size() && head < new_lines.size() && old_lines[head] == new_lines[head]) head++;
  return (int)head + 1;
}

// Opens a terminal tab in the command's folder with the command typed at the
// prompt, not run: the agent ran it already, and running it again (a commit,
// say) is the user's call.
static void _AgentOpenInTerminal(RedactorWindow &window, const AcpClient &agent, const AcpToolCall &tool)
{
  std::error_code ec;
  std::string cwd = !tool.command_cwd.empty() && std::filesystem::is_directory(tool.command_cwd, ec)
                      ? tool.command_cwd : agent.cwd;
  TerminalUI *term = window.CreateTerminal(cwd);
  if (!term) return;
  std::string title = tool.command.substr(0, tool.command.find('\n'));
  if (title.size() > 24) title = title.substr(0, 23) + "\xE2\x80\xA6"; // …
  term->title = title;
  term->PasteWhenReady(tool.command);
  window.FocusTerminal(term);
}

static void _AgentPutToolCall(AgentView &view, RedactorWindow &window, UiBuilder &ui, AcpClient &agent,
                              size_t index, const AcpToolCall &tool, F32 width)
{
  Rgba status_color = AGENT_RUNNING;
  if (tool.status == "completed") status_color = AGENT_DONE;
  else if (tool.status == "failed") status_color = AGENT_FAILED;

  ui.BeginColumn();
    ui.SetDims(ui.DimProp(1), ui.DimAuto());
    ui.SetPadding(8, 6);
    ui.SetColor(AGENT_CARD_BG);
    ui.SetBorder(AGENT_BORDER);

    ui.BeginRow();
      ui.SetDims(ui.DimProp(1), ui.DimAuto());
      _AgentDot(ui, status_color);
      ui.InsertGap(6, 0);
      ui.BeginColumn();
        ui.SetDims(ui.DimProp(1), ui.DimAuto());
        std::string title = tool.title.empty() ? (tool.kind.empty() ? "Tool call" : tool.kind) : tool.title;
        // Titles often name files by absolute path; within the project, drop the prefix.
        std::string prefix = agent.cwd + "/";
        for (size_t at; (at = title.find(prefix)) != std::string::npos;) title.erase(at, prefix.size());
        _AgentPutLines(ui, _AgentLines(view, ui, index * 8 + 0, title, width - 30), AGENT_TEXT);
      ui.End();
    ui.End();

    if (!tool.command.empty()) {
      ui.InsertGap(0, 2);
      ui.BeginRow();
        ui.SetPadding(14, 0);
        if (_AgentButton(ui, "Open in terminal", TempStringBuf::Fmt("agent_term_%zu", index).data, AGENT_LINK)) {
          _AgentOpenInTerminal(window, agent, tool);
        }
      ui.End();
    }

    for (size_t i = 0; i < tool.locations.size(); i++) {
      const AcpLocation &location = tool.locations[i];
      std::string label = _AgentRelPath(agent, location.path);
      if (location.line > 0) label += ":" + std::to_string(location.line);
      ui.BeginRow();
        ui.SetID(TempStringBuf::Fmt("agent_loc_%zu_%zu", index, i).data);
        ui.SetDims(ui.DimProp(1), ui.DimAuto());
        ui.SetPointerCursor();
        ui.SetPadding(14, 1);
        if (ui.IsHovered()) ui.SetColor(AGENT_HOVER);
        if (ui.IsClicked()) _AgentOpenLocation(window, location);
        ui.MediaText("font.ui", label, AGENT_LINK);
      ui.End();
    }

    for (size_t i = 0; i < tool.diffs.size(); i++) {
      const AcpToolDiff &diff = tool.diffs[i];
      std::string label = _AgentRelPath(agent, diff.path);
      if (diff.old_text.empty()) {
        std::string key = diff.path + '\0' + diff.new_text;
        auto cached = view.whole_file_stats.find(key);
        if (cached == view.whole_file_stats.end()) {
          std::string stat;
          if (auto on_disk = FS::ReadRawFileString(diff.path)) {
            auto [added, removed] = _AgentDiffStat(_AgentWithoutCR(*on_disk), _AgentWithoutCR(diff.new_text));
            stat = "  +" + std::to_string(added) + " -" + std::to_string(removed);
          } else {
            stat = "  (new file)  +" + std::to_string(_AgentDiffStat("", diff.new_text).first);
          }
          cached = view.whole_file_stats.emplace(key, stat).first;
        }
        label += cached->second;
      } else {
        auto [added, removed] = _AgentDiffStat(diff.old_text, diff.new_text);
        label += "  +" + std::to_string(added) + " -" + std::to_string(removed);
      }
      ui.BeginRow();
        ui.SetID(TempStringBuf::Fmt("agent_diff_%zu_%zu", index, i).data);
        ui.SetDims(ui.DimProp(1), ui.DimAuto());
        ui.SetPointerCursor();
        ui.SetPadding(14, 1);
        if (ui.IsHovered()) ui.SetColor(AGENT_HOVER);
        if (ui.IsClicked()) _AgentOpenLocation(window, {diff.path, _AgentFirstDiffLine(diff.old_text, diff.new_text)});
        ui.MediaText("font.ui", label, AGENT_LINK);
      ui.End();
    }

    if (!tool.text.empty()) {
      bool is_expanded = view.expanded[index];
      ui.InsertGap(0, 4);
      size_t lines = 0;
      ui.BeginColumn();
        ui.SetDims(ui.DimProp(1), ui.DimAuto());
        ui.SetPadding(6, 0);
        lines = _AgentPutMarkdown(view, window, ui, agent, index * 8 + 1, tool.text, width - 30, AGENT_DIM,
                                  is_expanded ? (size_t)-1 : COLLAPSED_LINES);
      ui.End();
      if (lines > COLLAPSED_LINES) {
        ui.BeginRow();
          ui.SetID(TempStringBuf::Fmt("agent_more_%zu", index).data);
          ui.SetPointerCursor();
          ui.SetPadding(6, 1);
          if (ui.IsClicked()) view.expanded[index] = !is_expanded;
          ui.MediaText("font.ui", is_expanded ? "Show less" : TempStringBuf::Fmt("Show all %zu lines", lines).data, AGENT_LINK);
        ui.End();
      }
    }
  ui.End();
}

static void _AgentPutPermission(AgentView &view, UiBuilder &ui, AcpClient &agent, size_t index, F32 width,
                                bool has_review)
{
  AcpPermissionRequest &request = agent.permissions[index];
  ui.BeginColumn();
    ui.SetDims(ui.DimProp(1), ui.DimAuto());
    ui.SetPadding(8, 6);
    ui.SetColor(0x3A3426FF);
    ui.SetBorder(AGENT_NOTICE);
    std::string question = "Allow: " + (request.title.empty() ? std::string("this action") : request.title) + "?";
    _AgentPutLines(ui, _AgentLines(view, ui, (U64)-1 - index, question, width - 20), AGENT_TEXT);
    if (has_review) {
      _AgentPutLines(ui, _AgentLines(view, ui, (U64)-200 - index,
                                     "Review the edit in its tab: Save allows it, with any hunks you rejected left out.",
                                     width - 20), AGENT_DIM);
    }
    // One per line: labels like "Yes, allow all edits during this session"
    // don't fit side by side.
    for (size_t i = 0; i < request.options.size(); i++) {
      const AcpPermissionOption &option = request.options[i];
      Rgba color = option.kind.rfind("reject", 0) == 0 ? AGENT_ERROR : AGENT_DONE;
      ui.InsertGap(0, 4);
      if (_AgentButton(ui, option.name.empty() ? option.id : option.name,
                       TempStringBuf::Fmt("agent_perm_%zu_%zu", index, i).data, color)) {
        // Answering removes the request; the rest is drawn next frame.
        agent.AnswerPermission(index, option.id);
        ui.End();
        return;
      }
    }
    // Beyond the agent's own "always" options: a rule Redactor keeps for this
    // folder, so it holds for every agent and session.
    for (bool allow : {true, false}) {
      std::optional<AcpPermissionRule> rule = agent.RuleForRequest(request, allow);
      if (!rule) continue;
      std::string label = std::string("Always ") + (allow ? "allow " : "reject ") + rule->kind +
                          (rule->command.empty() ? " in this folder" : ": this command");
      ui.InsertGap(0, 4);
      if (_AgentButton(ui, label, TempStringBuf::Fmt("agent_rule_%zu_%d", index, (int)allow).data,
                       allow ? AGENT_DONE : AGENT_ERROR)) {
        std::string id = request.tool_call_id;
        agent.AddPermissionRule(*rule);
        agent.AnswerPermissionFor(id, allow);
        ui.End();
        return;
      }
    }
  ui.End();
}

// "5 min ago" for an ISO 8601 UTC time ("2026-10-05T21:22:30.838Z"); empty if unreadable.
static std::string _AgentLower(std::string_view text)
{
  std::string out(text);
  for (char &c : out) c = (char)std::tolower((unsigned char)c);
  return out;
}

// What Find matches an entry against: its words as shown, not its markup.
static std::string _AgentEntrySearchText(const AcpEntry &entry)
{
  switch (entry.kind) {
  case AcpEntryKind::USER:
    return entry.text + "\n" + entry.prompt;
  case AcpEntryKind::TOOL_CALL:
    return entry.tool.title + "\n" + entry.tool.command + "\n" + entry.tool.text;
  default:
    return entry.text;
  }
}

// The transcript as plain text, for pasting elsewhere. Thoughts are left out.
static std::string _AgentTranscriptText(const AcpClient &agent)
{
  std::string out;
  for (const AcpEntry &entry : agent.entries) {
    std::string part;
    switch (entry.kind) {
    case AcpEntryKind::USER:
      part = "You: " + (entry.prompt.empty() ? entry.text : entry.prompt);
      break;
    case AcpEntryKind::AGENT:
    case AcpEntryKind::NOTICE:
      part = entry.text;
      break;
    case AcpEntryKind::THOUGHT:
      continue;
    case AcpEntryKind::TOOL_CALL:
      part = "Tool: " + (entry.tool.title.empty() ? entry.tool.kind : entry.tool.title);
      if (!entry.tool.command.empty()) part += "\n$ " + entry.tool.command;
      break;
    }
    if (part.empty()) continue;
    if (!out.empty()) out += "\n\n";
    out += part;
  }
  return out;
}

// The files the agent edited since the user's last prompt, in the order first
// touched, with the lines added and removed across the turn's edits.
static std::vector<std::pair<std::string, std::pair<size_t, size_t>>> _AgentTurnChanges(const AcpClient &agent)
{
  std::vector<std::pair<std::string, std::pair<size_t, size_t>>> files;
  size_t start = agent.entries.size();
  while (start > 0 && agent.entries[start - 1].kind != AcpEntryKind::USER) start--;
  for (size_t i = start; i < agent.entries.size(); i++) {
    const AcpEntry &entry = agent.entries[i];
    if (entry.kind != AcpEntryKind::TOOL_CALL) continue;
    for (const AcpToolDiff &diff : entry.tool.diffs) {
      auto stat = _AgentDiffStat(diff.old_text, diff.new_text);
      auto file = std::find_if(files.begin(), files.end(), [&](const auto &f) { return f.first == diff.path; });
      if (file == files.end()) {
        files.push_back({diff.path, {0, 0}});
        file = files.end() - 1;
      }
      file->second.first += stat.first;
      file->second.second += stat.second;
    }
  }
  return files;
}

// How long a tool call has been running: "42s", then "3m".
static std::string _AgentElapsed(std::chrono::steady_clock::time_point started)
{
  auto secs = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now() - started).count();
  if (secs < 60) return std::to_string(secs) + "s";
  return std::to_string(secs / 60) + "m";
}

static std::string _AgentTimeAgo(const std::string &iso)
{
  struct tm tm = {};
  if (sscanf(iso.c_str(), "%d-%d-%dT%d:%d:%d", &tm.tm_year, &tm.tm_mon, &tm.tm_mday,
             &tm.tm_hour, &tm.tm_min, &tm.tm_sec) != 6) {
    return "";
  }
  std::string date = iso.substr(0, 10);
  tm.tm_year -= 1900;
  tm.tm_mon -= 1;
#ifdef _WIN32
  time_t then = _mkgmtime(&tm);
#else
  time_t then = timegm(&tm);
#endif
  long long ago = (long long)(time(nullptr) - then);
  if (ago < 0) return date;
  if (ago < 60) return "just now";
  if (ago < 3600) return std::to_string(ago / 60) + " min ago";
  if (ago < 86400) return std::to_string(ago / 3600) + " h ago";
  if (ago < 7 * 86400) return std::to_string(ago / 86400) + " d ago";
  return date;
}

// `text` on one line, cut to fit `width` with an ellipsis.
// 950 -> "950", 48200 -> "48.2k", 1250000 -> "1.25M".
static std::string _AgentCount(U64 n)
{
  if (n < 1000) return std::to_string(n);
  if (n < 1000000) return TempStringBuf::Fmt("%.1fk", n / 1000.0).data;
  return TempStringBuf::Fmt("%.2fM", n / 1000000.0).data;
}

static std::string _AgentCost(double cost, const std::string &currency)
{
  const char *symbol = currency == "USD" ? "$" : "";
  return std::string(symbol) + TempStringBuf::Fmt("%.2f", cost).data + (*symbol ? "" : " " + currency);
}

static std::string _AgentCost(const AcpUsage &usage)
{
  return _AgentCost(usage.cost, usage.currency);
}

// "48.2k / 200k (24%)  ·  $0.31": whatever the agent has reported.
static std::string _AgentUsageSummary(const AcpUsage &usage)
{
  std::string out;
  if (usage.context_used) {
    out = _AgentCount(usage.context_used);
    if (usage.context_size) {
      out += " / " + _AgentCount(usage.context_size) +
             TempStringBuf::Fmt(" (%d%%)", (int)(100.0 * usage.context_used / usage.context_size)).data;
    } else {
      out += " tokens";
    }
  } else if (usage.input_tokens || usage.output_tokens) {
    out = _AgentCount(usage.input_tokens + usage.output_tokens) + " tokens";
  }
  if (!usage.currency.empty()) {
    if (!out.empty()) out += "  \xC2\xB7  "; // ·
    out += _AgentCost(usage);
  }
  return out;
}

// Amber from 80% full, red from 95%.
static Rgba _AgentUsageColor(const AcpUsage &usage)
{
  if (!usage.context_size) return AGENT_DIM;
  double fraction = (double)usage.context_used / usage.context_size;
  return fraction >= 0.95 ? AGENT_ERROR : fraction >= 0.8 ? AGENT_NOTICE : AGENT_DIM;
}

// What the next prompt carries, and what the context holds, one line each.
static std::vector<std::string> _AgentContextLines(const AcpClient &agent)
{
  std::vector<std::string> lines;
  if (agent.usage.context_used) {
    std::string line = "Context window: " + _AgentCount(agent.usage.context_used);
    if (agent.usage.context_size) line += " of " + _AgentCount(agent.usage.context_size);
    lines.push_back(line);
  }
  size_t user = 0, replies = 0, thoughts = 0, tools = 0;
  for (const AcpEntry &entry : agent.entries) {
    switch (entry.kind) {
    case AcpEntryKind::USER: user++; break;
    case AcpEntryKind::AGENT: replies++; break;
    case AcpEntryKind::THOUGHT: thoughts++; break;
    case AcpEntryKind::TOOL_CALL: tools++; break;
    case AcpEntryKind::NOTICE: break;
    }
  }
  lines.push_back("Transcript: " + std::to_string(user) + " prompts, " + std::to_string(replies) + " replies, " +
                  std::to_string(tools) + " tool calls, " + std::to_string(thoughts) + " thoughts");
  for (const AcpAttachment &attachment : agent.queued_attachments) {
    lines.push_back("Queued: " + attachment.Label(agent.cwd));
  }
  for (const std::string &note : agent.context_notes) {
    lines.push_back("With the next prompt: " + note.substr(0, note.find('\n')));
  }
  return lines;
}

// "Today: 38.4k tokens · $0.62", for a session that has used nothing yet.
static std::string _AgentHistorySummary(const UsageHistory &history)
{
  UsageTotals totals = history.Since(UsageHistory::DateOf(std::time(nullptr)), 1);
  std::string out = "Today: " + _AgentCount(totals.Tokens()) + " tokens";
  if (!totals.currency.empty()) out += "  ·  " + _AgentCost(totals.cost, totals.currency);
  return out;
}

// The breakdown the usage popup lists, one line each.
static std::vector<std::string> _AgentUsageLines(const AcpUsage &usage, const UsageHistory &history)
{
  std::vector<std::string> lines;
  if (usage.context_used) {
    std::string line = "Context: " + _AgentCount(usage.context_used);
    if (usage.context_size) line += " of " + _AgentCount(usage.context_size);
    lines.push_back(line);
  }
  if (usage.input_tokens) lines.push_back("Input: " + _AgentCount(usage.input_tokens));
  if (usage.cached_tokens) lines.push_back("Cached: " + _AgentCount(usage.cached_tokens));
  if (usage.output_tokens) lines.push_back("Output: " + _AgentCount(usage.output_tokens));
  if (usage.thought_tokens) lines.push_back("Thinking: " + _AgentCount(usage.thought_tokens));
  if (!usage.currency.empty()) lines.push_back("Cost: " + _AgentCost(usage));
  // Across sessions and days (the per-user history file).
  std::string today = UsageHistory::DateOf(std::time(nullptr));
  if (!history.Since(today, UsageHistory::KEEP_DAYS).sessions) return lines;
  for (auto [label, days] : {std::pair{"Today", 1}, {"Last 7 days", 7}, {"Last 30 days", 30}}) {
    UsageTotals totals = history.Since(today, days);
    std::string line = std::string(label) + ": " + _AgentCount(totals.Tokens()) + " tokens";
    if (!totals.currency.empty()) line += ", " + _AgentCost(totals.cost, totals.currency) + (totals.mixed_currency ? "+" : "");
    lines.push_back(line);
  }
  return lines;
}

static std::string _AgentTruncate(UiBuilder &ui, const char *font_id, std::string_view text, F32 width)
{
  std::string line(text);
  for (char &c : line) if (c == '\n' || c == '\t') c = ' ';
  TTF_Font *font = ui.res->GetFont(font_id);
  if (!font || width <= 0) return "";
  // A little slack: drawn text can come out wider than the layout font measures.
  F32 room = width * 0.95f;
  int w = 0;
  size_t fit = 0;
  TTF_MeasureString(font, line.data(), line.size(), (int)room, &w, &fit);
  if (fit >= line.size()) return line;
  const char *ellipsis = "\xE2\x80\xA6"; // …
  int ellipsis_w = 0;
  TTF_MeasureString(font, ellipsis, strlen(ellipsis), 0, &ellipsis_w, nullptr);
  TTF_MeasureString(font, line.data(), line.size(), (int)Math::Max(room - ellipsis_w, 0.0f), &w, &fit);
  while (fit > 0 && ((U8)line[fit] & 0xC0) == 0x80) fit--;
  return line.substr(0, fit) + ellipsis;
}

// The command the prompt starts with, if it's one the agent has and takes input.
static const AcpSlashCommand *_AgentTypedCommand(AgentView &view, const AcpClient &agent)
{
  const std::string &text = view.prompt_input.buf;
  if (text.size() < 2 || text[0] != '/') return nullptr;
  size_t word_end = text.find_first_of(" \n");
  if (word_end == std::string::npos) return nullptr; // still typing the name
  std::string_view name = std::string_view(text).substr(1, word_end - 1);
  for (const auto &command : agent.commands) {
    if (command.name == name && !command.hint.empty()) return &command;
  }
  return nullptr;
}

static constexpr size_t COMMAND_POPUP_ROWS = 7;

static void _AgentPutCommandPopup(AgentView &view, RedactorWindow &window, UiBuilder &ui, const AcpClient &agent,
                                  const std::vector<size_t> &matches, F32 width)
{
  size_t shown = Math::Min(matches.size(), COMMAND_POPUP_ROWS);
  // A window over the matches that keeps the highlighted one in it.
  size_t first = view.command_selected >= shown ? view.command_selected - shown + 1 : 0;
  int clicked = -1;
  view.popup_rows.clear();

  ui.BeginColumn();
    ui.SetDims(ui.DimProp(1), ui.DimAuto());
    ui.SetColor(AGENT_CARD_BG);
    ui.SetBorder(AGENT_BORDER);
    ui.SetPadding(2, 2);
    for (size_t k = first; k < first + shown; k++) {
      const AcpSlashCommand &command = agent.commands[matches[k]];
      std::string name = "/" + command.name;
      ui.BeginRow();
        ui.SetID(TempStringBuf::Fmt("agent_cmd_%zu", k).data);
        view.popup_rows.push_back(ui.current->hash);
        ui.SetDims(ui.DimProp(1), ui.DimAuto());
        ui.SetPointerCursor();
        ui.SetPadding(6, 2);
        if (k == view.command_selected || ui.IsHovered()) ui.SetColor(AGENT_HOVER);
        if (ui.IsClicked()) clicked = (int)k;
        ui.MediaText("font.ui.bold", name, k == view.command_selected ? AGENT_LINK : AGENT_TEXT);
        F32 name_w = _AgentElementWidth(view, ui, MD_BOLD, name);
        ui.InsertGap(10, 0);
        ui.MediaText("font.ui", _AgentTruncate(ui, "font.ui", command.description, width - 26 - name_w), AGENT_DIM);
      ui.End();
    }
    if (matches.size() > shown) {
      ui.BeginRow();
        ui.SetPadding(6, 2);
        ui.MediaText("font.ui", _AgentTruncate(ui, "font.ui", TempStringBuf::Fmt("%zu more: keep typing to narrow",
                                                   matches.size() - shown).data, width - 20), AGENT_DIM);
      ui.End();
    }
  ui.End();

  if (clicked >= 0) {
    view.command_selected = (size_t)clicked;
    view.CompleteCommand(window, agent.commands[matches[clicked]], false);
  }
}

// Above this, a file goes as a link the agent reads itself.
static constexpr size_t MAX_EMBEDDED_FILE = 200 * 1024;

static std::string _AgentAbsolute(const std::string &path)
{
  std::error_code ec;
  std::filesystem::path abs = std::filesystem::absolute(path, ec);
  return ec ? path : abs.lexically_normal().string();
}

static void _AgentAttach(AgentView &view, AcpAttachment attachment)
{
  for (const auto &existing : view.attachments) {
    if (existing.path == attachment.path && existing.first_line == attachment.first_line &&
        existing.last_line == attachment.last_line) {
      return; // already there
    }
  }
  attachment.id = view.next_attachment_id++;
  view.attachments.push_back(std::move(attachment));
}

// Images agents take, by file extension; null for anything else.
static const char *_AgentImageType(const std::string &path)
{
  std::string ext = std::filesystem::path(path).extension().string();
  for (char &c : ext) c = (char)tolower((unsigned char)c);
  if (ext == ".png") return "image/png";
  if (ext == ".jpg" || ext == ".jpeg") return "image/jpeg";
  if (ext == ".gif") return "image/gif";
  if (ext == ".webp") return "image/webp";
  return nullptr;
}

// Bigger images aren't sent (the agents' own limit is about this).
static constexpr size_t MAX_IMAGE_BYTES = 5 * 1024 * 1024;

// A whole file as an attachment: the open editor's text if it has one (unsaved
// changes included), else what's on disk; too big, and it goes as a link. An
// image goes as one.
static AcpAttachment _AgentFileAttachment(RedactorApp &app, const std::string &path)
{
  AcpAttachment attachment;
  attachment.path = _AgentAbsolute(path);
  if (const char *mime = _AgentImageType(attachment.path)) {
    std::error_code ec;
    if (std::filesystem::file_size(attachment.path, ec) <= MAX_IMAGE_BYTES && !ec) {
      if (auto bytes = FS::ReadRawFileString(attachment.path)) {
        attachment.mime_type = mime;
        attachment.data = std::move(*bytes);
      }
    }
    return attachment;
  }
  std::optional<std::string> text;
  if (Editor *ed = _AgentFindEditor(app, attachment.path)) {
    text = ed->buffer.GetRange(ed->buffer.GetWholeRange());
  } else {
    std::error_code ec;
    if (std::filesystem::file_size(attachment.path, ec) <= MAX_EMBEDDED_FILE && !ec) {
      text = FS::ReadRawFileString(attachment.path);
    }
  }
  if (text && text->size() <= MAX_EMBEDDED_FILE) attachment.text = std::move(*text);
  return attachment;
}

bool AgentView::AttachFile(RedactorApp &app, const std::string &path)
{
  std::string clean = path;
  if (clean.starts_with("file://")) clean = clean.substr(7);
  while (!clean.empty() && (clean.back() == '\r' || clean.back() == '\n')) {
    clean.pop_back();
  }
  if (clean.empty()) return false;
  std::error_code ec;
  if (!std::filesystem::exists(clean, ec) || ec) return false;
  _AgentAttach(*this, _AgentFileAttachment(app, clean));
  return true;
}

bool AgentView::AddCurrentFile(RedactorWindow &window)
{
  ClaudeSelectionInfo info = GetClaudeSelectionInfo(window);
  Editor *ed = window.GetEditor();
  if (!info.has_file || !ed || !ed->file_target.is_file) return false;
  return this->AttachFile(*window.app, info.file);
}

bool AgentView::AddSelection(RedactorWindow &window)
{
  ClaudeSelectionInfo info = GetClaudeSelectionInfo(window);
  if (!info.has_file || info.text.empty()) return false;
  AcpAttachment attachment;
  attachment.path = _AgentAbsolute(info.file);
  attachment.first_line = info.start_line + 1;
  // A selection ending at the start of a line doesn't include that line.
  int last = info.end_col == 0 && info.end_line > info.start_line ? info.end_line : info.end_line + 1;
  attachment.last_line = Math::Max(last, attachment.first_line);
  attachment.text = std::move(info.text);
  _AgentAttach(*this, std::move(attachment));
  return true;
}

static void _AgentPutFilePopup(AgentView &view, RedactorWindow &window, UiBuilder &ui, const AcpClient &agent,
                               const std::vector<size_t> &matches, F32 width)
{
  size_t shown = Math::Min(matches.size(), COMMAND_POPUP_ROWS);
  size_t first = view.mention_selected >= shown ? view.mention_selected - shown + 1 : 0;
  int clicked = -1;
  view.popup_rows.clear();

  ui.BeginColumn();
    ui.SetDims(ui.DimProp(1), ui.DimAuto());
    ui.SetColor(AGENT_CARD_BG);
    ui.SetBorder(AGENT_BORDER);
    ui.SetPadding(2, 2);
    for (size_t k = first; k < first + shown; k++) {
      const std::string &path = view.mention_files[matches[k]];
      size_t slash = path.find_last_of('/');
      std::string name = slash == std::string::npos ? path : path.substr(slash + 1);
      std::string dir = slash == std::string::npos ? "" : path.substr(0, slash);
      ui.BeginRow();
        ui.SetID(TempStringBuf::Fmt("agent_file_%zu", k).data);
        view.popup_rows.push_back(ui.current->hash);
        ui.SetDims(ui.DimProp(1), ui.DimAuto());
        ui.SetPointerCursor();
        ui.SetPadding(6, 2);
        if (k == view.mention_selected || ui.IsHovered()) ui.SetColor(AGENT_HOVER);
        if (ui.IsClicked()) clicked = (int)k;
        ui.MediaText("font.ui.bold", name, k == view.mention_selected ? AGENT_LINK : AGENT_TEXT);
        if (!dir.empty()) {
          ui.InsertGap(10, 0);
          ui.MediaText("font.ui", _AgentTruncate(ui, "font.ui", dir, width - 26 - _AgentElementWidth(view, ui, MD_BOLD, name)),
                       AGENT_DIM);
        }
      ui.End();
    }
    if (matches.size() > shown) {
      ui.BeginRow();
        ui.SetPadding(6, 2);
        ui.MediaText("font.ui", _AgentTruncate(ui, "font.ui", TempStringBuf::Fmt("%zu%s more: keep typing to narrow",
                     matches.size() - shown, matches.size() >= 50 ? "+" : "").data, width - 20), AGENT_DIM);
      ui.End();
    }
  ui.End();

  if (clicked >= 0) {
    view.mention_selected = (size_t)clicked;
    view.CompleteMention(window, agent, view.mention_files[matches[clicked]]);
  }
}

bool AgentView::Submit(RedactorWindow &window)
{
  if (!this->client) StartAgent(window);
  const std::string &text = this->prompt_input.buf;
  if (text.find_first_not_of(" \t\n") == std::string::npos && this->attachments.empty()) return false;
  if (!this->client->SendPrompt(text, this->attachments)) return false;
  this->attachments.clear();
  this->recovery_note.clear();
  if (this->history.empty() || this->history.back() != text) this->history.push_back(text);
  this->history_pos = -1;
  this->history_draft.clear();
  this->prompt_input.SetText("");
  this->follow = true;
  return true;
}

// The word the cursor is in, if it starts with "@": [start, end) of the
// prompt text, and what's typed after the "@" up to the cursor.
struct _AgentMentionWord
{
  size_t start, end;
  std::string query;
};

static std::optional<_AgentMentionWord> _AgentMentionAtCursor(const TextArea &input)
{
  const std::string &text = input.buf;
  size_t cursor = Math::Min(input.cursor, text.size());
  auto space = [](char c) { return c == ' ' || c == '\n' || c == '\t'; };
  size_t start = cursor;
  while (start > 0 && !space(text[start - 1])) start--;
  if (start >= text.size() || text[start] != '@') return std::nullopt;
  size_t end = cursor;
  while (end < text.size() && !space(text[end])) end++;
  return _AgentMentionWord{start, end, text.substr(start + 1, cursor - start - 1)};
}

static constexpr size_t MAX_MENTION_FILES = 20000;

// The project's files, relative to `root`: the file tree's when it shows that
// folder, else a scan of it that skips the editor's excluded folders.
static std::vector<std::string> _AgentProjectFiles(RedactorWindow &window, const std::string &root)
{
  std::vector<std::string> files;
  std::error_code ec;
  auto relative = [&](const std::filesystem::path &path) {
    return std::filesystem::relative(path, root, ec).generic_string();
  };
  if (window.file_tree.has_value() && window.file_tree->GetRoot() &&
      std::filesystem::equivalent(window.file_tree->GetRoot()->path, root, ec)) {
    for (const auto &node : window.file_tree->nodes) {
      if (!node.is_directory && !node.is_ignored) files.push_back(relative(node.path));
    }
    return files;
  }
  const auto &exclude = window.app->config.editor.file_exclude;
  std::filesystem::recursive_directory_iterator it(root, std::filesystem::directory_options::skip_permission_denied, ec);
  for (; !ec && it != std::filesystem::recursive_directory_iterator(); it.increment(ec)) {
    std::string name = it->path().filename().string();
    if (it->is_directory(ec)) {
      if (std::find(exclude.begin(), exclude.end(), name) != exclude.end() || (!name.empty() && name[0] == '.')) {
        it.disable_recursion_pending();
      }
      continue;
    }
    files.push_back(relative(it->path()));
    if (files.size() >= MAX_MENTION_FILES) break;
  }
  return files;
}

std::vector<size_t> AgentView::MentionMatches(RedactorWindow &window, const AcpClient &agent)
{
  std::optional<_AgentMentionWord> word = _AgentMentionAtCursor(this->prompt_input);
  if (!this->prompt_input.focused || !word || this->prompt_input.buf == this->mention_dismissed) {
    this->mention_open = false;
    return {};
  }
  if (!this->mention_open) {
    this->mention_files = _AgentProjectFiles(window, agent.cwd);
    this->mention_open = true;
  }
  if (word->query != this->mention_query) {
    this->mention_query = word->query;
    this->mention_selected = 0;
  }
  std::vector<std::string_view> views(this->mention_files.begin(), this->mention_files.end());
  std::vector<size_t> matches = RankPaths(views, word->query, 50);
  if (this->mention_selected >= matches.size()) this->mention_selected = 0;
  return matches;
}

void AgentView::CompleteMention(RedactorWindow &window, const AcpClient &agent, const std::string &rel_path)
{
  std::optional<_AgentMentionWord> word = _AgentMentionAtCursor(this->prompt_input);
  if (!word) return;
  std::string text = this->prompt_input.buf;
  std::string mention = "@" + rel_path + " ";
  text.replace(word->start, word->end - word->start, mention);
  this->prompt_input.SetText(text);
  this->prompt_input.cursor = word->start + mention.size();
  this->mention_open = false;
  _AgentAttach(*this, _AgentFileAttachment(*window.app, (std::filesystem::path(agent.cwd) / rel_path).string()));
}

bool AgentView::KeepsPromptFocus(U64 hovered_hash) const
{
  return hovered_hash != 0 &&
         std::find(this->popup_rows.begin(), this->popup_rows.end(), hovered_hash) != this->popup_rows.end();
}

std::vector<size_t> AgentView::CommandMatches(const AcpClient &agent)
{
  const std::string &text = this->prompt_input.buf;
  if (!this->prompt_input.focused || agent.commands.empty() || text.empty() || text[0] != '/' ||
      text == this->command_dismissed) {
    return {};
  }
  size_t word_end = text.find_first_of(" \n");
  if (word_end == std::string::npos) word_end = text.size();
  if (this->prompt_input.cursor > word_end) return {}; // typing the command's input now
  std::string query = text.substr(1, word_end - 1);
  if (query != this->command_query) {
    this->command_query = query;
    this->command_selected = 0;
  }
  std::vector<size_t> matches = AcpMatchCommands(agent.commands, query);
  if (this->command_selected >= matches.size()) this->command_selected = 0;
  return matches;
}

void AgentView::CompleteCommand(RedactorWindow &window, const AcpSlashCommand &command, bool send)
{
  const std::string &text = this->prompt_input.buf;
  size_t word_end = text.find_first_of(" \n");
  std::string rest = word_end == std::string::npos ? "" : text.substr(word_end);
  std::string word = "/" + command.name;
  if (send && command.hint.empty() && rest.find_first_not_of(" \n") == std::string::npos) {
    this->prompt_input.SetText(word);
    this->Submit(window);
    return;
  }
  this->prompt_input.SetText(word + (rest.empty() ? " " : rest));
  this->prompt_input.cursor = word.size() + 1; // after the space, where the input goes
}

// A copy offered to the clipboard as HTML (for a rich text editor, which keeps
// the styles) and as plain text (for everything else).
struct ClipboardCopy
{
  std::string plain;
  std::string html;
};

static const void *_ClipboardBytes(void *userdata, const char *mime_type, size_t *size)
{
  auto *copy = (ClipboardCopy *)userdata;
  const std::string &text = std::string_view(mime_type).starts_with("text/html") ? copy->html : copy->plain;
  *size = text.size();
  return text.data();
}

static void _ClipboardFree(void *userdata)
{
  Box<ClipboardCopy> owner((ClipboardCopy *)userdata); // freed with it
}

static void _CopyRich(std::string plain, std::string html)
{
  static const char *mime_types[] = {"text/html", "text/plain;charset=utf-8", "text/plain"};
  Box<ClipboardCopy> copy = Box<ClipboardCopy>::Make(ClipboardCopy{std::move(plain), std::move(html)});
  SDL_SetClipboardData(_ClipboardBytes, _ClipboardFree, copy.Release(), mime_types, 3);
}

bool AgentView::HandleSelection(RedactorWindow &window, SDL_Event &event)
{
  switch (event.type) {
  case SDL_EVENT_MOUSE_BUTTON_DOWN: {
    if (event.button.button != SDL_BUTTON_LEFT) return false;
    // A press starts a selection in the reply under it, and clears any other.
    Vector2f at = {event.button.x, event.button.y};
    this->selection_key = 0;
    this->text_selection = {};
    this->selecting = false;
    for (const auto &reply : this->markdown.cache) {
      std::optional<MdPos> pos = this->markdown.PositionAt(window.focus, window.res.pack, reply.first, at, false);
      if (!pos) continue;
      this->selection_key = reply.first;
      this->text_selection.anchor = this->text_selection.cursor = *pos;
      this->selecting = true;
      break;
    }
    return false;
  }
  case SDL_EVENT_MOUSE_MOTION:
    if (this->selecting) {
      Vector2f at = {event.motion.x, event.motion.y};
      if (std::optional<MdPos> pos = this->markdown.PositionAt(window.focus, window.res.pack, this->selection_key, at, true)) {
        this->text_selection.cursor = *pos;
      }
    }
    return false;
  case SDL_EVENT_MOUSE_BUTTON_UP:
    this->selecting = false;
    return false;
  case SDL_EVENT_KEY_DOWN:
    if (event.key.key == SDLK_C && (event.key.mod & SDL_KMOD_CTRL) && !this->prompt_input.focused &&
        !this->text_selection.empty()) {
      _CopyRich(this->markdown.SelectedText(this->selection_key, this->text_selection),
                this->markdown.SelectedHtml(this->selection_key, this->text_selection));
      return true;
    }
    return false;
  default:
    return false;
  }
}

bool AgentView::HandleEvent(RedactorWindow &window, SDL_Event &event)
{
  if (this->HandleSelection(window, event)) return true;
  if (this->find_open && this->find_input.focused && this->find_input.HandleEvent(event)) return true;
  if (!this->prompt_input.focused) return false;

  // event.key.mod, not SDL_GetModState(): the keys held when it was pressed.
  bool key_down = event.type == SDL_EVENT_KEY_DOWN;
  bool shift = key_down && (event.key.mod & SDL_KMOD_SHIFT);
  bool plain = key_down && (event.key.mod & (SDL_KMOD_SHIFT | SDL_KMOD_CTRL | SDL_KMOD_ALT | SDL_KMOD_GUI)) == 0;
  // The command popup takes the keys that move through and pick from it.
  if (key_down && this->client) {
    AcpClient &agent = *this->client;
    std::vector<size_t> matches = this->CommandMatches(agent);
    if (!matches.empty()) {
      SDL_Keycode key = event.key.key;
      size_t count = matches.size();
      if (key == SDLK_UP) {
        this->command_selected = (this->command_selected + count - 1) % count;
        return true;
      }
      if (key == SDLK_DOWN) {
        this->command_selected = (this->command_selected + 1) % count;
        return true;
      }
      bool enter = (key == SDLK_RETURN || key == SDLK_KP_ENTER) && !shift;
      if (key == SDLK_TAB || enter) {
        this->CompleteCommand(window, agent.commands[matches[this->command_selected]], enter);
        return true;
      }
      if (key == SDLK_ESCAPE) {
        this->command_dismissed = this->prompt_input.buf;
        return true;
      }
    }

    // The same for the "@" file popup.
    std::vector<size_t> files = this->MentionMatches(window, agent);
    if (!files.empty()) {
      SDL_Keycode key = event.key.key;
      size_t count = files.size();
      if (key == SDLK_UP) {
        this->mention_selected = (this->mention_selected + count - 1) % count;
        return true;
      }
      if (key == SDLK_DOWN) {
        this->mention_selected = (this->mention_selected + 1) % count;
        return true;
      }
      if (key == SDLK_TAB || ((key == SDLK_RETURN || key == SDLK_KP_ENTER) && !shift)) {
        this->CompleteMention(window, agent, this->mention_files[files[this->mention_selected]]);
        return true;
      }
      if (key == SDLK_ESCAPE) {
        this->mention_dismissed = this->prompt_input.buf;
        return true;
      }
    }
  }

  if (key_down) {
    SDL_Keycode key = event.key.key;
    if ((key == SDLK_RETURN || key == SDLK_KP_ENTER) && !shift) {
      this->Submit(window);
      return true;
    }
    if (key == SDLK_ESCAPE) {
      if (this->client && this->client->IsBusy()) {
        this->client->Cancel();
      } else {
        this->prompt_input.focused = false;
      }
      return true;
    }
  }

  // Ctrl+V with an image on the clipboard: attach the image.
  if (key_down && event.key.key == SDLK_V && (event.key.mod & (SDL_KMOD_CTRL | SDL_KMOD_GUI))) {
    for (const char *mime : {"image/png", "image/jpeg", "image/gif", "image/webp"}) {
      if (!SDL_HasClipboardData(mime)) continue;
      size_t size = 0;
      void *bytes = SDL_GetClipboardData(mime, &size);
      if (bytes && size > 0 && size <= MAX_IMAGE_BYTES) {
        AcpAttachment image;
        image.name = "Pasted image";
        image.mime_type = mime;
        image.data.assign((const char *)bytes, size);
        image.id = this->next_attachment_id++;

        const char *ext = ".png";
        if (strcmp(mime, "image/jpeg") == 0) ext = ".jpg";
        else if (strcmp(mime, "image/gif") == 0) ext = ".gif";
        else if (strcmp(mime, "image/webp") == 0) ext = ".webp";

        std::error_code ec;
        auto tmp_dir = std::filesystem::temp_directory_path(ec);
        if (!ec) {
          auto saved_path = tmp_dir / TempStringBuf::Fmt("redactor_pasted_%llu%s",
            (unsigned long long)std::chrono::system_clock::now().time_since_epoch().count(), ext).data;
          if (FS::WriteRawFile(saved_path.string(), {(const U8 *)bytes, size})) {
            image.path = saved_path.string();
          }
        }

        this->attachments.push_back(std::move(image));
        SDL_free(bytes);
        return true;
      }
      SDL_free(bytes);
    }

    // If clipboard has text that is an image file path or file:// URL, attach the image
    if (SDL_HasClipboardText()) {
      char *clip_text = SDL_GetClipboardText();
      if (clip_text) {
        std::string path(clip_text);
        SDL_free(clip_text);
        if (path.starts_with("file://")) path = path.substr(7);
        while (!path.empty() && (path.back() == '\r' || path.back() == '\n' || path.back() == ' ')) path.pop_back();
        while (!path.empty() && path.front() == ' ') path.erase(path.begin());
        std::error_code ec;
        if (!path.empty() && std::filesystem::is_regular_file(path, ec) && _AgentImageType(path)) {
          if (this->AttachFile(*window.app, path)) {
            return true;
          }
        }
      }
    }
  }

  if (this->prompt_input.HandleEvent(event)) return true;

  // Up past the first line / Down past the last: through sent prompts.
  if (plain && !this->history.empty()) {
    if (event.key.key == SDLK_UP && this->history_pos != 0) {
      if (this->history_pos < 0) {
        this->history_draft = this->prompt_input.buf;
        this->history_pos = (int)this->history.size();
      }
      this->history_pos--;
      this->prompt_input.SetText(this->history[this->history_pos]);
      return true;
    }
    if (event.key.key == SDLK_DOWN && this->history_pos >= 0) {
      this->history_pos++;
      if (this->history_pos >= (int)this->history.size()) {
        this->history_pos = -1;
        this->prompt_input.SetText(this->history_draft);
      } else {
        this->prompt_input.SetText(this->history[this->history_pos]);
      }
      return true;
    }
  }
  return false;
}

void AgentView::Draw(RedactorWindow &window, UiBuilder &ui)
{
  RedactorApp &app = *window.app;
  if (!this->client) StartAgent(window);
  if (this->client->state == AcpState::READY) {
    this->auto_restarts = 0;
    if (!this->resume_session.empty()) {
      // Refused when the agent can't load sessions; then the new one starts empty.
      bool reopened = this->client->LoadSession(std::exchange(this->resume_session, std::string()));
      this->recovery_note = reopened
        ? "The agent exited and restarted. Reopened the earlier session."
        : "The agent exited and restarted. It can't reopen sessions, so this one starts empty.";
    }
  }
  if (this->client->state == AcpState::EXITED && this->auto_restarts < MAX_AUTO_RESTARTS) {
    this->auto_restarts++;
    this->resume_session = this->client->session_id;
    StartAgent(window);
    return; // the client was replaced; draw it next frame
  }
  AcpClient &agent = *this->client;
  this->finished_unseen = false;
  if (this->cache_owner != &agent) {
    this->wrap_cache.clear();
    this->markdown.cache.clear();
    this->expanded.clear();
    this->cache_owner = &agent;
  }

  // Room for text inside the panel's padding and the cards' own.
  F32 width = window.layout.sidebar_width - 44;

  ui.SetPadding(10, 8);

  // Header: which agent (a picker), its settings (one picker each), new session.
  std::vector<AgentChoice> choices = AgentChoices(app.config);
  // The rarely used pickers live behind "More"; a row there opens the picker.
  struct MoreEntry
  {
    const char *label;
    int picker;
  };
  std::vector<MoreEntry> more_entries;
  more_entries.push_back({"Templates", PICKER_TEMPLATES});
  more_entries.push_back({"Context", PICKER_CONTEXT});
  if (this->choice == "Claude Code") more_entries.push_back({"Config", PICKER_CONFIG});
  if (!agent.permission_rules.empty() || !agent.auto_decisions.empty()) more_entries.push_back({"Rules", PICKER_RULES});
  ui.BeginColumn();
    ui.SetDims(ui.DimProp(1), ui.DimAuto());
    ui.BeginColumn();
      ui.SetDims(ui.DimProp(1), ui.DimAuto());
      ui.BeginRow();
        ui.SetID("agent_choice");
        ui.SetPointerCursor();
        if (ui.IsHovered()) ui.SetColor(AGENT_HOVER);
        if (ui.IsClicked()) {
          this->open_picker = this->open_picker == PICKER_AGENT ? PICKER_NONE : PICKER_AGENT;
        }
        std::string name = this->choice;
        if (!agent.agent_name.empty() && agent.agent_name != name) name += " (" + agent.agent_name + ")";
        ui.MediaText("font.ui", name + "  v", AGENT_TEXT);
      ui.End();
      for (size_t i = 0; i < agent.config_options.size(); i++) {
        const AcpConfigOption &option = agent.config_options[i];
        ui.BeginRow();
          ui.SetID(TempStringBuf::Fmt("agent_option_%zu", i).data);
          ui.SetDims(ui.DimProp(1), ui.DimAuto());
          ui.SetPointerCursor();
          if (ui.IsHovered()) ui.SetColor(AGENT_HOVER);
          if (ui.IsClicked()) {
            this->open_picker = this->open_picker == (int)i ? PICKER_NONE : (int)i;
          }
          ui.MediaText("font.ui", option.name + ": ", AGENT_DIM);
          ui.MediaText("font.ui", option.ValueName() + "  v", AGENT_LINK);
        ui.End();
      }
    ui.End();
    // Buttons under the name, wrapped onto more rows when the panel is narrow.
    struct HeaderButton
    {
      std::string label;
      const char *id;
      Rgba color;
      std::function<void()> on_click;
    };
    std::vector<HeaderButton> buttons;
    bool restart = false;
    auto toggle_picker = [this](int picker) { this->open_picker = this->open_picker == picker ? PICKER_NONE : picker; };
    if (agent.can_list_sessions && agent.can_load_sessions) {
      // Reopening a session replaces the transcript, so not mid-turn.
      bool idle = agent.state == AcpState::READY;
      buttons.push_back({"History", "agent_history", idle ? AGENT_TEXT : AGENT_DIM, [this, &agent, idle, toggle_picker]() {
        if (!idle) return;
        toggle_picker(PICKER_SESSIONS);
        if (this->open_picker == PICKER_SESSIONS) {
          this->sessions_shown = SESSIONS_PAGE;
          agent.ListSessions();
        }
      }});
    }
    buttons.push_back({"Find", "agent_find", this->find_open ? AGENT_LINK : AGENT_TEXT, [this]() {
      this->find_open = !this->find_open;
      this->find_input = TextInput{};
      this->find_input.focused = this->find_open;
      this->prompt_input.focused = !this->find_open;
    }});
    // Summarizes the context in place: the transcript stays, so not mid-turn.
    bool offers_compact = std::any_of(agent.commands.begin(), agent.commands.end(),
                                      [](const AcpSlashCommand &command) { return command.name == "compact"; });
    if (offers_compact && agent.state == AcpState::READY) {
      buttons.push_back({"Compact", "agent_compact", AGENT_TEXT, [&agent]() { agent.SendPrompt("/compact"); }});
    }
    // Empties the context: the transcript goes, so not mid-turn either.
    bool offers_clear = std::any_of(agent.commands.begin(), agent.commands.end(),
                                    [](const AcpSlashCommand &command) { return command.name == "clear"; });
    if (offers_clear && agent.state == AcpState::READY) {
      buttons.push_back({"Clear", "agent_clear", AGENT_TEXT, [this, &agent]() {
        agent.SendPrompt("/clear");
        this->expanded.clear();
        this->follow = true;
      }});
    }
    // Stays in the header while there are errors to see (red), else it has nothing to show.
    if (!this->error_log.empty()) {
      buttons.push_back({"Log", "agent_error_log", this->open_picker == PICKER_ERRORS ? AGENT_LINK : AGENT_ERROR,
                         [toggle_picker]() { toggle_picker(PICKER_ERRORS); }});
    }
    buttons.push_back({"New", "agent_new", AGENT_TEXT, [&restart]() { restart = true; }});
    // Lit while it or one of the pickers it opens is showing.
    bool more_active = this->open_picker == PICKER_MORE;
    for (const MoreEntry &entry : more_entries) more_active = more_active || this->open_picker == entry.picker;
    buttons.push_back({"More", "agent_more", more_active ? AGENT_LINK : AGENT_TEXT,
                       [toggle_picker]() { toggle_picker(PICKER_MORE); }});

    // Each button is its label, the button's padding and border, and the gap after it.
    constexpr F32 BUTTON_EXTRA = 16 + 2 + 6;
    TTF_Font *button_font = ui.res->GetFont("font.ui");
    F32 row_width = 0;
    bool row_open = false;
    int rows = 0;
    for (const HeaderButton &button : buttons) {
      int label_w = 0;
      if (button_font) TTF_MeasureString(button_font, button.label.data(), button.label.size(), 0, &label_w, nullptr);
      F32 button_w = label_w + BUTTON_EXTRA;
      if (row_open && row_width + button_w > width) {
        ui.End();
        row_open = false;
      }
      if (!row_open) {
        if (rows > 0) ui.InsertGap(0, 4);
        ui.BeginRow();
          ui.SetDims(ui.DimProp(1), ui.DimAuto());
        row_open = true;
        rows++;
        row_width = 0;
      }
      if (_AgentButton(ui, button.label, button.id, button.color)) button.on_click();
      ui.InsertGap(6, 0);
      row_width += button_w;
    }
    if (row_open) ui.End();
  ui.End();
  if (restart) {
    StartAgent(window);
    return; // the client was replaced; draw it next frame
  }

  // The open picker's choices.
  std::vector<std::string> picker_names;
  int picker_current = -1;
  if (this->open_picker == PICKER_AGENT) {
    for (size_t i = 0; i < choices.size(); i++) {
      picker_names.push_back(choices[i].name);
      if (choices[i].name == this->choice) picker_current = (int)i;
    }
  } else if (this->open_picker == PICKER_SESSIONS) {
    size_t shown = Math::Min(this->sessions_shown, agent.sessions.size());
    for (size_t i = 0; i < shown; i++) {
      const AcpSessionInfo &session = agent.sessions[i];
      std::string title = session.title.empty() ? "Untitled" : session.title;
      std::string when = _AgentTimeAgo(session.updated_at);
      if (!when.empty()) when = "  \xC2\xB7  " + when; // ·
      // Shorten the title, not the time after it.
      F32 when_w = _AgentElementWidth(*this, ui, MD_PLAIN, when);
      picker_names.push_back(_AgentTruncate(ui, "font.ui", title, width - 24 - when_w) + when);
      if (session.id == agent.session_id) picker_current = (int)i;
    }
    // Not choices: shown so the list doesn't just flash shut.
    if (picker_names.empty()) {
      picker_names.push_back(agent.sessions_loading ? "Loading..." : "No earlier sessions in this folder");
    } else if (agent.sessions_loading) {
      picker_names.push_back("Loading...");
    } else if (agent.sessions.size() > shown || !agent.sessions_next_cursor.empty()) {
      picker_names.push_back("Show more");
    }
  } else if (this->open_picker == PICKER_CONFIG) {
    for (const auto &file : _AgentConfigFiles(agent.cwd)) {
      std::error_code ec;
      picker_names.push_back(std::string(file.label) + (std::filesystem::exists(file.path, ec) ? "" : " (new)"));
    }
    for (const auto &entry : _AgentConfigEntries(agent.cwd)) {
      picker_names.push_back(_AgentTruncate(ui, "font.ui", _AgentConfigEntryLabel(entry), width - 24));
    }
  } else if (this->open_picker == PICKER_RULES) {
    // Rules first (a pick edits one), then what this session's rules answered.
    for (const auto &rule : agent.permission_rules) {
      picker_names.push_back(_AgentTruncate(ui, "font.ui", "Edit: " + rule.Describe(), width - 24));
    }
    for (const auto &decision : agent.auto_decisions) {
      picker_names.push_back(_AgentTruncate(ui, "font.ui", std::string(decision.allow ? "Auto-allowed: " : "Auto-rejected: ") + decision.title, width - 24));
    }
    if (picker_names.empty()) this->open_picker = PICKER_NONE;
  } else if (this->open_picker == PICKER_RULE_EDIT) {
    // Row 0 names the rule (not a choice); each action saves at once.
    if (this->rule_edit >= agent.permission_rules.size()) {
      this->open_picker = PICKER_NONE;
    } else {
      const AcpPermissionRule &rule = agent.permission_rules[this->rule_edit];
      picker_names.push_back(_AgentTruncate(ui, "font.ui", rule.Describe(), width - 24));
      picker_names.push_back(rule.allow ? "Change to: always reject" : "Change to: always allow");
      if (!rule.command.empty()) picker_names.push_back("Widen to every " + rule.kind + " call");
      picker_names.push_back("Remove rule");
      picker_names.push_back("Back");
    }
  } else if (this->open_picker == PICKER_TEMPLATES) {
    for (const std::string &text : app.config.agent_templates) {
      std::string first_line = text.substr(0, text.find('\n'));
      picker_names.push_back(_AgentTruncate(ui, "font.ui", first_line, width - 24));
    }
    picker_names.push_back("Save current prompt as a template");
  } else if (this->open_picker == PICKER_MORE) {
    for (const MoreEntry &entry : more_entries) picker_names.push_back(entry.label);
  } else if (this->open_picker == PICKER_USAGE) {
    picker_names = _AgentUsageLines(agent.usage, agent.usage_history);
    if (picker_names.empty()) this->open_picker = PICKER_NONE;
  } else if (this->open_picker == PICKER_CONTEXT) {
    for (const std::string &line : _AgentContextLines(agent)) {
      picker_names.push_back(_AgentTruncate(ui, "font.ui", line, width - 24));
    }
  } else if (this->open_picker == PICKER_ERRORS) {
    for (const std::string &line : this->error_log) {
      picker_names.push_back(_AgentTruncate(ui, "font.ui", line, width - 24));
    }
    if (picker_names.empty()) {
      this->open_picker = PICKER_NONE;
    } else {
      picker_names.push_back("Clear log");
    }
  } else if (this->open_picker >= 0 && this->open_picker < (int)agent.config_options.size()) {
    const AcpConfigOption &option = agent.config_options[this->open_picker];
    for (size_t i = 0; i < option.options.size(); i++) {
      const AcpSelectOption &opt = option.options[i];
      picker_names.push_back(opt.name.empty() ? opt.value : opt.name);
      if (opt.value == option.value) picker_current = (int)i;
    }
  } else {
    this->open_picker = PICKER_NONE;
  }
  if (!picker_names.empty()) {
    int picked = -1;
    ui.InsertGap(0, 4);
    // A fixed-height box around a proportional scroll column: layout clamps a
    // fixed-height element's content to its height, so it couldn't scroll.
    ui.BeginColumn();
      ui.SetDims(ui.DimProp(1), ui.DimPx(Math::Min(240.0f, 32.0f * picker_names.size() + 8)));
      ui.SetColor(AGENT_CARD_BG);
      ui.SetBorder(AGENT_BORDER);
      ui.SetPadding(2, 2);
    ui.BeginColumn();
      ui.SetID("agent_picker");
      ui.SetDims(ui.DimProp(1), ui.DimProp(1));
      ui.SetOverflow(UiOverflow::CLIP, UiOverflow::SCROLL);
      ui.SetInteractive(false);
      for (size_t i = 0; i < picker_names.size(); i++) {
        ui.BeginRow();
          ui.SetID(TempStringBuf::Fmt("agent_pick_%zu", i).data);
          ui.SetDims(ui.DimProp(1), ui.DimAuto());
          ui.SetPointerCursor();
          ui.SetPadding(6, 2);
          bool current = (int)i == picker_current;
          if (ui.IsHovered() || current) ui.SetColor(AGENT_HOVER);
          if (ui.IsClicked()) picked = (int)i;
          ui.MediaText("font.ui", _AgentTruncate(ui, "font.ui", picker_names[i], width - 16),
                       current ? AGENT_LINK : AGENT_TEXT);
        ui.End();
      }
    ui.End();
    ui.End();

    if (picked >= 0) {
      int picker = this->open_picker;
      this->open_picker = PICKER_NONE;
      if (picker == PICKER_AGENT) {
        if (picked != picker_current) {
          StartAgent(window, choices[picked].name);
          return; // the client was replaced; draw it next frame
        }
      } else if (picker == PICKER_MORE) {
        if ((size_t)picked < more_entries.size()) this->open_picker = more_entries[picked].picker;
      } else if (picker == PICKER_SESSIONS) {
        size_t shown = Math::Min(this->sessions_shown, agent.sessions.size());
        if ((size_t)picked == shown && shown > 0) {
          // "Show more" (or "Loading..."): another page, the list stays open.
          this->open_picker = PICKER_SESSIONS;
          if (!agent.sessions_loading) {
            this->sessions_shown += SESSIONS_PAGE;
            if (this->sessions_shown > agent.sessions.size()) agent.ListSessions(true);
          }
        } else if ((size_t)picked < shown && agent.LoadSession(agent.sessions[picked].id)) {
          // A different conversation: per-entry state no longer applies.
          this->expanded.clear();
          this->follow = true;
        }
      } else if (picker == PICKER_CONFIG) {
        std::vector<_AgentConfigFile> files = _AgentConfigFiles(agent.cwd);
        if ((size_t)picked < files.size()) {
          const _AgentConfigFile &file = files[picked];
          std::error_code ec;
          if (!std::filesystem::exists(file.path, ec)) {
            std::filesystem::create_directories(std::filesystem::path(file.path).parent_path(), ec);
            FS::WriteRawFile(file.path, {(const U8 *)file.stub, strlen(file.stub)});
          }
          TryOpenFile(window, file.path);
        } else if (std::vector<ClaudeConfigEntry> entries = _AgentConfigEntries(agent.cwd); (size_t)picked - files.size() < entries.size()) {
          const ClaudeConfigEntry &entry = entries[(size_t)picked - files.size()];
          _AgentOpenLocation(window, {entry.path, entry.line + 1});
        }
      } else if (picker == PICKER_TEMPLATES) {
        const std::vector<std::string> &templates = app.config.agent_templates;
        if ((size_t)picked < templates.size()) {
          this->prompt_input.SetText(templates[picked]);
          this->prompt_input.focused = true;
        } else if (!this->prompt_input.buf.empty()) {
          app.config.agent_templates.push_back(this->prompt_input.buf);
          app.SaveConfig();
        }
      } else if (picker == PICKER_RULES) {
        if ((size_t)picked < agent.permission_rules.size()) {
          this->rule_edit = picked;
          this->open_picker = PICKER_RULE_EDIT;
        } else {
          this->open_picker = PICKER_RULES;
        }
      } else if (picker == PICKER_RULE_EDIT) {
        if (this->rule_edit < agent.permission_rules.size()) {
          AcpPermissionRule rule = agent.permission_rules[this->rule_edit];
          bool can_widen = !rule.command.empty();
          int remove_row = can_widen ? 3 : 2;
          this->open_picker = PICKER_RULE_EDIT;
          if (picked == 0) {
            // the rule's name: nothing to do
          } else if (picked == 1) {
            rule.allow = !rule.allow;
            agent.UpdatePermissionRule(this->rule_edit, rule);
          } else if (can_widen && picked == 2) {
            rule.command.clear();
            agent.UpdatePermissionRule(this->rule_edit, rule);
          } else if (picked == remove_row) {
            agent.RemovePermissionRule(this->rule_edit);
            this->open_picker = PICKER_RULES;
          } else {
            this->open_picker = PICKER_RULES;
          }
        } else {
          this->open_picker = PICKER_RULES;
        }
      } else if (picker == PICKER_ERRORS) {
        if ((size_t)picked == this->error_log.size()) this->error_log.clear();
        else this->open_picker = PICKER_ERRORS; // a line: nothing to do, keep the list open
      } else if (picker != PICKER_USAGE && picker != PICKER_CONTEXT) {
        agent.SetConfigOption(picker, agent.config_options[picker].options[picked].value);
      }
    }
  }

  // Find bar: the filter, how many entries match, and a copy of the whole transcript.
  std::string needle = this->find_open ? _AgentLower(this->find_input.buf) : std::string();
  if (this->find_open) {
    size_t found = 0;
    if (!needle.empty()) {
      for (const AcpEntry &entry : agent.entries) {
        if (_AgentLower(_AgentEntrySearchText(entry)).find(needle) != std::string::npos) found++;
      }
    }
    ui.InsertGap(0, 6);
    ui.BeginColumn();
      ui.SetDims(ui.DimProp(1), ui.DimAuto());
      if (this->find_input.Render(ui, "Find in transcript")) this->prompt_input.focused = false;
      ui.BeginRow();
        ui.SetDims(ui.DimProp(1), ui.DimAuto());
        // Always some text here, so the button stays on this row when nothing is searched.
        ui.MediaText("font.ui", needle.empty() ? std::string(" ") : found == 0 ? "No matches" : std::to_string(found) + " matching", AGENT_DIM);
        if (!needle.empty()) ui.InsertGap(6, 0);
        if (_AgentButton(ui, "Copy transcript", "agent_copy_transcript", AGENT_LINK)) {
          SDL_SetClipboardText(_AgentTranscriptText(agent).c_str());
        }
      ui.End();
    ui.End();
  }

  if (!this->recovery_note.empty()) {
    ui.InsertGap(0, 6);
    ui.BeginColumn();
      ui.SetDims(ui.DimProp(1), ui.DimAuto());
      ui.SetPadding(8, 4);
      ui.SetColor(AGENT_CARD_BG);
      _AgentPutLines(ui, _AgentLines(*this, ui, (U64)-4000, this->recovery_note, width - 16), AGENT_DIM);
    ui.End();
  }

  ui.InsertGap(0, 8);

  // Transcript.
  ui.BeginColumn();
    ui.SetID("agent_transcript");
    ui.SetDims(ui.DimProp(1), ui.DimProp(1));
    ui.SetOverflow(UiOverflow::CLIP, UiOverflow::SCROLL);
    ui.SetInteractive(false);
    if (FocusElement *el = window.focus.Get(ui.current->hash)) {
      // Scrolled to the bottom as of the last layout (or told to follow):
      // stay there as output grows. Layout clamps -1e9 to the bottom.
      if (this->follow || -el->scroll.y >= el->scroll_max.y - 4) {
        el->scroll.y = -1e9f;
      }
      this->follow = false;
    }

    if (agent.entries.empty() && agent.state != AcpState::FAILED) {
      const char *hint = agent.state == AcpState::READY || !agent.queued_prompt.empty()
        ? "Ask the agent to explain, change or write code in this project."
        : "Starting the agent...";
      _AgentPutLines(ui, _AgentLines(*this, ui, (U64)-100, hint, width), AGENT_DIM);
    }

    std::string retry_text; // sent after the loop, like the rewind
    size_t rewind_to = (size_t)-1; // applied after the loop: it adds a notice to the entries being drawn
    for (size_t i = 0; i < agent.entries.size(); i++) {
      const AcpEntry &entry = agent.entries[i];
      if (!needle.empty() && _AgentLower(_AgentEntrySearchText(entry)).find(needle) == std::string::npos) continue;
      if (i > 0) ui.InsertGap(0, 8);
      switch (entry.kind) {
      case AcpEntryKind::USER: {
        ui.BeginColumn();
          ui.SetDims(ui.DimProp(1), ui.DimAuto());
          ui.SetPadding(8, 6);
          ui.SetColor(AGENT_USER_BG);
          _AgentPutLines(ui, _AgentLines(*this, ui, i * 8, entry.text, width - 16), AGENT_TEXT);
          const std::string &typed = entry.prompt.empty() ? entry.text : entry.prompt;
          bool last_user = true;
          for (size_t j = i + 1; j < agent.entries.size(); j++) last_user = last_user && agent.entries[j].kind != AcpEntryKind::USER;
          bool idle = agent.state == AcpState::READY;
          std::string action = last_user && idle ? _AgentMessageActions(ui, i, {"Copy", "Edit", "Retry"})
                                                 : _AgentMessageActions(ui, i, {"Copy", "Edit"});
          if (action == "Copy") SDL_SetClipboardText(typed.c_str());
          else if (action == "Edit") { this->prompt_input.SetText(typed); this->prompt_input.cursor = typed.size(); }
          else if (action == "Retry") retry_text = typed;
          // Restore the files this prompt's edits changed (and those after it).
          const AcpCheckpoint *checkpoint = agent.CheckpointForEntry(i);
          if (checkpoint && !checkpoint->files.empty() && agent.state == AcpState::READY) {
            ui.InsertGap(0, 4);
            if (_AgentButton(ui, TempStringBuf::Fmt("Rewind files (%zu)", checkpoint->files.size()).data,
                             TempStringBuf::Fmt("agent_rewind_%zu", i).data, AGENT_DIM)) {
              rewind_to = (size_t)(checkpoint - agent.checkpoints.data());
            }
          }
        ui.End();
        break;
      }
      case AcpEntryKind::AGENT:
        _AgentPutMarkdown(*this, window, ui, agent, i * 8, entry.text, width, AGENT_TEXT, (size_t)-1, true);
        // Once per reply, after its last piece (and not while it streams).
        if ((i + 1 == agent.entries.size() ? agent.state != AcpState::PROMPTING
                                           : agent.entries[i + 1].kind != AcpEntryKind::AGENT)) {
          std::string reply;
          for (size_t j = i + 1; j-- > 0 && agent.entries[j].kind == AcpEntryKind::AGENT;) {
            reply = agent.entries[j].text + reply;
          }
          if (_AgentMessageActions(ui, i, {"Copy"}) == "Copy") SDL_SetClipboardText(reply.c_str());
        }
        break;
      case AcpEntryKind::THOUGHT: {
        bool is_expanded = this->expanded[i];
        ui.BeginColumn();
          ui.SetID(TempStringBuf::Fmt("agent_thought_%zu", i).data);
          ui.SetDims(ui.DimProp(1), ui.DimAuto());
          ui.SetPointerCursor();
          ui.SetPadding(8, 0);
          ui.SetBorder(0, 0, AGENT_BORDER, 0);
          if (ui.IsClicked()) this->expanded[i] = !is_expanded;
          size_t lines = _AgentPutMarkdown(*this, window, ui, agent, i * 8, entry.text, width - 16, AGENT_DIM,
                                           is_expanded ? (size_t)-1 : 2);
          if (!is_expanded && lines > 2) ui.MediaText("font.ui", "...", AGENT_DIM);
        ui.End();
        break;
      }
      case AcpEntryKind::TOOL_CALL:
        if (entry.tool.parent_id.empty()) {
          _AgentPutToolCall(*this, window, ui, agent, i, entry.tool, width);
        } else {
          // A subagent's call: nested under its parent Task call.
          ui.BeginRow();
            ui.SetDims(ui.DimProp(1), ui.DimAuto());
            ui.InsertGap(14, 0);
            _AgentPutToolCall(*this, window, ui, agent, i, entry.tool, width - 14);
          ui.End();
        }
        break;
      case AcpEntryKind::NOTICE:
        _AgentPutLines(ui, _AgentLines(*this, ui, i * 8, entry.text, width), AGENT_NOTICE);
        break;
      }
    }
    if (rewind_to != (size_t)-1) agent.Rewind(rewind_to);
    if (!retry_text.empty() && agent.SendPrompt(retry_text)) this->follow = true;

    if (!agent.queued_prompt.empty()) {
      ui.InsertGap(0, 8);
      ui.BeginColumn();
        ui.SetDims(ui.DimProp(1), ui.DimAuto());
        ui.SetPadding(8, 6);
        ui.SetColor(AGENT_USER_BG);
        _AgentPutLines(ui, _AgentLines(*this, ui, (U64)-101, agent.queued_prompt, width - 16), AGENT_DIM);
      ui.End();
    }

    for (size_t i = 0; i < agent.permissions.size(); i++) {
      ui.InsertGap(0, 8);
      size_t before = agent.permissions.size();
      _AgentPutPermission(*this, ui, agent, i, width,
                          _AgentFindReview(app, this->id, agent.permissions[i].tool_call_id) != nullptr);
      if (agent.permissions.size() != before) break;
    }
  ui.End();

  // Files changed this turn: a click opens one, Revert puts it back as it was before
  // the turn. Edits are reviewed in their tool cards.
  auto turn_changes = _AgentTurnChanges(agent);
  std::string revert_path; // applied after the list: it adds a notice to the agent
  if (!turn_changes.empty()) {
    const size_t shown = 8;
    ui.InsertGap(0, 6);
    ui.BeginColumn();
      ui.SetDims(ui.DimProp(1), ui.DimAuto());
      ui.SetPadding(8, 4);
      ui.SetColor(AGENT_CARD_BG);
      ui.SetBorder(AGENT_BORDER);
      ui.MediaText("font.ui", std::to_string(turn_changes.size()) + (turn_changes.size() == 1 ? " file changed" : " files changed"), AGENT_DIM);
      for (size_t i = 0; i < turn_changes.size() && i < shown; i++) {
        const auto &[path, lines] = turn_changes[i];
        std::string label = _AgentRelPath(agent, path) + "  +" + std::to_string(lines.first) + " -" + std::to_string(lines.second);
        bool can_revert = agent.CanRevertFile(path);
        ui.BeginRow();
          ui.SetDims(ui.DimProp(1), ui.DimAuto());
          ui.BeginRow();
            ui.SetID(TempStringBuf::Fmt("agent_turn_file_%zu", i).data);
            ui.SetDims(ui.DimProp(1), ui.DimAuto());
            ui.SetPointerCursor();
            if (ui.IsHovered()) ui.SetColor(AGENT_HOVER);
            if (ui.IsClicked()) _AgentOpenLocation(window, {path, 0});
            _AgentPutLines(ui, _AgentLines(*this, ui, (U64)-3000 - i, label, width - (can_revert ? 96 : 16)), AGENT_LINK);
          ui.End();
          if (can_revert && _AgentButton(ui, "Revert", TempStringBuf::Fmt("agent_turn_revert_%zu", i).data, AGENT_DIM)) {
            revert_path = path;
          }
        ui.End();
      }
      if (turn_changes.size() > shown) {
        ui.MediaText("font.ui", std::to_string(turn_changes.size() - shown) + " more", AGENT_DIM);
      }
    ui.End();
  }
  if (!revert_path.empty()) agent.RevertFile(revert_path);

  // Tool calls still running: long commands (also ones started in the background)
  // and subagents, with how long each has run. Read-only: the transcript holds the details.
  std::vector<const AcpToolCall *> running = agent.UnfinishedToolCalls();
  if (!running.empty()) {
    ui.InsertGap(0, 6);
    ui.BeginColumn();
      ui.SetDims(ui.DimProp(1), ui.DimAuto());
      ui.SetPadding(8, 4);
      ui.SetColor(AGENT_CARD_BG);
      ui.SetBorder(AGENT_BORDER);
      // A subagent's calls nest under their running parent, which counts them; they don't count toward the row limit.
      std::vector<const AcpToolCall *> top_tools;
      for (const AcpToolCall *tool : running) {
        bool nested = false;
        if (!tool->parent_id.empty()) {
          for (const AcpToolCall *other : running) nested = nested || other->id == tool->parent_id;
        }
        if (!nested) top_tools.push_back(tool);
      }
      const size_t shown = 5;
      const size_t shown_children = 3;
      for (size_t i = 0; i < top_tools.size() && i < shown; i++) {
        const AcpToolCall &tool = *top_tools[i];
        std::vector<const AcpToolCall *> children;
        for (const AcpToolCall *other : running) {
          if (other->parent_id == tool.id) children.push_back(other);
        }
        size_t child_total = agent.ToolCallChildCount(tool.id);
        for (size_t row = 0; row <= std::min(children.size(), shown_children); row++) {
          const AcpToolCall &item = row == 0 ? tool : *children[row - 1];
          std::string label = item.command.empty() ? (item.title.empty() ? "Tool call" : item.title) : "$ " + item.command;
          label += " · " + _AgentElapsed(item.started);
          if (row == 0 && child_total > 0) label += " · " + std::to_string(child_total) + (child_total == 1 ? " tool call" : " tool calls");
          ui.BeginRow();
            ui.SetDims(ui.DimProp(1), ui.DimAuto());
            if (row > 0) ui.InsertGap(14, 0);
            _AgentDot(ui, AGENT_RUNNING);
            ui.InsertGap(6, 0);
            ui.BeginColumn();
              ui.SetDims(ui.DimProp(1), ui.DimAuto());
              _AgentPutLines(ui, _AgentLines(*this, ui, (U64)-2000 - i * 8 - row, label, width - 30 - (row > 0 ? 14 : 0)), AGENT_TEXT);
            ui.End();
          ui.End();
        }
        if (children.size() > shown_children) {
          ui.BeginRow();
            ui.InsertGap(28, 0);
            ui.MediaText("font.ui", std::to_string(children.size() - shown_children) + " more", AGENT_DIM);
          ui.End();
        }
      }
      if (top_tools.size() > shown) {
        ui.MediaText("font.ui", std::to_string(top_tools.size() - shown) + " more", AGENT_DIM);
      }
    ui.End();
  }

  // Plan, once the agent has one for this turn.
  if (!agent.plan.empty()) {
    ui.InsertGap(0, 6);
    ui.BeginColumn();
      ui.SetDims(ui.DimProp(1), ui.DimAuto());
      ui.SetPadding(8, 4);
      ui.SetColor(AGENT_CARD_BG);
      ui.SetBorder(AGENT_BORDER);
      size_t done = 0;
      for (const AcpPlanEntry &step : agent.plan) done += step.status == "completed";
      ui.BeginRow();
        ui.SetDims(ui.DimProp(1), ui.DimAuto());
        ui.MediaText("font.ui.bold", "Plan", AGENT_TEXT);
        ui.InsertGap(8, 0);
        ui.MediaText("font.ui", TempStringBuf::Fmt("%zu/%zu done", done, agent.plan.size()).data, AGENT_DIM);
      ui.End();
      // Many completed steps fold into one row so the open work stays in view.
      const bool fold = done > PLAN_FOLD_DONE && !plan_done_open;
      if (done > PLAN_FOLD_DONE) {
        ui.BeginRow();
          ui.SetID("agent_plan_done");
          ui.SetPointerCursor();
          ui.SetDims(ui.DimProp(1), ui.DimAuto());
          if (ui.IsClicked()) plan_done_open = !plan_done_open;
          _AgentDot(ui, AGENT_DONE);
          ui.InsertGap(6, 0);
          ui.MediaText("font.ui", TempStringBuf::Fmt("%zu completed%s", done, plan_done_open ? " (hide)" : "").data, AGENT_LINK);
        ui.End();
      }
      for (size_t i = 0; i < agent.plan.size(); i++) {
        const AcpPlanEntry &step = agent.plan[i];
        const bool completed = step.status == "completed";
        const bool active = step.status == "in_progress";
        if (completed && fold) continue;
        Rgba color = completed ? AGENT_DONE : active ? AGENT_RUNNING : AGENT_DIM;
        ui.BeginRow();
          ui.SetDims(ui.DimProp(1), ui.DimAuto());
          if (active) {
            ui.SetColor(AGENT_HOVER);
            ui.SetPadding(4, 2);
          }
          _AgentDot(ui, color);
          ui.InsertGap(6, 0);
          ui.BeginColumn();
            ui.SetDims(ui.DimProp(1), ui.DimAuto());
            _AgentPutLines(ui, _AgentLines(*this, ui, (U64)-1000 - i, step.content, width - (active ? 38 : 30)),
                           completed ? AGENT_DIM : active ? AGENT_RUNNING : AGENT_TEXT);
          ui.End();
        ui.End();
      }
    ui.End();
  }

  // Usage: context fill and cost; click for the breakdown.
  // Also shown with nothing used yet in this session, so the history stays reachable after a restart.
  bool has_history = agent.usage_history.Since(UsageHistory::DateOf(std::time(nullptr)), 30).sessions > 0;
  if (agent.usage.Any() || has_history) {
    ui.InsertGap(0, 4);
    ui.BeginRow();
      ui.SetID("agent_usage");
      ui.SetDims(ui.DimProp(1), ui.DimAuto());
      ui.SetPointerCursor();
      if (ui.IsHovered()) ui.SetColor(AGENT_HOVER);
      if (ui.IsClicked()) this->open_picker = this->open_picker == PICKER_USAGE ? PICKER_NONE : PICKER_USAGE;
      ui.MediaText("font.ui", agent.usage.Any() ? _AgentUsageSummary(agent.usage) : _AgentHistorySummary(agent.usage_history),
                   agent.usage.Any() ? _AgentUsageColor(agent.usage) : AGENT_DIM);
    ui.End();
  }

  // Status: what the agent is doing, or why it stopped.
  ui.InsertGap(0, 6);
  ui.BeginRow();
    ui.SetDims(ui.DimProp(1), ui.DimAuto());
    ui.BeginColumn();
      ui.SetDims(ui.DimProp(1), ui.DimAuto());
      switch (agent.state) {
      case AcpState::STARTING:
      case AcpState::CREATING_SESSION:
        ui.MediaText("font.ui", "Starting...", AGENT_DIM);
        break;
      case AcpState::PROMPTING:
        ui.MediaText("font.ui", agent.permissions.empty() ? "Working..." : "Waiting for you", AGENT_RUNNING);
        break;
      case AcpState::LOADING:
        ui.MediaText("font.ui", "Opening the session...", AGENT_DIM);
        break;
      case AcpState::READY:
        break;
      case AcpState::FAILED:
      case AcpState::EXITED:
        _AgentPutLines(ui, _AgentLines(*this, ui, (U64)-102, agent.status, width - 70), AGENT_ERROR);
        break;
      }
    ui.End();
    if (agent.state == AcpState::PROMPTING || !agent.queued_prompt.empty()) {
      if (_AgentButton(ui, "Stop", "agent_stop", AGENT_ERROR)) agent.Cancel();
    } else if (agent.state == AcpState::FAILED || agent.state == AcpState::EXITED) {
      if (_AgentButton(ui, "Restart", "agent_restart")) {
        this->resume_session = agent.session_id;
        this->auto_restarts = 0;
        StartAgent(window);
        ui.End();
        return;
      }
    }
  ui.End();

  // Commands matching what's typed after "/", or the chosen one's input hint.
  std::vector<size_t> matches = this->CommandMatches(agent);
  std::vector<size_t> files = matches.empty() ? this->MentionMatches(window, agent) : std::vector<size_t>();
  if (matches.empty() && files.empty()) this->popup_rows.clear();
  if (!matches.empty()) {
    ui.InsertGap(0, 6);
    _AgentPutCommandPopup(*this, window, ui, agent, matches, width);
  } else if (!files.empty()) {
    ui.InsertGap(0, 6);
    _AgentPutFilePopup(*this, window, ui, agent, files, width);
  } else if (const AcpSlashCommand *typed = _AgentTypedCommand(*this, agent)) {
    ui.InsertGap(0, 6);
    ui.BeginRow();
      ui.SetDims(ui.DimProp(1), ui.DimAuto());
      ui.SetPadding(4, 0);
      ui.MediaText("font.ui.bold", "/" + typed->name + "  ", AGENT_DIM);
      ui.MediaText("font.ui", _AgentTruncate(ui, "font.ui", typed->hint, width - 30 -
                   _AgentElementWidth(*this, ui, MD_BOLD, "/" + typed->name + "  ")), AGENT_DIM);
    ui.End();
  }

  // What goes with the prompt: attached files and selections, and buttons to add them.
  ui.InsertGap(0, 6);
  if (window.file_drop_in_progress && window.IsOverAgentPanel(window.file_drop_x, window.file_drop_y)) {
    ui.BeginRow();
      ui.SetDims(ui.DimProp(1), ui.DimAuto());
      ui.SetPadding(8, 6);
      ui.SetColor(0x2B4E7EFF);
      ui.SetBorder(0x5B8ECFFF);
      ui.MediaText("font.ui.bold", "Drop file or image here to attach", 0xFFFFFFFF);
    ui.End();
    ui.InsertGap(0, 4);
  }
  // Thumbnails whose image is no longer attached (removed, or sent). Freed
  // here, before this frame draws any: freeing one this frame has drawn
  // already would leave the renderer an image that's gone.
  for (auto it = this->thumbnails.begin(); it != this->thumbnails.end();) {
    bool used = false;
    for (const auto &attachment : this->attachments) {
      if (attachment.id == it->first) used = true;
    }
    if (used) {
      ++it;
    } else {
      if (!it->second.res_id.empty()) window.res.pack.RemoveTexture(it->second.res_id);
      it = this->thumbnails.erase(it);
    }
  }
  int remove = -1;
  static constexpr F32 THUMBNAIL = 48;
  for (size_t i = 0; i < this->attachments.size(); i++) {
    ui.BeginRow();
      ui.SetDims(ui.DimProp(1), ui.DimAuto());
      ui.SetPadding(6, 1);
      ui.SetColor(AGENT_CARD_BG);
      if (!this->attachments[i].data.empty()) {
        U64 key = this->attachments[i].id;
        auto it = this->thumbnails.find(key);
        if (it == this->thumbnails.end()) {
          Thumbnail thumbnail;
          const std::string &bytes = this->attachments[i].data;
          if (SDL_Texture *texture = LoadTextureFromMemory(window.sdl_renderer, bytes.data(), bytes.size())) {
            thumbnail.res_id = TempStringBuf::Fmt("agent.thumb.%016llx", (unsigned long long)key).data;
            SDL_GetTextureSize(texture, &thumbnail.w, &thumbnail.h);
            window.res.pack.AddTexture(thumbnail.res_id, texture);
          }
          it = this->thumbnails.emplace(key, thumbnail).first;
        }
        if (!it->second.res_id.empty() && it->second.w > 0 && it->second.h > 0) {
          // Fits a THUMBNAIL square, keeping its shape (MediaImage takes the width).
          F32 w = it->second.w >= it->second.h ? THUMBNAIL : THUMBNAIL * it->second.w / it->second.h;
          ui.BeginRow();
            ui.SetID(TempStringBuf::Fmt("agent_attach_thumb_%zu", i).data);
            if (!this->attachments[i].path.empty()) {
              ui.SetPointerCursor();
              if (ui.IsClicked()) TryOpenFile(window, this->attachments[i].path);
            }
            ui.MediaImage(it->second.res_id, w, ExactColor{0xFFFFFFFF}); // in its own colors
          ui.End();
          ui.InsertGap(8, 0);
        }
      }
      const AcpAttachment &attachment = this->attachments[i];
      std::string label = attachment.Label(agent.cwd);
      if (!attachment.data.empty()) {
        std::string type = attachment.mime_type.substr(attachment.mime_type.find('/') + 1);
        for (char &c : type) c = (char)toupper((unsigned char)c);
        label += TempStringBuf::Fmt("  (%s, %zu KB)", type.c_str(), (attachment.data.size() + 1023) / 1024).data;
      } else if (attachment.text.empty()) {
        label += "  (link)";
      }
      ui.BeginColumn();
        ui.SetID(TempStringBuf::Fmt("agent_attach_label_%zu", i).data);
        ui.SetDims(ui.DimProp(1), ui.DimAuto());
        if (!attachment.path.empty()) {
          ui.SetPointerCursor();
          if (ui.IsHovered()) ui.SetColor(AGENT_HOVER);
          if (ui.IsClicked()) TryOpenFile(window, attachment.path);
        }
        ui.MediaText("font.ui", _AgentTruncate(ui, "font.ui", label, width - 40), AGENT_LINK);
      ui.End();
      ui.BeginRow();
        ui.SetID(TempStringBuf::Fmt("agent_detach_%zu", i).data);
        ui.SetPointerCursor();
        ui.SetPadding(6, 0);
        if (ui.IsHovered()) ui.SetColor(AGENT_HOVER);
        if (ui.IsClicked()) remove = (int)i;
        ui.MediaText("font.ui", "x", AGENT_DIM);
      ui.End();
    ui.End();
    ui.InsertGap(0, 2);
  }
  if (remove >= 0) this->attachments.erase(this->attachments.begin() + remove);
  {
    ClaudeSelectionInfo selection = GetClaudeSelectionInfo(window);
    ui.BeginRow();
      ui.SetDims(ui.DimProp(1), ui.DimAuto());
      if (_AgentButton(ui, "Add file", "agent_add_file", selection.has_file ? AGENT_TEXT : AGENT_DIM)) {
        this->AddCurrentFile(window);
      }
      ui.InsertGap(6, 0);
      bool has_selection = selection.has_file && !selection.text.empty();
      if (_AgentButton(ui, "Add selection", "agent_add_selection", has_selection ? AGENT_TEXT : AGENT_DIM)) {
        this->AddSelection(window);
      }
    ui.End();
  }

  // Prompt.
  ui.InsertGap(0, 6);
  ui.BeginRow();
    ui.SetDims(ui.DimProp(1), ui.DimAuto());
    // Wrap width: the panel, less its padding and the Send button.
    this->prompt_input.Render(ui, "agent_prompt", "Ask the agent  (Shift+Enter: new line)",
                              window.layout.sidebar_width - 20 - 70, 8, window.scale);
    ui.InsertGap(6, 0);
    if (_AgentButton(ui, "Send", "agent_send")) this->Submit(window);
  ui.End();
}

// The tab strip: a tab per session, and "+" for another. A dot shows what a
// session is doing: red when it waits for the user, amber while it works,
// green when a turn finished in the background.
void DrawAgentPanel(RedactorWindow &window, UiBuilder &ui)
{
  window.ActiveAgentView(); // makes sure there is a session
  // Agent mode (--agent): the panel is the whole window, and its tab bar is
  // the title bar (dragging, window buttons).
  bool standalone = window.app->agent_only;
  F32 width = window.layout.sidebar_width - 44;
  if (standalone) {
    int win_w = 0, win_h = 0;
    SDL_GetWindowSize(window.sdl_window, &win_w, &win_h);
    width = (F32)win_w / window.scale - 150;
  }
  size_t count = window.agent_views.size();
  F32 label_w = Math::Max(40.0f, (width - 40 - 26 * count) / count);

  int clicked = -1, closed = -1;
  bool add = false, close_window = false;
  ui.BeginColumn();
    ui.SetDims(ui.DimProp(1), ui.DimAuto());
    ui.SetPadding(10, 4);
    ui.BeginRow();
      if (standalone) {
        ui.SetID("agent_titlebar");
        window.titlebar_hash = ui.current->hash;
      }
      ui.SetDims(ui.DimProp(1), ui.DimAuto());
      for (size_t i = 0; i < count; i++) {
        AgentView &view = *window.agent_views[i];
        Rgba dot = AGENT_DIM;
        if (view.client) {
          if (!view.client->permissions.empty()) dot = AGENT_ERROR;
          else if (view.client->state == AcpState::PROMPTING) dot = AGENT_RUNNING;
          else if (view.client->state == AcpState::FAILED || view.client->state == AcpState::EXITED) dot = AGENT_FAILED;
          else if (view.finished_unseen) dot = AGENT_DONE;
        }
        bool active = i == window.active_agent;
        ui.BeginRow();
          ui.SetDims(ui.DimAuto(), ui.DimAuto());
          ui.SetColor(active ? AGENT_HOVER : 0x00000000);
          ui.SetBorder(AGENT_BORDER);
          ui.SetPadding(6, 2);
          ui.BeginRow();
            ui.SetID(TempStringBuf::Fmt("agent_tab_%zu", i).data);
            ui.SetPointerCursor();
            if (ui.IsClicked()) clicked = (int)i;
            _AgentDot(ui, dot);
            ui.InsertGap(5, 0);
            ui.MediaText("font.ui", _AgentTruncate(ui, "font.ui", view.Title(), label_w),
                         active ? AGENT_TEXT : AGENT_DIM);
          ui.End();
          ui.InsertGap(6, 0);
          ui.BeginRow();
            ui.SetID(TempStringBuf::Fmt("agent_tab_close_%zu", i).data);
            ui.SetPointerCursor();
            if (ui.IsClicked()) closed = (int)i;
            ui.MediaText("font.ui", "x", ui.IsHovered() ? AGENT_ERROR : AGENT_DIM);
          ui.End();
        ui.End();
        ui.InsertGap(4, 0);
      }
      if (count < MAX_AGENT_VIEWS) {
        ui.BeginRow();
          ui.SetID("agent_tab_new");
          ui.SetPointerCursor();
          ui.SetPadding(6, 2);
          if (ui.IsHovered()) ui.SetColor(AGENT_HOVER);
          if (ui.IsClicked()) add = true;
          ui.MediaText("font.ui", "+", AGENT_LINK);
        ui.End();
      }
      if (standalone) {
        ui.BeginRow();
          ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
        ui.End();
        auto bar_button = [&](ConstCStr id, ConstCStr icon) -> bool {
          bool hit = false;
          ui.BeginRow();
            ui.SetID(id);
            ui.SetPointerCursor();
            ui.SetPadding(6, 4);
            ui.SetAlign(0.5f, 0.5f);
            if (ui.IsHovered()) ui.SetColor(AGENT_HOVER);
            ui.MediaImage(icon, 12, AGENT_DIM);
            hit = ui.IsClicked();
          ui.End();
          return hit;
        };
        if (bar_button("agent_minimize", "img.icons.minimize")) SDL_MinimizeWindow(window.sdl_window);
        if (bar_button("agent_maximize", "img.icons.maximize")) MaximizeOrRestore(window.sdl_window);
        if (bar_button("agent_close_window", "img.icons.close")) close_window = true;
      }
    ui.End();
  ui.End();

  // Changing the tabs moves the views the rest of the frame would draw.
  if (close_window || (standalone && closed >= 0 && count == 1)) {
    RequestCloseWindow(window);
    return;
  }
  if (closed >= 0) {
    // Closing the only one leaves a fresh session in its place.
    CloseAgentView(window, (size_t)closed);
    return;
  }
  if (add) {
    NewAgentView(window);
    return;
  }
  if (clicked >= 0 && (size_t)clicked != window.active_agent) {
    window.active_agent = (size_t)clicked;
    window.agent_views[clicked]->finished_unseen = false;
    window.agent_views[clicked]->prompt_input.focused = true;
    return;
  }
  window.ActiveAgentView().Draw(window, ui);
}
