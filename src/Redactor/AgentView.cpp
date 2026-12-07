#include "AgentView.hpp"
#include "AgentHost.hpp"
#include "Acp/AcpClient.hpp"
#include "Acp/UsageHistory.hpp"
#include "Acp/ClaudeCodeConfig.hpp"
#include "Basics/Box.hpp"
#include "Basics/Clipboard.hpp"
#include "Basics/Owned.hpp"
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
static constexpr size_t TITLE_LINES = 2;    // a tool card's title (a command, often) until unfolded
static constexpr size_t QUESTION_LINES = 8; // a permission question's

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
    {"Claude Code", {"npx", "-y", claude_package}, Config::CLAUDE_ACP_MIN_NODE_MAJOR},
    {"OpenCode", {"opencode", "acp"}},
  };
  if (!config.agent_cmd.empty()) {
    choices.insert(choices.begin(), {"Custom", config.agent_cmd});
  }
  return choices;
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
static bool _AgentReviewOpen(const AgentView &view, const std::string &tool_call_id)
{
  return view.host.hasOpenReview(_AgentReviewTabName(view.id, tool_call_id));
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
// replaces the agent's once it's applied (never over unsaved changes in the
// file's tab: the review is of the file, which is what the agent edits).
// Rejecting rejects it, as does saving with nothing of it kept. Closing the
// tab leaves the question to the panel's buttons.
static void _AgentOpenEditReview(RedactorWindow &window, const AgentHost &host, U64 view_id, const AcpPermissionRequest &request,
                                 const AcpToolCall *tool)
{
  if (!tool || tool->diffs.empty()) return;
  const std::string &path = tool->diffs[0].path;
  for (const auto &diff : tool->diffs) {
    if (diff.path != path) return; // one tab answers one question: single-file edits only
  }
  std::string original = FS::ReadRawFileString(path).value_or("");
  std::optional<std::string> proposed = AcpApplyDiffs(original, tool->diffs, path);
  if (!proposed || *proposed == original) return;

  host.openReview(
    path, _AgentReviewTabName(view_id, request.tool_call_id), original, *proposed,
    [&window, view_id, tool_call_id = request.tool_call_id, path, original = _AgentWithoutCR(original),
     proposed = _AgentWithoutCR(*proposed)](AgentReviewOutcome outcome, const std::string &written) {
      // Closed undecided: the panel still asks. Also skip reviews left over
      // from a session that has since been closed.
      AgentView *view = window.FindAgentView(view_id);
      if (outcome == AgentReviewOutcome::CLOSED || !view || !view->client) return;
      AcpClient &agent = *view->client;
      // Saved with every hunk rejected: nothing of the edit is wanted, so it's
      // rejected rather than allowed and then written back over.
      if (outcome == AgentReviewOutcome::REJECTED || _AgentWithoutCR(written) == original) {
        agent.AnswerPermissionFor(tool_call_id, false);
        return;
      }
      if (!agent.AnswerPermissionFor(tool_call_id, true)) return;
      if (_AgentWithoutCR(written) != proposed) {
        agent.OverrideEditResult(tool_call_id, path, written);
      }
    });
}

// Shows what the newest prompt's edits changed in `path` (as it was before
// the prompt against the file now) as Accept/Reject hunks in a review tab.
// Saving writes what was kept; discarding takes every change back, as Revert
// does; closing the tab changes nothing.
// Whether it opened (not when nothing is left to review in the file).
static bool _AgentOpenTurnReview(RedactorWindow &window, AgentView &view, AcpClient &agent, const std::string &path)
{
  const AcpFileSnapshot *before = agent.TurnSnapshot(path);
  std::optional<std::string> now = FS::ReadRawFileString(path);
  if (!before || !now) return false;
  std::string original = before->existed ? before->content : std::string();
  if (*now == original) return false;
  std::string tab_name = _AgentReviewPrefix(view.id) + "turn:" + path;
  view.host.closeReview(tab_name); // opened again: from the file as it is now
  size_t turn_entry = agent.checkpoints.back().entry;
  return view.host.openReview(path, tab_name, original, *now,
    [&window, view_id = view.id, path, turn_entry, reviewed = *now](AgentReviewOutcome outcome, const std::string &written) {
      AgentView *view = window.FindAgentView(view_id);
      if (!view || !view->client) return;
      if (outcome == AgentReviewOutcome::CLOSED) {
        view->StopTurnReview(); // set aside: the rest wait for Review all
        return;
      }
      const AcpFileSnapshot *snapshot = view->client->TurnSnapshot(path);
      std::string kept = written;
      if (outcome == AgentReviewOutcome::REJECTED) kept = snapshot && snapshot->existed ? snapshot->content : std::string();
      view->client->KeepReviewedTurnFile(path, turn_entry, reviewed, kept);
      if (view->reviews_total > 0) view->review_next = true;
    });
}

void AgentView::StartTurnReview(RedactorWindow &window, std::vector<std::string> paths)
{
  this->StopTurnReview();
  this->review_queue = std::move(paths);
  this->reviews_total = this->review_queue.size();
  this->ReviewNextTurnFile(window);
}

void AgentView::ReviewNextTurnFile(RedactorWindow &window)
{
  while (this->client && !this->review_queue.empty()) {
    std::string path = this->review_queue.front();
    this->review_queue.erase(this->review_queue.begin());
    if (_AgentOpenTurnReview(window, *this, *this->client, path)) return;
  }
  if (this->client && this->reviews_total > 0) {
    this->client->AddNotice(this->reviews_total == 1 ? "Reviewed the changed file."
                            : "Reviewed all " + std::to_string(this->reviews_total) + " changed files.");
  }
  this->reviews_total = 0;
}

void AgentView::StopTurnReview()
{
  this->review_queue.clear();
  this->reviews_total = 0;
  this->review_next = false;
}

static void _AgentCloseReviews(const AgentHost &host, U64 view_id)
{
  // Reviews of the old session's edits can't be answered any more.
  host.closeReviews(_AgentReviewPrefix(view_id));
}

AgentView &RedactorWindow::ActiveAgentView()
{
  if (this->agent_views.empty()) {
    this->agent_views.push_back(Box<AgentView>::Make());
    this->agent_views.back()->id = this->next_agent_id++;
    this->agent_views.back()->host = MakeAgentHost(*this);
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
  AgentView &view = window.ActiveAgentView();
  const AgentHost &host = view.host;
  _AgentCloseReviews(host, view.id);

  std::vector<AgentChoice> choices = host.agentChoices();
  if (!choice.empty()) {
    view.choice = choice;
    host.setLastAgentChoice(choice);
    host.setSessionState("agent.choice", choice);
  } else if (view.choice.empty()) {
    std::string last = host.lastAgentChoice();
    if (last.empty()) {
      last = host.sessionState("agent.choice").value_or("");
      host.setLastAgentChoice(last);
    }
    view.choice = last;
  }
  const AgentChoice *chosen = &choices[0];
  for (const auto &candidate : choices) {
    if (candidate.name == view.choice) chosen = &candidate;
  }
  view.choice = chosen->name;
  if (host.lastAgentChoice().empty()) host.setLastAgentChoice(view.choice);

  // The open folder; without one, the active file's folder (not Redactor's
  // own working directory, which may be anywhere).
  std::string root = ".";
  if (host.agentOnly()) {
    root = host.agentDir();
  } else if (std::optional<std::string> tree_root = host.treeRoot()) {
    root = *tree_root;
  } else if (std::optional<std::string> file = host.activeFilePath()) {
    root = std::filesystem::path(*file).parent_path().string();
    if (root.empty()) root = ".";
  }
  std::error_code ec;
  std::string cwd = std::filesystem::absolute(root, ec).lexically_normal().string();
  // ACP wants an absolute path without a trailing separator.
  while (cwd.size() > 1 && (cwd.back() == '/' || cwd.back() == '\\')) cwd.pop_back();

  if (view.client && !view.client->chosen_model.empty()) {
    view.chosen_model = view.client->chosen_model;
  }
  view.client = Box<AcpClient>::Make(chosen->cmd, cwd);
  view.client->min_node_major = chosen->min_node_major;
  if (!view.chosen_model.empty()) {
    view.client->chosen_model = view.chosen_model;
  }
  if (view.client->wanted_options.empty()) {
    const std::string prefix = chosen->name + "/";
    for (const auto &[key, value] : host.optionPrefs()) {
      if (key.rfind(prefix, 0) == 0) view.client->wanted_options[key.substr(prefix.size())] = value;
    }
  }
  // A new tab has no model of its own yet; ReapplyChosenModel only applies the
  // model through chosen_model, so seed it from the remembered pick.
  if (view.client->chosen_model.empty()) {
    auto it = view.client->wanted_options.find("model");
    if (it != view.client->wanted_options.end()) view.client->chosen_model = it->second;
  }
  view.client->usage_history_path = Paths::UserStateFile("agent_usage.json");
  view.client->LoadUsageHistory();
  view.was_busy = false;
  view.finished_unseen = false;
  AcpClientDelegates &delegates = view.client->delegates;
  U64 view_id = view.id;

  WireAgentFileDelegates(host, delegates);
  delegates.permissionAsked = [&window, host, view_id](const AcpPermissionRequest &request, const AcpToolCall *tool) {
    _AgentOpenEditReview(window, host, view_id, request, tool);
  };
  // Answered from the panel (or the turn ended): the review tab has nothing
  // left to decide. Finished reviews close on their own (CloseFinishedReviews),
  // and closing one here would free it from inside its own on_finish.
  delegates.permissionSettled = [host, view_id](const std::string &tool_call_id) {
    host.closeReview(_AgentReviewTabName(view_id, tool_call_id));
  };

  view.wrap_cache.clear();
  view.whole_file_stats.clear();
  view.markdown.cache.clear();
  view.expanded.clear();
  view.unfolded.clear();
  view.follow = true;
  view.open_picker = AgentView::PICKER_NONE;
}

bool NewAgentView(RedactorWindow &window, const std::string &choice)
{
  if (window.agent_views.size() >= MAX_AGENT_VIEWS) return false;
  window.ActiveAgentView(); // makes sure the first exists
  auto view = Box<AgentView>::Make();
  view->id = window.next_agent_id++;
  view->host = MakeAgentHost(window);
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
  _AgentCloseReviews(window.agent_views[index]->host, window.agent_views[index]->id);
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
    if (view.was_busy && !busy && view.client->state == AcpState::READY &&
        window.app->config.agent_review_after_turn) {
      std::vector<std::string> unseen = view.client->TurnFilesToReview(true);
      if (!unseen.empty()) view.StartTurnReview(window, std::move(unseen));
    }
    if (std::exchange(view.review_next, false)) view.ReviewNextTurnFile(window);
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

// Wrapped text cut to its first max_lines lines, with a toggle to show the
// rest; a long command would otherwise fill the panel.
static void _AgentPutFoldedLines(AgentView &view, UiBuilder &ui, U64 key, const std::string &text, F32 width,
                                 Rgba color, size_t max_lines)
{
  const std::vector<std::string> &lines = _AgentLines(view, ui, key, text, width);
  bool open = view.unfolded.count(key) > 0;
  _AgentPutLines(ui, lines, color, open ? (size_t)-1 : max_lines);
  if (lines.size() <= max_lines) return;
  ui.BeginRow();
    ui.SetID(TempStringBuf::Fmt("agent_unfold_%llx", (unsigned long long)key).data);
    ui.SetPointerCursor();
    if (ui.IsHovered()) ui.SetColor(AGENT_HOVER);
    if (ui.IsClicked()) {
      if (open) view.unfolded.erase(key);
      else view.unfolded.insert(key);
    }
    ui.MediaText("font.ui", open ? std::string("Show less")
                                 : TempStringBuf::Fmt("Show all %zu lines", lines.size()).data, AGENT_LINK);
  ui.End();
}

// A borderless button for the header and footer rows: text, lit when hovered.
static bool _AgentLink(UiBuilder &ui, std::string_view label, std::string_view id, Rgba color = AGENT_TEXT)
{
  bool clicked = false;
  ui.BeginRow();
    ui.SetID(id);
    ui.SetPointerCursor();
    ui.SetPadding(5, 3);
    if (ui.IsHovered()) ui.SetColor(AGENT_HOVER);
    clicked = ui.IsClicked();
    ui.MediaText("font.ui", label, color);
  ui.End();
  return clicked;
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

// How wide _AgentButton draws `label`: the text and its padding (the border
// is drawn over the padding).
static F32 _AgentButtonWidth(AgentView &view, UiBuilder &ui, std::string_view label)
{
  return view.markdown.ElementWidth(ui, MD_PLAIN, label) + 16;
}

// A button whose label is `lines` (from _AgentLines): one that would run past its card wraps instead.
static bool _AgentButtonLines(UiBuilder &ui, const std::vector<std::string> &lines, std::string_view id, Rgba color)
{
  bool clicked = false;
  ui.BeginColumn();
    ui.SetID(id);
    ui.SetPointerCursor();
    ui.SetPadding(8, 3);
    ui.SetColor(ui.IsHovered() ? AGENT_HOVER : 0x383838FF);
    ui.SetBorder(0x555555FF);
    clicked = ui.IsClicked();
    _AgentPutLines(ui, lines, color);
  ui.End();
  return clicked;
}

static std::string _AgentTruncate(UiBuilder &ui, const char *font_id, std::string_view text, F32 width);

struct _AgentButtonSpec
{
  std::string label;
  std::string id;
  Rgba color;
};

// Buttons side by side, onto another row when the next one doesn't fit in
// `width`; a label too long for a row of its own is cut. Returns the clicked
// one's index, else -1.
static int _AgentButtonRows(AgentView &view, UiBuilder &ui, const std::vector<_AgentButtonSpec> &buttons, F32 width)
{
  int clicked = -1;
  F32 row_width = 0;
  bool row_open = false;
  for (size_t i = 0; i < buttons.size(); i++) {
    F32 button_w = _AgentButtonWidth(view, ui, buttons[i].label) + 6;
    if (row_open && row_width + button_w > width) {
      ui.End();
      row_open = false;
      ui.InsertGap(0, 4);
    }
    if (!row_open) {
      ui.BeginRow();
        ui.SetDims(ui.DimProp(1), ui.DimAuto());
      row_open = true;
      row_width = 0;
    }
    if (_AgentButton(ui, _AgentTruncate(ui, "font.ui", buttons[i].label, width - 16), buttons[i].id, buttons[i].color)) {
      clicked = (int)i;
    }
    ui.InsertGap(6, 0);
    row_width += button_w;
  }
  if (row_open) ui.End();
  return clicked;
}

// Copy / Edit / Retry under a message. `actions` are the buttons to show, in
// order; returns the clicked one's name, else "".
static std::string _AgentMessageActions(AgentView &view, UiBuilder &ui, size_t index,
                                        std::initializer_list<const char *> actions, F32 width)
{
  std::vector<_AgentButtonSpec> buttons;
  for (const char *action : actions) {
    buttons.push_back({action, TempStringBuf::Fmt("agent_msg_%s_%zu", action, index).data, AGENT_DIM});
  }
  ui.InsertGap(0, 4);
  int clicked = _AgentButtonRows(view, ui, buttons, width);
  return clicked >= 0 ? buttons[clicked].label : "";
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
  // Relative paths in a reply are the agent's, from its working directory,
  // links' and images' alike.
  options.on_link = [&window, &agent](const std::string &link) { MarkdownView::OpenLink(window, link, {agent.cwd}); };
  options.image_base = agent.cwd;
  return view.markdown.Put(window, ui, key, text, width, options);
}

// How wide the UI builder makes a text element: its layout font's width.
static F32 _AgentElementWidth(AgentView &view, UiBuilder &ui, U8 style, std::string_view text)
{
  return view.markdown.ElementWidth(ui, style, text);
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
static AcpAttachment _AgentFileAttachment(const AgentHost &host, const std::string &path)
{
  AcpAttachment attachment;
  attachment.path = _AgentAbsolute(path);
  if (const char *mime = _AgentImageType(attachment.path)) {
    std::error_code ec;
    if (std::filesystem::file_size(attachment.path, ec) <= MAX_IMAGE_BYTES && !ec) {
      if (auto bytes = FS::ReadRawFileString(attachment.path)) {
        attachment.mime_type = mime;
        attachment.data = RefCnt<const std::string>::Make(std::move(*bytes));
      }
    }
    return attachment;
  }
  std::optional<std::string> text;
  if (std::optional<std::string> open_text = host.openFileText(attachment.path)) {
    text = std::move(open_text);
  } else {
    std::error_code ec;
    if (std::filesystem::file_size(attachment.path, ec) <= MAX_EMBEDDED_FILE && !ec) {
      text = FS::ReadRawFileString(attachment.path);
    }
  }
  if (text && text->size() <= MAX_EMBEDDED_FILE) attachment.text = RefCnt<const std::string>::Make(std::move(*text));
  return attachment;
}

bool AgentView::AttachFile(const std::string &path)
{
  std::string clean = path;
  if (clean.starts_with("file://")) clean = clean.substr(7);
  while (!clean.empty() && (clean.back() == '\r' || clean.back() == '\n')) {
    clean.pop_back();
  }
  if (clean.empty()) return false;
  std::error_code ec;
  if (!std::filesystem::exists(clean, ec) || ec) return false;
  _AgentAttach(*this, _AgentFileAttachment(this->host, clean));
  return true;
}

bool AgentView::AddCurrentFile()
{
  AgentSelection info = this->host.selection();
  if (!info.has_file || !this->host.activeFilePath()) return false;
  return this->AttachFile(info.file);
}

bool AgentView::AddSelection()
{
  AgentSelection info = this->host.selection();
  if (!info.has_file || info.text.empty()) return false;
  AcpAttachment attachment;
  attachment.path = _AgentAbsolute(info.file);
  attachment.first_line = info.start_line + 1;
  // A selection ending at the start of a line doesn't include that line.
  int last = info.end_col == 0 && info.end_line > info.start_line ? info.end_line : info.end_line + 1;
  attachment.last_line = Math::Max(last, attachment.first_line);
  attachment.text = RefCnt<const std::string>::Make(std::move(info.text));
  _AgentAttach(*this, std::move(attachment));
  return true;
}

static void _AgentPutFilePopup(AgentView &view, UiBuilder &ui, const AcpClient &agent,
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
    view.CompleteMention(agent, view.mention_files[matches[clicked]]);
  }
}

bool AgentView::Submit(RedactorWindow &window)
{
  if (!this->client) StartAgent(window);
  const std::string &text = this->prompt_input.buf;
  if (text.find_first_not_of(" \t\n") == std::string::npos && this->attachments.empty()) return false;
  if (!this->client->SendPrompt(text, this->attachments)) {
    // Kept in the box; say why when it's the queue that refused it.
    if (!this->client->queued_prompt.empty()) {
      this->queue_note = "Commands aren't added to a queued prompt.";
    }
    return false;
  }
  this->attachments.clear();
  this->recovery_note.clear();
  this->queue_note.clear();
  this->StopTurnReview();
  this->host.closeReviews(_AgentReviewPrefix(this->id) + "turn:"); // they'd be refused now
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
// A folder the mention list leaves out: a hidden one (.redactor holds the
// app's own databases) or one of the editor's excluded names.
static bool _AgentMentionSkipsDir(std::string_view name, const std::vector<std::string> &exclude)
{
  return (!name.empty() && name[0] == '.') || std::find(exclude.begin(), exclude.end(), name) != exclude.end();
}

// Whether a file's relative path (with '/') is left out: it sits under a
// folder the list skips, or it is the app's own crash-recovery database
// (.redactor_history.db next to the project's files).
static bool _AgentMentionSkipped(std::string_view rel_path, const std::vector<std::string> &exclude)
{
  size_t name_start = rel_path.rfind('/');
  name_start = name_start == std::string_view::npos ? 0 : name_start + 1;
  if (rel_path.substr(name_start).starts_with(".redactor")) return true;
  for (size_t start = 0, slash; (slash = rel_path.find('/', start)) != std::string_view::npos; start = slash + 1) {
    if (_AgentMentionSkipsDir(rel_path.substr(start, slash - start), exclude)) return true;
  }
  return false;
}

static std::vector<std::string> _AgentProjectFiles(const AgentHost &host, const std::string &root)
{
  std::vector<std::string> files;
  std::error_code ec;
  auto relative = [&](const std::filesystem::path &path) {
    return std::filesystem::relative(path, root, ec).generic_string();
  };
  const auto &exclude = host.fileExclude();
  if (std::optional<std::string> tree_root = host.treeRoot();
      tree_root && std::filesystem::equivalent(*tree_root, root, ec)) {
    for (const std::string &path : host.treeFiles()) {
      std::string rel = relative(path);
      if (!_AgentMentionSkipped(rel, exclude)) files.push_back(std::move(rel));
    }
    return files;
  }
  std::filesystem::recursive_directory_iterator it(root, std::filesystem::directory_options::skip_permission_denied, ec);
  for (; !ec && it != std::filesystem::recursive_directory_iterator(); it.increment(ec)) {
    std::string name = it->path().filename().string();
    if (it->is_directory(ec)) {
      if (_AgentMentionSkipsDir(name, exclude)) it.disable_recursion_pending();
      continue;
    }
    std::string rel = relative(it->path());
    if (!_AgentMentionSkipped(rel, exclude)) files.push_back(std::move(rel));
    if (files.size() >= MAX_MENTION_FILES) break;
  }
  return files;
}

std::vector<size_t> AgentView::MentionMatches(const AcpClient &agent)
{
  std::optional<_AgentMentionWord> word = _AgentMentionAtCursor(this->prompt_input);
  if (!this->prompt_input.focused || !word || this->prompt_input.buf == this->mention_dismissed) {
    this->mention_open = false;
    return {};
  }
  if (!this->mention_open) {
    this->mention_files = _AgentProjectFiles(this->host, agent.cwd);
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

void AgentView::CompleteMention(const AcpClient &agent, const std::string &rel_path)
{
  std::optional<_AgentMentionWord> word = _AgentMentionAtCursor(this->prompt_input);
  if (!word) return;
  std::string text = this->prompt_input.buf;
  std::string mention = "@" + rel_path + " ";
  text.replace(word->start, word->end - word->start, mention);
  this->prompt_input.SetText(text);
  this->prompt_input.cursor = word->start + mention.size();
  this->mention_open = false;
  _AgentAttach(*this, _AgentFileAttachment(this->host, (std::filesystem::path(agent.cwd) / rel_path).string()));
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
  // An open picker or the focused Find bar keeps every key (and the text they
  // type) from the prompt and the editor; HandlePickerKey had the ones it uses.
  bool keys = event.type == SDL_EVENT_KEY_DOWN || event.type == SDL_EVENT_TEXT_INPUT;
  if (keys && this->PickerShown(window)) return true;
  if (this->find_open && this->find_input.focused && this->find_input.HandleEvent(event)) return true;
  if (keys && this->OwnsKeyboard(window)) return true;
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
    std::vector<size_t> files = this->MentionMatches(agent);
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
        this->CompleteMention(agent, this->mention_files[files[this->mention_selected]]);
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
    if (key == SDLK_F && (event.key.mod & (SDL_KMOD_CTRL | SDL_KMOD_GUI))) {
      this->OpenFind();
      return true;
    }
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
      Owned<void *, SDL_free> bytes(SDL_GetClipboardData(mime, &size));
      if (!bytes) continue;
      if (size > 0 && size <= MAX_IMAGE_BYTES) {
        AcpAttachment image;
        image.name = "Pasted image";
        image.mime_type = mime;
        image.data = RefCnt<const std::string>::Make((const char *)bytes.get(), size);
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
          if (FS::WriteRawFile(saved_path.string(), {(const U8 *)bytes.get(), size})) {
            image.path = saved_path.string();
          }
        }

        this->attachments.push_back(std::move(image));
        return true;
      }
    }

    // If clipboard has text that is an image file path or file:// URL, attach the image
    if (Clipboard::HasText()) {
      std::string path = Clipboard::GetText();
      if (path.starts_with("file://")) path = path.substr(7);
      while (!path.empty() && (path.back() == '\r' || path.back() == '\n' || path.back() == ' ')) path.pop_back();
      while (!path.empty() && path.front() == ' ') path.erase(path.begin());
      std::error_code ec;
      if (!path.empty() && std::filesystem::is_regular_file(path, ec) && _AgentImageType(path)) {
        if (this->AttachFile(path)) {
          return true;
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

// The panel's width in UI units: the sidebar's, or with --agent the whole
// window's (its share of it with a file open beside it).
static F32 _AgentPanelWidth(RedactorWindow &window)
{
  if (window.ActiveAgentView().host.agentOnly() && window.scale > 0) {
    if (window.GetEditor()) return AgentOnlyPanelWidth(window);
    auto [out_w, out_h] = window.GetOutputSize();
    return (F32)out_w / window.scale;
  }
  return window.layout.sidebar_width;
}

void AgentView::Draw(RedactorWindow &window, UiBuilder &ui)
{
  if (!this->client) StartAgent(window);
  // The agent is gone with a prompt queued: back in the box, not lost with it.
  if (this->client->state == AcpState::FAILED || this->client->state == AcpState::EXITED) {
    this->UnqueuePrompt(*this->client);
  }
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
    this->unfolded.clear();
    this->cache_owner = &agent;
  }

  // Room for text inside the panel's padding and the cards' own.
  F32 width = _AgentPanelWidth(window) - 44;

  ui.SetPadding(10, 8);

  this->chips_shown = this->FittingChips(ui, agent, width);
  std::vector<MoreEntry> more_entries = this->MoreEntries(agent);
  // Header, one row: which agent (a picker), History, New, More.
  if (this->DrawHeader(ui, agent, more_entries, width)) {
    StartAgent(window);
    return; // the client was replaced; draw it next frame
  }

  // The open picker's choices, under the header unless it's the footer's.
  if (this->open_picker == PICKER_NONE) this->picker_below = false;
  if (!this->picker_below && this->DrawPicker(window, ui, agent, more_entries, width)) return; // the client was replaced

  std::string needle = this->DrawFindBar(ui, agent);
  this->DrawRecoveryNote(ui, width);

  ui.InsertGap(0, 8);

  this->DrawTranscript(window, ui, agent, needle, width);
  this->BeginBottomCards(window, ui);
    this->DrawPermissions(window, ui, agent, width);
    this->DrawTurnChanges(window, ui, agent, width);
    this->DrawRunning(ui, agent, width);
    this->DrawPlan(ui, agent, width);
  ui.End();
  if (this->DrawStatus(window, ui, agent, width)) return; // the client was replaced
  this->DrawQueuedPrompt(ui, agent, width);
  this->DrawCompletionPopups(window, ui, agent, width);
  if (this->picker_below && this->DrawPicker(window, ui, agent, more_entries, width)) return; // the client was replaced
  this->DrawAttachments(window, ui, agent, width);
  this->DrawPromptRow(window, ui, agent, width);
  this->DrawFooter(ui, agent, width);
}

// Opens the box around the cards under the transcript; the caller closes it.
// The transcript is a proportional column that gets what the auto-sized rows
// leave, so a tall stack of cards would squeeze it to nothing, and the engine
// has no minimum size. So the box is as tall as its cards (auto) until last
// frame's transcript came out shorter than MIN_TRANSCRIPT_H; then it's a fixed
// height that takes the shortfall off, and its cards scroll. A fixed-height
// element scrolls through all its children, and its scroll_max says how much
// of them don't fit, which tells when it can grow again or go back to auto.
void AgentView::BeginBottomCards(RedactorWindow &window, UiBuilder &ui)
{
  const F32 MIN_TRANSCRIPT_H = 160;
  const F32 MIN_BOX_H = 48;
  const FocusElement *transcript = window.focus.Get(this->transcript_hash);
  const FocusElement *box = this->bottom_hash ? window.focus.Get(this->bottom_hash) : nullptr;
  if (transcript && box && window.scale > 0) {
    F32 transcript_h = transcript->rect.h / window.scale;
    F32 box_h = box->rect.h / window.scale;
    F32 hidden = box->scroll_max.y;
    if (transcript_h < MIN_TRANSCRIPT_H - 0.5f) {
      F32 shortfall = MIN_TRANSCRIPT_H - transcript_h;
      this->bottom_cap = Math::Max(MIN_BOX_H, (this->bottom_cap > 0 ? this->bottom_cap : box_h) - shortfall);
    } else if (this->bottom_cap > 0) {
      if (hidden > 0.5f) this->bottom_cap += Math::Min(hidden, transcript_h - MIN_TRANSCRIPT_H);
      else this->bottom_cap = 0;
    }
  }

  ui.BeginColumn();
    ui.SetID("agent_bottom");
    this->bottom_hash = ui.current->hash;
    ui.SetDims(ui.DimProp(1), this->bottom_cap > 0 ? ui.DimPx(this->bottom_cap) : ui.DimAuto());
    ui.SetOverflow(UiOverflow::CLIP, UiOverflow::SCROLL);
}

// Agent mode with a file open beside the panel: the panel's share of the window.
F32 AgentOnlyPanelWidth(RedactorWindow &window)
{
  auto [out_w, out_h] = window.GetOutputSize();
  F32 total = window.scale > 0 ? (F32)out_w / window.scale : (F32)out_w;
  return Math::Min(total * 0.6f, Math::Max(window.layout.sidebar_width, total * 0.4f));
}

// The tab strip: a tab per session, and "+" for another. A dot shows what a
// session is doing: red when it waits for the user, amber while it works,
// green when a turn finished in the background.
void DrawAgentPanel(RedactorWindow &window, UiBuilder &ui)
{
  AgentView &session = window.ActiveAgentView(); // makes sure there is a session
  // Agent mode (--agent): the panel is the whole window, and its tab bar is
  // the title bar (dragging, window buttons).
  bool standalone = session.host.agentOnly();
  // Standalone, the window buttons share the row.
  F32 width = _AgentPanelWidth(window) - (standalone ? 150 : 44);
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
