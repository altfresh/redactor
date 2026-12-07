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

// Part of AgentView.cpp: compiled after it through _amalgam.cpp, so it sees its static helpers.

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
    {"Project MCP (.mcp.json)", cwd + "/.mcp.json", "{\n  \"mcpServers\": {}\n}\n"},
  };
  if (!home.empty()) {
    files.push_back({"Your memory (~/.claude/CLAUDE.md)", home + "/.claude/CLAUDE.md", "# Notes for Claude\n\n"});
    files.push_back({"Your settings (~/.claude/settings.json)", home + "/.claude/settings.json", "{\n}\n"});
    files.push_back({"Your MCP (~/.claude.json)", home + "/.claude.json", "{\n  \"mcpServers\": {}\n}\n"});
  }
  return files;
}

// The hooks, skills, subagents and MCP servers Claude Code loads, listed after
// the files in the Config picker (a row opens the file it comes from).
static std::vector<ClaudeConfigEntry> _AgentConfigEntries(const std::string &cwd)
{
  std::string home;
  if (const char *h = getenv("HOME")) home = h;
  if (const char *h = getenv("USERPROFILE"); h && home.empty()) home = h;
  return ScanClaudeConfig(home, cwd);
}

static std::string _AgentConfigEntryLabel(const ClaudeConfigEntry &entry)
{
  const char *kind = entry.kind == ClaudeConfigEntry::Kind::ACCOUNT ? "Account"
                   : entry.kind == ClaudeConfigEntry::Kind::HOOK ? "Hook"
                   : entry.kind == ClaudeConfigEntry::Kind::SKILL ? "Skill"
                   : entry.kind == ClaudeConfigEntry::Kind::MCP ? "MCP"
                   : "Subagent";
  return std::string(kind) + " (" + entry.source + "): " + entry.text;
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

// The "More" entries: the rarely used actions and pickers, and the agent's
// options that don't fit in the footer, listed when it is open.
std::vector<AgentView::MoreEntry> AgentView::MoreEntries(const AcpClient &agent) const
{
  std::vector<MoreEntry> more_entries;
  more_entries.push_back({"Find in transcript  (Ctrl+F)", MORE_FIND});
  auto offers = [&agent](const char *name) {
    return std::any_of(agent.commands.begin(), agent.commands.end(),
                       [name](const AcpSlashCommand &command) { return command.name == name; });
  };
  // Compact summarizes the context in place, Clear empties it: not mid-turn.
  if (agent.state == AcpState::READY && offers("compact")) more_entries.push_back({"Compact context", MORE_COMPACT});
  if (agent.state == AcpState::READY && offers("clear")) more_entries.push_back({"Clear context", MORE_CLEAR});
  for (size_t i = this->chips_shown; i < agent.config_options.size(); i++) {
    const AcpConfigOption &option = agent.config_options[i];
    more_entries.push_back({option.name + ": " + option.ValueName(), (int)i});
  }
  more_entries.push_back({"Templates", PICKER_TEMPLATES});
  more_entries.push_back({"Context", PICKER_CONTEXT});
  if (this->choice == "Claude Code") more_entries.push_back({"Config", PICKER_CONFIG});
  if (!agent.permission_rules.empty() || !agent.auto_decisions.empty()) more_entries.push_back({"Rules", PICKER_RULES});
  if (!this->error_log.empty()) more_entries.push_back({"Error log", PICKER_ERRORS});
  return more_entries;
}

void AgentView::OpenFind()
{
  this->find_open = true;
  this->find_input = TextInput{};
  this->find_input.focused = true;
  this->prompt_input.focused = false;
  this->open_picker = PICKER_NONE;
}

// Header, one row: which agent (a picker), then History, New and More.
// True when "New" was clicked: the caller restarts the agent.
bool AgentView::DrawHeader(UiBuilder &ui, AcpClient &agent, const std::vector<MoreEntry> &more_entries, F32 width)
{
  bool restart = false;
  auto toggle_picker = [this](int picker) {
    this->open_picker = this->open_picker == picker ? PICKER_NONE : picker;
    this->picker_below = false;
  };
  // Reopening a session replaces the transcript, so not mid-turn.
  bool has_history = agent.can_list_sessions && agent.can_load_sessions;
  bool idle = agent.state == AcpState::READY;
  // Lit while it or one of the pickers it opens is showing; red while there are errors to see.
  bool more_active = this->open_picker == PICKER_MORE;
  for (const MoreEntry &entry : more_entries) more_active = more_active || this->open_picker == entry.picker;
  Rgba more_color = more_active ? AGENT_LINK : !this->error_log.empty() ? AGENT_ERROR : AGENT_TEXT;

  // The name gets what the buttons leave (they're its padding and label each).
  // Straight in the panel: the room a card's padding would take is the row's.
  F32 buttons_w = 0;
  for (const char *label : {"History", "New", "More"}) {
    if (label[0] == 'H' && !has_history) continue;
    buttons_w += _AgentElementWidth(*this, ui, MD_PLAIN, label) + 10;
  }
  F32 name_w = width + 24 - buttons_w - _AgentElementWidth(*this, ui, MD_PLAIN, "  v") - 16;
  ui.BeginRow();
    ui.SetDims(ui.DimProp(1), ui.DimAuto());
    ui.BeginRow();
      ui.SetID("agent_choice");
      ui.SetPointerCursor();
      ui.SetPadding(5, 3);
      if (ui.IsHovered()) ui.SetColor(AGENT_HOVER);
      if (ui.IsClicked()) toggle_picker(PICKER_AGENT);
      std::string name = this->choice;
      if (!agent.agent_name.empty() && agent.agent_name != name) name += " (" + agent.agent_name + ")";
      ui.MediaText("font.ui", _AgentTruncate(ui, "font.ui", name, name_w) + "  v", AGENT_TEXT);
    ui.End();
    ui.BeginRow();
      ui.SetDims(ui.DimProp(1), ui.DimAuto());
    ui.End();
    if (has_history && _AgentLink(ui, "History", "agent_history", idle ? AGENT_TEXT : AGENT_DIM) && idle) {
      toggle_picker(PICKER_SESSIONS);
      if (this->open_picker == PICKER_SESSIONS) {
        this->sessions_shown = SESSIONS_PAGE;
        agent.ListSessions();
      }
    }
    if (_AgentLink(ui, "New", "agent_new")) {
      // A clean panel: the recovery note and the resume belong to the old session,
      // and the tab's title is its first prompt (history.front()).
      this->recovery_note.clear();
      this->resume_session.clear();
      this->history.clear();
      this->history_pos = -1;
      this->history_draft.clear();
      restart = true;
    }
    if (_AgentLink(ui, "More", "agent_more", more_color)) toggle_picker(PICKER_MORE);
  ui.End();
  return restart;
}

// The open picker's rows: names, and the one marked as current (-1: none).
// May close the picker when it has nothing to show.
void AgentView::PickerRows(UiBuilder &ui, const AcpClient &agent, const std::vector<AgentChoice> &choices,
                           const std::vector<MoreEntry> &more_entries, F32 width,
                           std::vector<std::string> &picker_names, int &picker_current)
{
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
    for (const std::string &text : this->host.templates()) {
      std::string first_line = text.substr(0, text.find('\n'));
      picker_names.push_back(_AgentTruncate(ui, "font.ui", first_line, width - 24));
    }
    picker_names.push_back("Save current prompt as a template");
  } else if (this->open_picker == PICKER_MORE) {
    for (const MoreEntry &entry : more_entries) picker_names.push_back(_AgentTruncate(ui, "font.ui", entry.label, width - 24));
  } else if (this->open_picker == PICKER_ATTACH) {
    // Fixed rows (HandlePick goes by index); one with nothing to add says so.
    AgentSelection selection = this->host.selection();
    picker_names.push_back(selection.has_file ? "Add current file" : "Add current file (no file open)");
    picker_names.push_back(selection.has_file && !selection.text.empty() ? "Add selection" : "Add selection (nothing selected)");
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
}

// A row of the open picker was clicked. True when the agent was replaced
// (the caller stops drawing it this frame).
bool AgentView::HandlePick(RedactorWindow &window, AcpClient &agent, const std::vector<AgentChoice> &choices,
                           const std::vector<MoreEntry> &more_entries, int picked, int picker_current)
{
  int picker = this->open_picker;
  this->open_picker = PICKER_NONE;
  if (picker == PICKER_AGENT) {
    if (picked != picker_current) {
      StartAgent(window, choices[picked].name);
      return true; // the client was replaced; draw it next frame
    }
  } else if (picker == PICKER_MORE) {
    int entry = (size_t)picked < more_entries.size() ? more_entries[picked].picker : PICKER_NONE;
    if (entry == MORE_FIND) {
      this->OpenFind();
    } else if (entry == MORE_COMPACT) {
      agent.SendPrompt("/compact");
    } else if (entry == MORE_CLEAR) {
      agent.SendPrompt("/clear");
      this->expanded.clear();
      this->unfolded.clear();
      this->follow = true;
    } else {
      this->open_picker = entry;
    }
  } else if (picker == PICKER_ATTACH) {
    if (picked == 0) this->AddCurrentFile();
    if (picked == 1) this->AddSelection();
    this->prompt_input.focused = true;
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
      if (!entry.path.empty()) _AgentOpenLocation(window, {entry.path, entry.line + 1});
    }
  } else if (picker == PICKER_TEMPLATES) {
    const std::vector<std::string> &templates = this->host.templates();
    if ((size_t)picked < templates.size()) {
      this->prompt_input.SetText(templates[picked]);
      this->prompt_input.focused = true;
    } else if (!this->prompt_input.buf.empty()) {
      this->host.addTemplate(this->prompt_input.buf);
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
        this->rule_edit = agent.UpdatePermissionRule(this->rule_edit, rule); // an earlier duplicate may be dropped
      } else if (can_widen && picked == 2) {
        rule.command.clear();
        this->rule_edit = agent.UpdatePermissionRule(this->rule_edit, rule); // an earlier duplicate may be dropped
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
  } else if (picker >= 0 && (size_t)picker < agent.config_options.size()) {
    // The agent may have changed its options since the frame that drew this list: ignore a stale pick.
    const AcpConfigOption &option = agent.config_options[picker];
    if ((size_t)picked < option.options.size()) {
      agent.SetConfigOption(picker, option.options[picked].value);
      this->host.setOptionPref(window.ActiveAgentView().choice + "/" + option.id, option.options[picked].value);
      if (option.id == "model" || option.category == "model" || option.api == AcpConfigOption::Api::SET_MODEL) {
        this->chosen_model = option.options[picked].value;
      }
    }
  }
  return false;
}

// Escape's way back: the rule editor to its list, a picker More opened to More.
int AgentView::PickerParent(int picker)
{
  switch (picker) {
  case PICKER_RULE_EDIT: return PICKER_RULES;
  case PICKER_RULES:
  case PICKER_TEMPLATES:
  case PICKER_CONTEXT:
  case PICKER_CONFIG: return PICKER_MORE;
  default: return PICKER_NONE;
  }
}

static bool _AgentPanelShown(const AgentHost &host, const RedactorWindow &window)
{
  if (host.agentOnly()) return true;
  return window.layout.show_sidebar && window.layout.show_sidebar_panel && window.sidebar_view == SidebarViewKind::AGENT;
}

bool AgentView::PickerShown(const RedactorWindow &window) const
{
  return this->open_picker != PICKER_NONE && _AgentPanelShown(this->host, window);
}

bool AgentView::OwnsKeyboard(const RedactorWindow &window) const
{
  return _AgentPanelShown(this->host, window) && (this->open_picker != PICKER_NONE || (this->find_open && this->find_input.focused));
}

bool AgentView::HandlePickerKey(RedactorWindow &window, SDL_Event &event)
{
  if (event.type != SDL_EVENT_KEY_DOWN || !this->OwnsKeyboard(window)) return false;
  // Shortcuts (Ctrl+S, Ctrl+Shift+P...) still work; HandleEvent keeps the
  // rest of the keys from the editor.
  if (event.key.mod & (SDL_KMOD_CTRL | SDL_KMOD_ALT | SDL_KMOD_GUI)) return false;
  SDL_Keycode key = event.key.key;
  if (this->open_picker == PICKER_NONE) {
    // The Find bar: Escape closes it, as its button does.
    if (key != SDLK_ESCAPE) return false;
    this->find_open = false;
    this->find_input = TextInput{};
    this->prompt_input.focused = true;
    return true;
  }
  int count = (int)this->picker_row_count;
  int step = 0;
  bool shift = (event.key.mod & SDL_KMOD_SHIFT) != 0;
  switch (key) {
  case SDLK_ESCAPE:
    this->open_picker = PickerParent(this->open_picker);
    return true;
  case SDLK_RETURN:
  case SDLK_KP_ENTER:
    this->pick_highlighted = true; // DrawPicker picks it, as a click
    return true;
  case SDLK_UP: step = -1; break;
  case SDLK_DOWN: step = 1; break;
  case SDLK_TAB: step = shift ? -1 : 1; break;
  case SDLK_HOME:
  case SDLK_END: break;
  default:
    return false;
  }
  if (count > 0) {
    if (key == SDLK_HOME) this->picker_highlight = 0;
    else if (key == SDLK_END) this->picker_highlight = count - 1;
    else this->picker_highlight = (this->picker_highlight + step + count) % count;
    this->highlight_shown = true;
    this->highlight_scroll = true;
  }
  return true;
}

bool AgentView::PressOutsidePicker(RedactorWindow &window, F32 x, F32 y)
{
  if (!this->PickerShown(window)) return false;
  if (const FocusElement *box = window.focus.Get(this->picker_box_hash)) {
    SDL_FPoint at = {x, y};
    if (SDL_PointInRectFloat(&at, &box->rect)) return false;
  }
  this->open_picker = PICKER_NONE;
  return true;
}

// The open picker's box of rows, and what a click on one does.
// True when the agent was replaced (the caller stops drawing it this frame).
bool AgentView::DrawPicker(RedactorWindow &window, UiBuilder &ui, AcpClient &agent,
                           const std::vector<MoreEntry> &more_entries, F32 width)
{
  std::vector<AgentChoice> choices = this->host.agentChoices();
  std::vector<std::string> picker_names;
  int picker_current = -1;
  this->PickerRows(ui, agent, choices, more_entries, width, picker_names, picker_current);
  // Another picker (or this one opened again): the highlight starts on its current row.
  if (picker_names.empty() || this->highlight_for != this->open_picker) {
    this->highlight_for = picker_names.empty() ? PICKER_NONE : this->open_picker;
    this->picker_highlight = Math::Max(picker_current, 0);
    this->highlight_shown = false;
    if (picker_names.empty()) this->pick_highlighted = false;
  }
  // Until a key moves it, it follows the current row: the sessions' arrives
  // after the list opens on "Loading...".
  if (!picker_names.empty() && !this->highlight_shown) this->picker_highlight = Math::Max(picker_current, 0);
  this->picker_row_count = picker_names.size();
  if (!picker_names.empty()) {
    this->picker_highlight = Math::Min(this->picker_highlight, (int)picker_names.size() - 1);
    int picked = -1;
    if (std::exchange(this->pick_highlighted, false)) picked = this->picker_highlight;
    ui.InsertGap(0, 4);
    // A fixed-height box around a proportional scroll column: layout clamps a
    // fixed-height element's content to its height, so it couldn't scroll.
    ui.BeginColumn();
      ui.SetID("agent_picker_box");
      this->picker_box_hash = ui.current->hash;
      ui.SetInteractive(false);
      ui.SetDims(ui.DimProp(1), ui.DimPx(Math::Min(240.0f, 32.0f * picker_names.size() + 8)));
      ui.SetColor(AGENT_CARD_BG);
      ui.SetBorder(AGENT_BORDER);
      ui.SetPadding(2, 2);
    ui.BeginColumn();
      ui.SetID("agent_picker");
      FocusElement *list = window.focus.Get(ui.current->hash);
      ui.SetDims(ui.DimProp(1), ui.DimProp(1));
      ui.SetOverflow(UiOverflow::CLIP, UiOverflow::SCROLL);
      ui.SetInteractive(false);
      F32 row_h = 0; // last frame's; the rows are one line each
      for (size_t i = 0; i < picker_names.size(); i++) {
        ui.BeginRow();
          ui.SetID(TempStringBuf::Fmt("agent_pick_%zu", i).data);
          if (const FocusElement *row = window.focus.Get(ui.current->hash)) row_h = Math::Max(row_h, row->rect.h);
          ui.SetDims(ui.DimProp(1), ui.DimAuto());
          ui.SetPointerCursor();
          ui.SetPadding(6, 2);
          bool current = (int)i == picker_current;
          bool highlighted = this->highlight_shown ? (int)i == this->picker_highlight : current;
          if (ui.IsHovered() || highlighted) ui.SetColor(AGENT_HOVER);
          if (ui.IsClicked()) picked = (int)i;
          ui.MediaText("font.ui", _AgentTruncate(ui, "font.ui", picker_names[i], width - 16),
                       current ? AGENT_LINK : AGENT_TEXT);
        ui.End();
      }
      // A key moved the highlight: scroll the list to show it.
      if (std::exchange(this->highlight_scroll, false) && list && row_h > 0) {
        F32 top = this->picker_highlight * row_h, bottom = top + row_h;
        if (-list->scroll.y > top) list->scroll.y = -top;
        else if (-list->scroll.y + list->rect.h < bottom) list->scroll.y = -(bottom - list->rect.h);
      }
    ui.End();
    ui.End();

    if (picked >= 0 && this->HandlePick(window, agent, choices, more_entries, picked, picker_current)) return true;
  }
  return false;
}

// The footer's usage: how full the context is, else the tokens or the cost
// so far; "Usage" with only earlier days to show. Empty: nothing to show.
static std::string _AgentUsageShort(const AcpClient &agent)
{
  const AcpUsage &usage = agent.usage;
  if (usage.context_used && usage.context_size) {
    return TempStringBuf::Fmt("%d%%", (int)(100.0 * usage.context_used / usage.context_size)).data;
  }
  if (usage.context_used) return _AgentCount(usage.context_used);
  if (usage.input_tokens || usage.output_tokens) return _AgentCount(usage.input_tokens + usage.output_tokens);
  if (!usage.currency.empty()) return _AgentCost(usage);
  // Also shown with nothing used yet in this session, so the history stays reachable after a restart.
  if (agent.usage_history.Since(UsageHistory::DateOf(std::time(nullptr)), 30).sessions > 0) return "Usage";
  return "";
}
