#pragma once

#include "AgentHost.hpp"
#include "Acp/AcpClient.hpp"
#include "Basics/Types.hpp"
#include "Redactor/MarkdownView.hpp"
#include "UI/Markdown.hpp"
#include "UI/TextArea.hpp"
#include "UI/TextInput.hpp"
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

struct Config;
struct RedactorApp;
struct RedactorWindow;
struct UiBuilder;
struct AcpClient;
struct AcpSlashCommand;

// The built-in agents, and agent_cmd from the config as "Custom" when set.
std::vector<AgentChoice> AgentChoices(const Config &config);

// The Agent sidebar panel: a chat with a coding agent spoken to over ACP
// (see Acp/AcpClient.hpp). One AgentView is one session: a window keeps several
// (RedactorWindow::agent_views), one tab each, and draws the active one. The
// client is started the first time the panel draws it.
struct AgentView
{
  U64 id = 0;                // unique per window; names its review tabs
  // The window's files and review tabs, filled when the window makes the view
  // (MakeAgentHost). The window owns its views and the host's functions capture
  // the window by reference, so a view must never outlive its window.
  AgentHost host;
  Box<AcpClient> client;     // null until started
  std::string choice;        // AgentChoice::name it runs
  std::string chosen_model;  // User's preferred model, re-applied across sessions
  // A background turn finished since the tab was last shown.
  bool finished_unseen = false;
  bool was_busy = false;
  bool was_waiting = false; // had a permission question open last frame
  // The agent exiting on its own: restarts in a row (it gives up after a few,
  // so one that dies at startup doesn't loop), and the session to reopen once
  // the restarted agent is ready.
  static constexpr int MAX_AUTO_RESTARTS = 3;
  int auto_restarts = 0;
  std::string resume_session;
  // What happened when a restarted agent came back, shown above the transcript
  // until the next prompt. The replay replaces the transcript, so this says why.
  std::string recovery_note;
  // Timestamped failures (errors, the agent exiting), oldest first. The
  // transcript's notices are replaced by a restart; this isn't.
  static constexpr size_t MAX_ERROR_LOG = 200;
  std::vector<std::string> error_log;
  // Moves the client's new failures into error_log.
  void CollectErrors();

  // The tab's label: the first prompt, else the agent's name.
  std::string Title() const;

  // Enter sends, Shift+Enter starts a new line.
  TextArea prompt_input;
  // Files and selections to send with the next prompt.
  std::vector<AcpAttachment> attachments;
  // Why the last send didn't join the queued prompt; shown under it.
  std::string queue_note;
  // Puts the client's queued prompt and its attachments back in the box
  // (ahead of what's typed there), so it isn't sent.
  void UnqueuePrompt(AcpClient &agent);
  U64 next_attachment_id = 1;
  // Thumbnails of attached images, by attachment id: a texture in the
  // window's resource pack, made when first drawn and freed once the
  // attachment is gone. An empty res_id: the bytes didn't decode.
  struct Thumbnail { std::string res_id; F32 w = 0, h = 0; };
  std::unordered_map<U64, Thumbnail> thumbnails;
  // The active editor's file / selected lines. False if there's none.
  bool AddCurrentFile();
  bool AddSelection();
  bool AttachFile(const std::string &path);

  // Sent prompts, oldest first. Up on the prompt's first line steps back
  // through them, Down forward again to what was being typed.
  std::vector<std::string> history;
  int history_pos = -1; // -1: not browsing
  std::string history_draft;

  // The "/" command popup, open while the prompt's first word starts with "/"
  // and the cursor is in it. Esc closes it until the text changes.
  size_t command_selected = 0;
  std::string command_query;     // the word it matched last, to start over at the top when it changes
  std::string command_dismissed; // the prompt text Esc was pressed on
  std::vector<U64> popup_rows;  // either popup's rows as drawn last frame (UI hashes)
  // A press on the popup mustn't take focus from the prompt, or the popup
  // (shown only while it has focus) would vanish before the click lands.
  bool KeepsPromptFocus(U64 hovered_hash) const;
  // Indices into agent.commands, best match first; empty: the popup is closed.
  std::vector<size_t> CommandMatches(const AcpClient &agent);
  // Puts "/name " in place of the typed word; `send` sends it right away
  // when the command takes no input.
  void CompleteCommand(RedactorWindow &window, const AcpSlashCommand &command, bool send);

  // The "@" file popup, open while the word at the cursor starts with "@":
  // picking a file attaches it and leaves "@path" in the prompt.
  std::vector<std::string> mention_files; // the project's files, relative to the agent's folder; gathered as the popup opens
  bool mention_open = false;
  size_t mention_selected = 0;
  std::string mention_query;
  std::string mention_dismissed;
  // Indices into mention_files, best match first; empty: the popup is closed.
  std::vector<size_t> MentionMatches(const AcpClient &agent);
  void CompleteMention(const AcpClient &agent, const std::string &rel_path);
  // The open dropdown: an index into the agent's config_options, or one of these.
  static constexpr int PICKER_NONE = -1;
  static constexpr int PICKER_AGENT = -2;
  static constexpr int PICKER_SESSIONS = -3; // earlier sessions, to reopen
  static constexpr int PICKER_RULES = -5;    // permission rules (a pick removes one) and what they answered
  static constexpr int PICKER_CONFIG = -6;   // the agent's memory / settings / MCP files, to open in tabs
  static constexpr int PICKER_USAGE = -4;    // token and cost breakdown (not choices)
  static constexpr int PICKER_TEMPLATES = -7; // saved prompts (a pick fills the prompt); the last row saves it
  static constexpr int PICKER_ERRORS = -8;   // what went wrong, kept across restarts; the last row clears it
  static constexpr int PICKER_CONTEXT = -9;  // what the next prompt carries (not choices)
  static constexpr int PICKER_MORE = -10;    // the rarely used header buttons; a pick opens that picker
  static constexpr int PICKER_RULE_EDIT = -11; // one permission rule (rule_edit): flip decision, widen, remove
  static constexpr int PICKER_ATTACH = -12;  // the footer's "+": the current file or the selection
  // "More" rows that do something rather than open a picker.
  static constexpr int MORE_FIND = -20;
  static constexpr int MORE_COMPACT = -21;
  static constexpr int MORE_CLEAR = -22;
  size_t rule_edit = 0;
  // How many of them History shows; "Show more" adds a page (and has the
  // agent send its next page once the ones it sent run out).
  static constexpr size_t SESSIONS_PAGE = 30;
  size_t sessions_shown = SESSIONS_PAGE;
  int open_picker = PICKER_NONE;
  // The open picker belongs to the footer under the prompt (an option chip,
  // "+", usage) and is drawn over it, not under the header.
  bool picker_below = false;
  // How many of the agent's options fit in the footer as chips, in order; the
  // rest are rows of "More". Worked out each frame before the header draws.
  size_t chips_shown = 0;
  F32 chip_cap = 0; // the widest a chip's value is drawn, so that they fit
  // The open picker has the keyboard (nothing behind the panel gets keys):
  // Up/Down and Tab/Shift+Tab move picker_highlight, Enter picks that row (on
  // the next frame, which knows the rows), Escape goes back a level
  // (PickerParent). The highlight starts on the current row; it's drawn only
  // once a key has moved it, so the mouse sees the list as before.
  int picker_highlight = 0;
  int highlight_for = PICKER_NONE; // the picker picker_highlight is a row of
  bool highlight_shown = false;
  bool highlight_scroll = false;   // moved by a key: scroll it into view
  bool pick_highlighted = false;   // Enter was pressed
  size_t picker_row_count = 0;     // rows drawn last frame
  U64 picker_box_hash = 0;         // a press outside it closes the picker
  static int PickerParent(int picker);
  // The panel is on screen with a picker open / with a picker or the
  // focused Find bar, which then take every key.
  bool PickerShown(const RedactorWindow &window) const;
  bool OwnsKeyboard(const RedactorWindow &window) const;
  // Before the shortcuts: the keys that move through, pick from and close the
  // open picker, and Escape for the Find bar. True if used.
  bool HandlePickerKey(RedactorWindow &window, SDL_Event &event);
  // A press outside the open picker closes it, and goes no further. True if so.
  bool PressOutsidePicker(RedactorWindow &window, F32 x, F32 y);

  // Set when the user sends a prompt: scroll down to it even if they had
  // scrolled up. Otherwise the transcript follows new output only while it's
  // already scrolled to the bottom.
  bool follow = true;
  // The cards under the transcript (permission questions, changed files, running,
  // plan, usage) scroll in a box of their own once they'd squeeze the transcript
  // below MIN_TRANSCRIPT_H. bottom_cap is that box's height (0: as tall as the
  // cards), kept from frame to frame; the hashes find last frame's sizes.
  F32 bottom_cap = 0;
  U64 transcript_hash = 0;
  U64 bottom_hash = 0;
  size_t permissions_shown = 0; // questions drawn last frame: one more or fewer scrolls the box to the top
  // Find in transcript: while open, only the entries containing the text show.
  // The newest turn's files still to review, one tab after another (Review
  // all, or at the end of a turn). reviews_total: in this run, 0 when none.
  std::vector<std::string> review_queue;
  size_t reviews_total = 0;
  bool review_next = false; // open the next next frame, not from inside the last one's on_finish
  void StartTurnReview(RedactorWindow &window, std::vector<std::string> paths);
  void ReviewNextTurnFile(RedactorWindow &window);
  void StopTurnReview();
  bool find_open = false;
  TextInput find_input;

  // Thoughts and tool output start collapsed; keyed by entry index.
  std::unordered_map<size_t, bool> expanded;
  // Long tool titles (commands) and permission questions shown whole, by
  // their wrap_cache key; they start cut to a few lines.
  std::unordered_set<U64> unfolded;
  // The plan card's folded-away completed steps are showing.
  bool plan_done_open = false;

  // Wrapped lines, keyed by entry index and part, rebuilt when the text or
  // the panel's width changes (measuring every line every frame adds up).
  struct WrapCache {
    std::string text;
    F32 width = 0;
    std::vector<std::string> lines;
  };
  std::unordered_map<U64, WrapCache> wrap_cache;

  // The same for markdown (replies, thinking, tool output): parsed and laid
  // out again only when the text (it streams in) or the width changes.
  // Replies drawn as markdown, cached per entry.
  MarkdownView markdown;

  // " +3 -1" for a diff with no old text (a write of the whole file), keyed by
  // path and new text: measured against the file on disk when first shown,
  // since once the agent has written it there's nothing left to compare.
  std::unordered_map<std::string, std::string> whole_file_stats;
  const AcpClient *cache_owner = nullptr;

  void Draw(RedactorWindow &window, UiBuilder &ui);
  // The pieces Draw is made of, top to bottom (AgentView_Pickers.cpp,
  // AgentView_Transcript.cpp, AgentView_Prompt.cpp). Those returning bool say
  // the agent was replaced: Draw stops there and draws the new one next frame.
  struct MoreEntry
  {
    std::string label;
    int picker; // a picker to open, an option's index, or a MORE_* action
  };
  std::vector<MoreEntry> MoreEntries(const AcpClient &agent) const;
  bool DrawHeader(UiBuilder &ui, AcpClient &agent, const std::vector<MoreEntry> &more_entries, F32 width); // true: "New"
  bool DrawPicker(RedactorWindow &window, UiBuilder &ui, AcpClient &agent, const std::vector<MoreEntry> &more_entries, F32 width);
  void PickerRows(UiBuilder &ui, const AcpClient &agent, const std::vector<AgentChoice> &choices,
                  const std::vector<MoreEntry> &more_entries, F32 width, std::vector<std::string> &picker_names, int &picker_current);
  bool HandlePick(RedactorWindow &window, AcpClient &agent, const std::vector<AgentChoice> &choices,
                  const std::vector<MoreEntry> &more_entries, int picked, int picker_current);
  std::string DrawFindBar(UiBuilder &ui, const AcpClient &agent); // the lowercased filter
  void DrawRecoveryNote(UiBuilder &ui, F32 width);
  void DrawTranscript(RedactorWindow &window, UiBuilder &ui, AcpClient &agent, const std::string &needle, F32 width);
  void DrawPermissions(RedactorWindow &window, UiBuilder &ui, AcpClient &agent, F32 width);
  void DrawTurnChanges(RedactorWindow &window, UiBuilder &ui, AcpClient &agent, F32 width);
  void DrawRunning(UiBuilder &ui, AcpClient &agent, F32 width);
  void DrawPlan(UiBuilder &ui, AcpClient &agent, F32 width);
  void BeginBottomCards(RedactorWindow &window, UiBuilder &ui);
  bool DrawStatus(RedactorWindow &window, UiBuilder &ui, AcpClient &agent, F32 width); // a failure, and Restart
  void DrawQueuedPrompt(UiBuilder &ui, AcpClient &agent, F32 width);
  void DrawCompletionPopups(RedactorWindow &window, UiBuilder &ui, AcpClient &agent, F32 width);
  void DrawAttachments(RedactorWindow &window, UiBuilder &ui, AcpClient &agent, F32 width);
  void DrawPromptRow(RedactorWindow &window, UiBuilder &ui, AcpClient &agent, F32 width);
  // Under the prompt, on one row: "+", the option chips, what the agent is
  // doing, and usage.
  void DrawFooter(UiBuilder &ui, AcpClient &agent, F32 width);
  size_t FittingChips(UiBuilder &ui, const AcpClient &agent, F32 width);
  void OpenFind();
  // Sends the prompt box's text. Returns false when it couldn't be sent.
  bool Submit(RedactorWindow &window);
  // Keys and text for the prompt while it has focus. True if used.
  bool HandleEvent(RedactorWindow &window, SDL_Event &event);
  // Text selected in a reply: a drag with the left button selects within the
  // reply it starts in, and Ctrl+C copies it (unless the prompt has focus).
  // The reply's key is the selection's; 0 when none.
  U64 selection_key = 0;
  MdSelection text_selection;
  bool selecting = false; // a drag is under way
  bool HandleSelection(RedactorWindow &window, SDL_Event &event);
};

// Starts (or restarts) an agent in the window's project folder: `choice`
// names an AgentChoice, empty for the current (or last used) one.
// The window's active session's.
void StartAgent(RedactorWindow &window, const std::string &choice = "");
// Opens another session in a new tab, started with the last used agent (or
// `choice`). False at MAX_AGENT_VIEWS.
bool NewAgentView(RedactorWindow &window, const std::string &choice = "");
// Closes the tab, with the reviews of its edits.
void CloseAgentView(RedactorWindow &window, size_t index);
// The panel: tab strip, then the active session.
void DrawAgentPanel(RedactorWindow &window, UiBuilder &ui);
F32 AgentOnlyPanelWidth(RedactorWindow &window);
// Called every frame for every session, shown or not.
void UpdateAgentViews(RedactorWindow &window);
static constexpr size_t MAX_AGENT_VIEWS = 8;
