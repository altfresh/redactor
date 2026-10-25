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

// The "More" entries: the rarely used pickers, listed when it is open.
std::vector<AgentView::MoreEntry> AgentView::MoreEntries(const AcpClient &agent) const
{
  std::vector<MoreEntry> more_entries;
  more_entries.push_back({"Templates", PICKER_TEMPLATES});
  more_entries.push_back({"Context", PICKER_CONTEXT});
  if (this->choice == "Claude Code") more_entries.push_back({"Config", PICKER_CONFIG});
  if (!agent.permission_rules.empty() || !agent.auto_decisions.empty()) more_entries.push_back({"Rules", PICKER_RULES});
  return more_entries;
}


// Header: which agent (a picker), its settings (one picker each), new session.
// True when "New" was clicked: the caller restarts the agent.
bool AgentView::DrawHeader(UiBuilder &ui, AcpClient &agent, const std::vector<MoreEntry> &more_entries, F32 width)
{
  bool restart = false;
  // A long name or value is cut; the "v" that marks a picker stays. These
  // rows are straight in the panel, with the room a card's padding takes.
  F32 arrow_w = _AgentElementWidth(*this, ui, MD_PLAIN, "  v");
  F32 row_w = width + 24;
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
        ui.MediaText("font.ui", _AgentTruncate(ui, "font.ui", name, row_w - arrow_w) + "  v", AGENT_TEXT);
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
          std::string label = option.name + ": ";
          ui.MediaText("font.ui", label, AGENT_DIM);
          F32 value_w = row_w - _AgentElementWidth(*this, ui, MD_PLAIN, label) - arrow_w;
          ui.MediaText("font.ui", _AgentTruncate(ui, "font.ui", option.ValueName(), value_w) + "  v", AGENT_LINK);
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
    buttons.push_back({"New", "agent_new", AGENT_TEXT, [this, &restart]() {
      // A clean panel: the recovery note and the resume belong to the old session,
      // and the tab's title is its first prompt (history.front()).
      this->recovery_note.clear();
      this->resume_session.clear();
      this->history.clear();
      this->history_pos = -1;
      this->history_draft.clear();
      restart = true;
    }});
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
  return restart;
}

// The open picker's rows: names, and the one marked as current (-1: none).
// May close the picker when it has nothing to show.
void AgentView::PickerRows(RedactorApp &app, UiBuilder &ui, const AcpClient &agent, const std::vector<AgentChoice> &choices,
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
}

// A row of the open picker was clicked. True when the agent was replaced
// (the caller stops drawing it this frame).
bool AgentView::HandlePick(RedactorWindow &window, AcpClient &agent, const std::vector<AgentChoice> &choices,
                           const std::vector<MoreEntry> &more_entries, int picked, int picker_current)
{
  RedactorApp &app = *window.app;
  int picker = this->open_picker;
  this->open_picker = PICKER_NONE;
  if (picker == PICKER_AGENT) {
    if (picked != picker_current) {
      StartAgent(window, choices[picked].name);
      return true; // the client was replaced; draw it next frame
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
      if (!entry.path.empty()) _AgentOpenLocation(window, {entry.path, entry.line + 1});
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
      window.app->agent_option_prefs[window.ActiveAgentView().choice + "/" + option.id] = option.options[picked].value;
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

static bool _AgentPanelShown(const RedactorWindow &window)
{
  if (window.app->agent_only) return true;
  return window.layout.show_sidebar && window.layout.show_sidebar_panel && window.sidebar_view == SidebarViewKind::AGENT;
}

bool AgentView::PickerShown(const RedactorWindow &window) const
{
  return this->open_picker != PICKER_NONE && _AgentPanelShown(window);
}

bool AgentView::OwnsKeyboard(const RedactorWindow &window) const
{
  return _AgentPanelShown(window) && (this->open_picker != PICKER_NONE || (this->find_open && this->find_input.focused));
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
  RedactorApp &app = *window.app;
  std::vector<AgentChoice> choices = AgentChoices(app.config);
  std::vector<std::string> picker_names;
  int picker_current = -1;
  this->PickerRows(app, ui, agent, choices, more_entries, width, picker_names, picker_current);
  // Another picker (or this one opened again): the highlight starts on its current row.
  if (picker_names.empty() || this->highlight_for != this->open_picker) {
    this->highlight_for = picker_names.empty() ? PICKER_NONE : this->open_picker;
    this->picker_highlight = Math::Max(picker_current, 0);
    this->highlight_shown = false;
    if (picker_names.empty()) this->pick_highlighted = false;
  }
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

void AgentView::DrawUsageLine(UiBuilder &ui, AcpClient &agent, F32 width)
{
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
      ui.BeginColumn();
        ui.SetDims(ui.DimProp(1), ui.DimAuto());
        // Wrapped, not cut: the cost comes last. Not in a card, so its padding is room too.
        std::string summary = agent.usage.Any() ? _AgentUsageSummary(agent.usage) : _AgentHistorySummary(agent.usage_history);
        _AgentPutLines(ui, _AgentLines(*this, ui, (U64)-105, summary, width + 24),
                       agent.usage.Any() ? _AgentUsageColor(agent.usage) : AGENT_DIM);
      ui.End();
    ui.End();
  }
}
