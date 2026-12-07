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

    // A command opens in a terminal from the title's row, which leaves its title the rest.
    F32 terminal_w = tool.command.empty() ? 0 : _AgentElementWidth(view, ui, MD_PLAIN, "Terminal") + 10 + 6;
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
        // A long command (often the title) is cut to its first lines until asked for.
        _AgentPutFoldedLines(view, ui, index * 8 + 0, title, width - 30 - terminal_w, AGENT_TEXT, TITLE_LINES);
      ui.End();
      if (!tool.command.empty()) {
        ui.InsertGap(6, 0);
        if (_AgentLink(ui, "Terminal", TempStringBuf::Fmt("agent_term_%zu", index).data, AGENT_LINK)) {
          _AgentOpenInTerminal(window, agent, tool);
        }
      }
    ui.End();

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
        ui.MediaText("font.ui", _AgentTruncate(ui, "font.ui", label, width - 30), AGENT_LINK);
      ui.End();
    }

    for (size_t i = 0; i < tool.diffs.size(); i++) {
      const AcpToolDiff &diff = tool.diffs[i];
      std::string name = _AgentRelPath(agent, diff.path), stat;
      if (diff.old_text.empty()) {
        std::string key = diff.path + '\0' + diff.new_text;
        auto cached = view.whole_file_stats.find(key);
        if (cached == view.whole_file_stats.end()) {
          std::string whole;
          if (auto on_disk = FS::ReadRawFileString(diff.path)) {
            auto [added, removed] = _AgentDiffStat(_AgentWithoutCR(*on_disk), _AgentWithoutCR(diff.new_text));
            whole = "  +" + std::to_string(added) + " -" + std::to_string(removed);
          } else {
            whole = "  (new file)  +" + std::to_string(_AgentDiffStat("", diff.new_text).first);
          }
          cached = view.whole_file_stats.emplace(key, whole).first;
        }
        stat = cached->second;
      } else {
        auto [added, removed] = _AgentDiffStat(diff.old_text, diff.new_text);
        stat = "  +" + std::to_string(added) + " -" + std::to_string(removed);
      }
      // A long name is cut so the stats stay in view; with no room for both, the line is.
      F32 name_w = width - 30 - _AgentElementWidth(view, ui, MD_PLAIN, stat);
      bool both = name_w >= 60;
      ui.BeginRow();
        ui.SetID(TempStringBuf::Fmt("agent_diff_%zu_%zu", index, i).data);
        ui.SetDims(ui.DimProp(1), ui.DimAuto());
        ui.SetPointerCursor();
        ui.SetPadding(14, 1);
        if (ui.IsHovered()) ui.SetColor(AGENT_HOVER);
        if (ui.IsClicked()) _AgentOpenLocation(window, {diff.path, _AgentFirstDiffLine(diff.old_text, diff.new_text)});
        ui.MediaText("font.ui", both ? _AgentTruncate(ui, "font.ui", name, name_w)
                                     : _AgentTruncate(ui, "font.ui", name + stat, width - 30), AGENT_LINK);
        if (both) ui.MediaText("font.ui", stat, AGENT_LINK);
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
    // More of it than a tool card shows: it's what's being allowed.
    _AgentPutFoldedLines(view, ui, (U64)-1 - index, question, width - 20, AGENT_TEXT, QUESTION_LINES);
    if (has_review) {
      _AgentPutLines(ui, _AgentLines(view, ui, (U64)-200 - index,
                                     "Review the edit in its tab: Save allows it, with any hunks you rejected left out.",
                                     width - 20), AGENT_DIM);
    }
    // One per line: labels like "Yes, allow all edits during this session"
    // don't fit side by side. A label wider than the card wraps rather than
    // being cut: cut short, two choices could read alike.
    auto label_lines = [&](size_t k, const std::string &label) -> const std::vector<std::string> & {
      return _AgentLines(view, ui, (U64)-5000 - index * 64 - k, label, width - 16 - 16);
    };
    for (size_t i = 0; i < request.options.size(); i++) {
      const AcpPermissionOption &option = request.options[i];
      Rgba color = option.kind.rfind("reject", 0) == 0 ? AGENT_ERROR : AGENT_DONE;
      ui.InsertGap(0, 4);
      if (_AgentButtonLines(ui, label_lines(i, option.name.empty() ? option.id : option.name),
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
      if (_AgentButtonLines(ui, label_lines(request.options.size() + allow, label),
                            TempStringBuf::Fmt("agent_rule_%zu_%d", index, (int)allow).data,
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

struct AgentTurnChange {
  std::string path;
  std::pair<size_t, size_t> lines; // added, removed
  // The topmost line any of the turn's edits touched: where the file now first
  // differs. No edit of the turn starts above it, so none moved it, while the
  // first edit's own line can have been pushed down by a later edit above it.
  int first_line;
};

// The files the agent edited since the user's last prompt, in the order first
// touched, with the lines added and removed across the turn's edits.
static std::vector<AgentTurnChange> _AgentTurnChanges(const AcpClient &agent)
{
  std::vector<AgentTurnChange> files;
  size_t start = agent.entries.size();
  while (start > 0 && agent.entries[start - 1].kind != AcpEntryKind::USER) start--;
  for (size_t i = start; i < agent.entries.size(); i++) {
    const AcpEntry &entry = agent.entries[i];
    // Only a completed call changed the file; a rejected or failed one left it alone.
    if (entry.kind != AcpEntryKind::TOOL_CALL || entry.tool.status != "completed") continue;
    for (const AcpToolDiff &diff : entry.tool.diffs) {
      auto stat = _AgentDiffStat(diff.old_text, diff.new_text);
      int line = _AgentFirstDiffLine(diff.old_text, diff.new_text);
      auto file = std::find_if(files.begin(), files.end(), [&](const auto &f) { return f.path == diff.path; });
      if (file == files.end()) {
        files.push_back({diff.path, {0, 0}, line});
        file = files.end() - 1;
      }
      file->lines.first += stat.first;
      file->lines.second += stat.second;
      file->first_line = Math::Min(file->first_line, line);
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

// Find bar: the filter, how many entries match, and a copy of the whole transcript.
// Returns the lowercased filter ("" when closed or empty).
std::string AgentView::DrawFindBar(UiBuilder &ui, const AcpClient &agent)
{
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
  return needle;
}

void AgentView::DrawRecoveryNote(UiBuilder &ui, F32 width)
{
  if (!this->recovery_note.empty()) {
    ui.InsertGap(0, 6);
    ui.BeginColumn();
      ui.SetDims(ui.DimProp(1), ui.DimAuto());
      ui.SetPadding(8, 4);
      ui.SetColor(AGENT_CARD_BG);
      _AgentPutLines(ui, _AgentLines(*this, ui, (U64)-4000, this->recovery_note, width - 16), AGENT_DIM);
    ui.End();
  }
}

void AgentView::DrawTranscript(RedactorWindow &window, UiBuilder &ui, AcpClient &agent, const std::string &needle, F32 width)
{
  // Transcript.
  ui.BeginColumn();
    ui.SetID("agent_transcript");
    this->transcript_hash = ui.current->hash;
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
          std::string action = last_user && idle ? _AgentMessageActions(*this, ui, i, {"Copy", "Edit", "Retry"}, width - 16)
                                                 : _AgentMessageActions(*this, ui, i, {"Copy", "Edit"}, width - 16);
          if (action == "Copy") SDL_SetClipboardText(typed.c_str());
          else if (action == "Edit") { this->prompt_input.SetText(typed); this->prompt_input.cursor = typed.size(); }
          else if (action == "Retry") retry_text = typed;
          // Restore the files this prompt's edits changed (and those after it).
          const AcpCheckpoint *checkpoint = agent.CheckpointForEntry(i);
          if (checkpoint && !checkpoint->files.empty() && agent.state == AcpState::READY) {
            ui.InsertGap(0, 4);
            std::string rewind = TempStringBuf::Fmt("Rewind files (%zu)", checkpoint->files.size()).data;
            if (_AgentButton(ui, _AgentTruncate(ui, "font.ui", rewind, width - 16 - 16),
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
          if (_AgentMessageActions(*this, ui, i, {"Copy"}, width) == "Copy") SDL_SetClipboardText(reply.c_str());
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
  ui.End();
}

// The agent's open questions: the first of the cards under the transcript, so
// they don't take the transcript's minimum height (a card with a few options
// is taller than that) and the box scrolls them when it's capped.
void AgentView::DrawPermissions(RedactorWindow &window, UiBuilder &ui, AcpClient &agent, F32 width)
{
  // A new question shows from its top, even if the box was scrolled down; an
  // answered one puts the box back at its top (the cards scrolled past for it).
  if (agent.permissions.size() != this->permissions_shown) {
    if (FocusElement *box = window.focus.Get(this->bottom_hash)) box->scroll.y = 0;
  }
  this->permissions_shown = agent.permissions.size();
  for (size_t i = 0; i < agent.permissions.size(); i++) {
    ui.InsertGap(0, 8);
    size_t before = agent.permissions.size();
    _AgentPutPermission(*this, ui, agent, i, width,
                        _AgentReviewOpen(*this, agent.permissions[i].tool_call_id));
    if (agent.permissions.size() != before) break;
  }
}

void AgentView::DrawTurnChanges(RedactorWindow &window, UiBuilder &ui, AcpClient &agent, F32 width)
{
  // Files changed this turn: a click opens one, Review shows the turn's changes
  // to it hunk by hunk, Revert puts it back as it was before the turn.
  auto turn_changes = _AgentTurnChanges(agent);
  // And what the turn's commands changed, found at its end: measured once,
  // since the files have to be read for it.
  size_t turn_start = agent.entries.size();
  while (turn_start > 0 && agent.entries[turn_start - 1].kind != AcpEntryKind::USER) turn_start--;
  if (turn_start > 0 && !agent.checkpoints.empty() && agent.checkpoints.back().entry == turn_start - 1) {
    for (const AcpFileSnapshot &file : agent.checkpoints.back().files) {
      if (!file.by_command) continue;
      std::string key = "command\n" + std::to_string(turn_start) + "\n" + file.path;
      auto cached = this->whole_file_stats.find(key);
      if (cached == this->whole_file_stats.end()) {
        std::string now = FS::ReadRawFileString(file.path).value_or("");
        std::string before = _AgentWithoutCR(file.content);
        auto [added, removed] = _AgentDiffStat(before, _AgentWithoutCR(now));
        int line = _AgentFirstDiffLine(before, _AgentWithoutCR(now));
        cached = this->whole_file_stats.emplace(key, TempStringBuf::Fmt("%zu %zu %d", added, removed, line).data).first;
      }
      size_t added = 0, removed = 0;
      int line = 1;
      sscanf(cached->second.c_str(), "%zu %zu %d", &added, &removed, &line);
      turn_changes.push_back({file.path, {added, removed}, line});
    }
  }
  std::string revert_path, review_path; // acted on after the list: they add notices to the agent
  bool review_all = false;
  if (!turn_changes.empty()) {
    const size_t shown = 8;
    ui.InsertGap(0, 6);
    ui.BeginColumn();
      ui.SetDims(ui.DimProp(1), ui.DimAuto());
      ui.SetPadding(8, 4);
      ui.SetColor(AGENT_CARD_BG);
      ui.SetBorder(AGENT_BORDER);
      // As many as have Review below (TurnFilesToReview reads them: only on a click).
      size_t reviewable = 0;
      for (const auto &change : turn_changes) {
        std::error_code ec;
        if (agent.CanRevertFile(change.path) && std::filesystem::exists(change.path, ec)) reviewable++;
      }
      ui.BeginRow();
        ui.SetDims(ui.DimProp(1), ui.DimAuto());
        ui.BeginRow();
          ui.SetDims(ui.DimProp(1), ui.DimAuto());
          ui.MediaText("font.ui", std::to_string(turn_changes.size()) + (turn_changes.size() == 1 ? " file changed" : " files changed"), AGENT_DIM);
        ui.End();
        if (reviewable > 1 && _AgentButton(ui, "Review all", "agent_turn_review_all", AGENT_LINK)) review_all = true;
      ui.End();
      for (size_t i = 0; i < turn_changes.size() && i < shown; i++) {
        const auto &[path, lines, first_line] = turn_changes[i];
        std::string stat = "  +" + std::to_string(lines.first) + " -" + std::to_string(lines.second);
        bool can_revert = agent.CanRevertFile(path);
        std::error_code ec;
        bool can_review = can_revert && std::filesystem::exists(path, ec); // not a file the turn deleted
        // The name is cut to leave the stats and the buttons their room. When that
        // would leave too little of it, it has a line of its own above them.
        std::string name = _AgentRelPath(agent, path);
        F32 revert_w = (can_revert ? _AgentButtonWidth(*this, ui, "Revert") + 6 : 0) +
                       (can_review ? _AgentButtonWidth(*this, ui, "Review") + 6 : 0);
        F32 name_w = width - revert_w - _AgentElementWidth(*this, ui, MD_PLAIN, stat);
        bool own_line = name_w < Math::Min(_AgentElementWidth(*this, ui, MD_PLAIN, name), 100.0f);
        auto file_link = [&](const char *id_prefix, const std::string &text) {
          ui.BeginRow();
            ui.SetID(TempStringBuf::Fmt("%s%zu", id_prefix, i).data);
            ui.SetDims(ui.DimProp(1), ui.DimAuto());
            ui.SetPointerCursor();
            if (ui.IsHovered()) ui.SetColor(AGENT_HOVER);
            if (ui.IsClicked()) _AgentOpenLocation(window, {path, first_line});
            ui.MediaText("font.ui", text, AGENT_LINK);
          ui.End();
        };
        if (own_line) file_link("agent_turn_name_", _AgentTruncate(ui, "font.ui", name, width));
        ui.BeginRow();
          ui.SetDims(ui.DimProp(1), ui.DimAuto());
          file_link("agent_turn_file_", own_line ? stat.substr(2) : _AgentTruncate(ui, "font.ui", name, name_w) + stat);
          if (can_review) {
            ui.InsertGap(6, 0);
            if (_AgentButton(ui, "Review", TempStringBuf::Fmt("agent_turn_review_%zu", i).data, AGENT_LINK)) {
              review_path = path;
            }
          }
          if (can_revert) {
            ui.InsertGap(6, 0);
            if (_AgentButton(ui, "Revert", TempStringBuf::Fmt("agent_turn_revert_%zu", i).data, AGENT_DIM)) {
              revert_path = path;
            }
          }
        ui.End();
      }
      if (turn_changes.size() > shown) {
        ui.MediaText("font.ui", std::to_string(turn_changes.size() - shown) + " more", AGENT_DIM);
      }
    ui.End();
  }
  if (!revert_path.empty()) agent.RevertFile(revert_path);
  if (!review_path.empty()) _AgentOpenTurnReview(window, *this, agent, review_path);
  if (review_all) this->StartTurnReview(window, agent.TurnFilesToReview(false));
}

void AgentView::DrawRunning(UiBuilder &ui, AcpClient &agent, F32 width)
{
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
          std::string after = " · " + _AgentElapsed(item.started);
          if (row == 0 && child_total > 0) after += " · " + std::to_string(child_total) + (child_total == 1 ? " tool call" : " tool calls");
          // One line each: a long command is cut, keeping how long it has run.
          F32 label_w = width - 30 - (row > 0 ? 14 : 0) - _AgentElementWidth(*this, ui, MD_PLAIN, after);
          label = _AgentTruncate(ui, "font.ui", label, Math::Max(label_w, 40.0f)) + after;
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
}

void AgentView::DrawPlan(UiBuilder &ui, AcpClient &agent, F32 width)
{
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
}
