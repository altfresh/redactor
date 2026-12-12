#pragma once

// Client side of the Agent Client Protocol (https://agentclientprotocol.com):
// JSON-RPC over a coding agent's stdin/stdout, one message per line. Works
// with any ACP agent: `opencode acp`, Gemini CLI, Claude Code through its
// ACP adapter... This file only keeps the conversation's state; the Agent
// panel (Redactor/AgentView) draws it.

#include "Basics/Box.hpp"
#include "Basics/RefCnt.hpp"
#include "Basics/Types.hpp"
#include "Rpc/JsonRpc.hpp"
#include "UsageHistory.hpp"
#include <chrono>
#include <deque>
#include <functional>
#include <optional>
#include <map>
#include <string>
#include <vector>

enum class AcpState
{
  STARTING,         // initialize sent
  CREATING_SESSION, // session/new sent
  READY,            // waiting for the user's prompt
  PROMPTING,        // session/prompt in flight
  LOADING,          // session/load in flight: the agent replays the conversation
  FAILED,           // couldn't start, or the agent refused the session
  EXITED            // the agent process ended
};

struct AcpToolDiff
{
  std::string path;
  std::string old_text; // empty for a new file
  std::string new_text;
};

struct AcpLocation
{
  std::string path;
  int line = 0; // 1-based, 0: the file as a whole
};

struct AcpToolCall
{
  std::string id;
  std::string title;
  std::string kind;   // read, edit, delete, move, search, execute, think, fetch, other
  std::string status; // pending, in_progress, completed, failed
  std::vector<AcpLocation> locations;
  std::string text;   // text content blocks, joined
  std::vector<AcpToolDiff> diffs;
  std::string command;     // what an execute call runs, from its raw input when the agent sends it
  std::string command_cwd; // where it runs, if the agent says (opencode does)
  std::string parent_id;   // the subagent (Task) call this one runs inside, when the agent tags it (claude-agent-acp)
  std::chrono::steady_clock::time_point started; // when the agent first sent it
};

enum class AcpEntryKind
{
  USER,
  AGENT,
  THOUGHT,
  TOOL_CALL,
  NOTICE // from Redactor itself: errors, the agent exiting, a cancelled turn
};

struct AcpEntry
{
  AcpEntryKind kind = AcpEntryKind::AGENT;
  std::string text; // all kinds but TOOL_CALL
  std::string prompt; // USER, when sent from here: what was typed, without the "Attached:" line
  AcpToolCall tool; // TOOL_CALL
  std::string message_id; // chunks of one message share it; a new one starts a new entry
};

// An earlier session of this folder, from session/list.
struct AcpSessionInfo
{
  std::string id;
  std::string title;
  std::string updated_at; // ISO 8601, may be empty
};

struct AcpPlanEntry
{
  std::string content;
  std::string priority; // high, medium, low
  std::string status;   // pending, in_progress, completed
};

struct AcpPermissionOption
{
  std::string id;
  std::string name;
  std::string kind; // allow_once, allow_always, reject_once, reject_always
};

// A session/request_permission the agent is blocked on until it's answered.
struct AcpPermissionRequest
{
  RefCnt<JsonDocument> rpc_id; // copy of the request's id, echoed in the reply
  std::string tool_call_id;
  std::string title;
  std::vector<AcpPermissionOption> options;
};

struct AcpSelectOption
{
  std::string value;
  std::string name;
};

// A session setting the agent offers a choice for: mode, model, effort...
struct AcpConfigOption
{
  // Agents send these as configOptions (session/set_config_option). Older ones
  // expose only the model and the mode, set with session/set_model and
  // session/set_mode.
  enum class Api { CONFIG_OPTION, SET_MODEL, SET_MODE };

  std::string id;
  std::string name;
  std::string category; // mode, model, thought_level, or anything the agent invents
  std::string value;
  std::vector<AcpSelectOption> options;
  Api api = Api::CONFIG_OPTION;

  // The current value's display name.
  auto ValueName() const -> std::string;
};

// A file, or lines of one, sent along with a prompt.
struct AcpAttachment
{
  std::string path;   // absolute
  int first_line = 0; // 1-based; 0: the whole file
  int last_line = 0;
  // The content to embed (the editor's, unsaved changes included); null or empty: send a link.
  // Shared, so copying an attachment doesn't copy its content.
  RefCnt<const std::string> text; // the content to embed (the editor's, unsaved changes included); null or empty: send a link
  // An image: its bytes and type ("image/png"...), sent as an image block.
  // A pasted one has no path, only a name.
  std::string mime_type = {};
  RefCnt<const std::string> data;
  std::string name = {};
  U64 id = 0; // unique per attachment, for the UI to key things by (a thumbnail)

  // "main.cpp:10-20", relative to `cwd` when inside it.
  auto Label(const std::string &cwd) const -> std::string;
};

// A command the agent offers, run by sending a prompt that starts with
// "/name" (the agent parses it; there's no separate request).
struct AcpSlashCommand
{
  std::string name;
  std::string description;
  std::string hint; // what to type after it, e.g. "[issue description]"; empty: takes no input
};

// What the agent reported about the session's size and spend. Fields the agent
// never sent stay 0 / empty, and the view skips them.
struct AcpUsage
{
  U64 context_used = 0; // tokens in the context window now (usage_update)
  U64 context_size = 0; // the window's capacity; 0: unknown
  double cost = 0;
  std::string currency; // empty: no cost reported
  // Summed over the turns that reported them (the prompt response's usage).
  U64 input_tokens = 0;
  U64 output_tokens = 0;
  U64 cached_tokens = 0; // read from the cache
  U64 thought_tokens = 0;
  // What the usage history file already holds for this session (see
  // AcpClient::RecordUsage); only the difference gets added next time.
  struct Saved
  {
    U64 input_tokens = 0;
    U64 output_tokens = 0;
    U64 cached_tokens = 0;
    U64 thought_tokens = 0;
    double cost = 0;
  } saved;

  auto Any() const -> bool { return context_used || input_tokens || output_tokens || !currency.empty(); }
};

// A file the user saved during a turn: what they saved, shared with the
// editor's save rather than copied. Null when it wasn't kept (too large, or
// too many files): the file is still theirs, its content just unknown.
struct AcpUserSave
{
  std::string path; // canonical
  RefCnt<const std::string> content;
};

// A file as it was before the agent first touched it in a turn.
struct AcpFileSnapshot
{
  std::string path;
  bool existed = true; // false: the agent created it, so rewinding deletes it
  std::string content;
  std::string call_id;  // the edit it was taken for
  bool checked = false; // compared with that edit's diffs once it finished
  bool by_command = false; // changed by something other than an edit tool call (a command), found at the turn's end
};

// What a prompt is about to change: the files its edit tool calls touched, as
// they were before. Rewinding to it restores them. Files changed by shell
// commands aren't tracked (the agent doesn't say which).
struct AcpCheckpoint
{
  size_t entry = 0; // index of the prompt's USER entry
  std::vector<AcpFileSnapshot> files;
};

// Answers a kind of permission question without asking: the user said "always"
// (kept in the folder's .redactor/agent_permissions.json, so it outlives the
// session). Matches a tool call of `kind`; `command` non-empty: only one
// running exactly that command (or titled that), never a similar one.
struct AcpPermissionRule
{
  std::string kind;
  std::string command;
  bool allow = true;

  auto Describe() const -> std::string;
};

// A question a rule answered, for the user to look over.
struct AcpAutoDecision
{
  std::string title;
  bool allow = true;
};

struct AcpClientDelegates
{
  // fs/read_text_file: the open editor's text when there is one, so the agent
  // sees unsaved changes. nullopt when the file can't be read. Only agents
  // that read through the client call this; opencode (1.18) reads the disk.
  std::function<std::optional<std::string>(const std::string &path)> readTextFile;
  // fs/write_text_file: returns an error message, empty on success.
  std::function<std::string(const std::string &path, const std::string &content)> writeTextFile;
  // The user's version of an edit they changed before allowing it
  // (OverrideEditResult), in place of the agent's. Unlike writeTextFile it
  // never writes over unsaved changes in an open tab (the review was made
  // from the file, not from them): only the file gets it then, and
  // `unsaved_kept` is set. Returns an error message, empty on success.
  std::function<std::string(const std::string &path, const std::string &content, bool &unsaved_kept)> overrideEdit;
  // A tool call that edits files finished: these may have changed on disk
  // behind Redactor's back (agents that don't write through the client).
  std::function<void(const std::string &path)> fileChanged;
  // The agent asks before a tool call (tool: its card, with any diffs), and
  // the question went away: answered, cancelled, or the turn ended.
  std::function<void(const AcpPermissionRequest &request, const AcpToolCall *tool)> permissionAsked;
  std::function<void(const std::string &tool_call_id)> permissionSettled;
  // The project's changed files, to find what a turn's commands changed:
  // every file under `dir`'s git repository that differs from its last
  // commit or is untracked (absolute paths). nullopt: not in a repository.
  std::function<std::optional<std::vector<std::string>>(const std::string &dir)> changedFiles;
  // A file as its last commit has it; nullopt when it isn't in it.
  std::function<std::optional<std::string>(const std::string &path)> committedText;
};

// How long an ACP request waits for its answer, in ms (0: forever); the
// client's JsonRpc::timeout_for. See AcpClient.cpp for the reasoning.
auto AcpRequestTimeoutMs(std::string_view method) -> U64;

// The Node.js major version in a line Node prints after a fatal error
// ("Node.js v18.19.1"); 0 when the line isn't that.
auto AcpNodeMajorFromLine(std::string_view line) -> int;

struct AcpClient
{
  AcpState state = AcpState::STARTING;
  std::string status; // why it FAILED or EXITED
  std::string cwd;
  std::string command; // shown in messages, e.g. "opencode acp"

  std::string agent_name;
  std::string agent_version;
  std::string auth_hint; // from initialize's authMethods, shown when the session is refused
  std::string session_id;

  // Earlier sessions: listed with session/list, reopened with session/load
  // (the agent replays the conversation into the transcript).
  bool can_list_sessions = false;
  bool can_load_sessions = false;
  bool can_embed_context = false; // promptCapabilities.embeddedContext: file contents can go in the prompt
  bool can_send_images = false;   // promptCapabilities.image
  std::vector<AcpSessionInfo> sessions;
  bool sessions_loading = false;   // session/list in flight
  bool sessions_appending = false; // ... for the next page, added to the end
  std::string sessions_next_cursor; // where the next page starts; empty: no more

  std::vector<AcpConfigOption> config_options;
  std::string chosen_model; // User's preferred model, re-applied across session/new and session/load
  // Option id -> value the user last picked (model, mode, effort...). Re-applied
  // after session/new and session/load, and copied into new sessions of the same agent.
  std::map<std::string, std::string> wanted_options;
  auto ReapplyChosenModel() -> void;

  std::vector<AcpEntry> entries;
  std::vector<AcpPlanEntry> plan; // latest plan; replaced as a whole on each update
  std::vector<AcpPermissionRequest> permissions;
  std::vector<AcpSlashCommand> commands;
  AcpUsage usage;
  // The per-user file every session's usage is added to when a turn ends.
  // Empty: not recorded (the app sets it; tests leave it alone).
  std::string usage_history_path;
  // A copy of the file for drawing (no file I/O there): read by LoadUsageHistory,
  // refreshed by each RecordUsage.
  UsageHistory usage_history;
  auto LoadUsageHistory() -> void { this->usage_history = UsageHistory::Load(this->usage_history_path); }
  // Adds what `usage` gained since the last call to the history file, under
  // `today` ("YYYY-MM-DD"). Called at the end of each turn.
  auto RecordUsage(const std::string &today) -> void;
  std::vector<AcpPermissionRule> permission_rules;
  std::vector<AcpAutoDecision> auto_decisions; // this session's, oldest first
  // One per prompt sent in this session (not for replayed history), oldest first.
  std::vector<AcpCheckpoint> checkpoints;
  // This turn's tool calls the user was asked about (not answered by a rule).
  std::vector<std::string> asked_calls;
  // The project's changed files when the turn started, as they were then:
  // compared with them at its end to find what its commands changed.
  std::vector<AcpFileSnapshot> changed_at_start;
  bool tracking_commands = false; // changedFiles answered when the turn started
  // What the user saved in the project during this turn, the latest per file.
  std::vector<AcpUserSave> user_saves;

  // Sent while the agent couldn't take it (starting, opening a session, or
  // mid-turn); sent as soon as it can. Cancel() drops it.
  std::string queued_prompt;
  std::vector<AcpAttachment> queued_attachments;

  // Things the agent should know that happened outside its view (the user
  // changed its edit), sent with the next prompt.
  std::vector<std::string> context_notes;

  // The user accepted an edit after changing it: once the agent has applied
  // its own version, `text` replaces it.
  struct EditOverride {
    std::string tool_call_id;
    std::string path;
    std::string text;
  };
  std::vector<EditOverride> edit_overrides;

  // Settings changed but not yet confirmed, to undo if the agent refuses.
  struct PendingChange {
    UZ rpc_id;
    std::string option_id;
    std::string old_value;
  };
  std::vector<PendingChange> pending_changes;

  // Failures since the view last took them (the view keeps the log: the
  // transcript is replaced when a session loads or the agent restarts).
  std::vector<std::string> new_errors;

  // The agent's recent stderr lines not reported yet; see CollectStderr.
  static constexpr UZ STDERR_TAIL_LINES = 30;
  std::deque<std::string> stderr_tail;
  UZ stderr_dropped = 0;

  // A Node.js agent's oldest Node (0: not one). When it dies on an older
  // Node, which its stderr names, the error says that instead of only "exited".
  int min_node_major = 0;
  bool node_hint_given = false;

  // Bumped on every change, so the view can follow new output.
  U64 revision = 0;

  AcpClientDelegates delegates;
  Box<JsonRpc> rpc;

  // Starts `args` in work_dir (absolute) and opens a session there. Empty args start nothing;
  // tests then feed rpc->shared->msg_out and read rpc->shared->msg_in.
  AcpClient(std::vector<std::string> args, std::string work_dir);
  ~AcpClient();

  AcpClient(const AcpClient &) = delete;
  AcpClient &operator=(const AcpClient &) = delete;

  // Handles everything the agent sent since the last call. Main thread.
  auto Update() -> void;

  // Sent now when the agent is ready, else queued (a second one joins the
  // queued prompt). Returns false when the agent is gone, or when the queued
  // prompt or this one is a command: those aren't merged.
  auto SendPrompt(const std::string &text, std::vector<AcpAttachment> attachments = {}) -> bool;
  // Stops the current turn and drops the queued prompt; pending permission
  // requests are answered cancelled.
  auto Cancel() -> void;
  auto DropQueuedPrompt() -> void;
  // option_id empty: cancelled.
  auto AnswerPermission(size_t index, const std::string &option_id) -> void;
  // Answers the request about this tool call with its first allow (or reject)
  // option, preferring the one-time kind. False if there's no such request.
  auto AnswerPermissionFor(const std::string &tool_call_id, bool allow) -> bool;
  auto OverrideEditResult(const std::string &tool_call_id, const std::string &path, std::string text) -> void;
  auto SetConfigOption(size_t index, const std::string &value) -> void;
  // Asks for this folder's earlier sessions (into `sessions`); `more`: the
  // next page (if there is one), added to the end.
  auto ListSessions(bool more = false) -> void;
  // Puts the files back as they were before the prompt `checkpoints[index]`
  // and forgets it and the later ones; the agent is told with the next prompt.
  // Only between turns. Returns the number of files restored, -1 if not now.
  auto Rewind(size_t index) -> int;
  // Puts one file back as it was before the newest prompt's edits, and forgets
  // that file's snapshot. Only the newest checkpoint, between turns.
  auto CanRevertFile(const std::string &path) const -> bool;
  auto RevertFile(const std::string &path) -> bool;
  // The newest prompt's snapshot of `path`, while it can be reverted (as above).
  auto TurnSnapshot(const std::string &path) const -> const AcpFileSnapshot *;
  // The files the newest prompt changed and that are still there to review,
  // in the order it first touched them. `unseen_only`: leaves out those whose
  // every edit the user was asked about.
  auto TurnFilesToReview(bool unseen_only) const -> std::vector<std::string>;
  // The user saved `content` to `path` (in the editor). During a turn, a file
  // still as they saved it at the turn's end is theirs, not a command's.
  // Files outside the project (cwd) are ignored: git won't list them.
  auto NoteUserSave(const std::string &path, RefCnt<const std::string> content) -> void;
  // Writes `kept`: what the user kept of the newest prompt's edits to `path`
  // after reviewing them. `turn_entry` is that prompt's USER entry and
  // `reviewed` the file as the review showed it. Nothing kept is a Revert; all
  // of it, nothing to write. Refused, with a notice, when another prompt or a
  // change to the file came since. The agent is told with the next prompt.
  auto KeepReviewedTurnFile(const std::string &path, size_t turn_entry, const std::string &reviewed,
                            const std::string &kept) -> bool;
  auto CheckpointForEntry(size_t entry) const -> const AcpCheckpoint *;
  // Tool calls that haven't finished, oldest first. They can outlive the turn
  // that started them (a command run in the background), so this is not the same as busy.
  auto UnfinishedToolCalls() const -> std::vector<const AcpToolCall *>;
  auto ToolCallChildCount(const std::string &parent_id) const -> size_t; // calls tagged as run inside parent_id
  // Rules are saved as they change. Adding the same rule again does nothing.
  auto AddPermissionRule(AcpPermissionRule rule) -> void;
  auto RemovePermissionRule(size_t index) -> void;
  // Replaces a rule (flip its decision, widen its scope). If another rule already
  // has the new kind and command, that one is dropped so there are no duplicates.
  // Returns where the rule is now: dropping an earlier duplicate shifts it down.
  auto UpdatePermissionRule(size_t index, AcpPermissionRule rule) -> size_t;
  // The rule for answering "always" about this question, or none (a kind
  // that may do anything, like running commands, is limited to this exact call).
  auto RuleForRequest(const AcpPermissionRequest &request, bool allow) const -> std::optional<AcpPermissionRule>;
  // Switches to an earlier session; only between turns. False if not now.
  auto LoadSession(const std::string &id) -> bool;

  auto IsBusy() const -> bool
  {
    return state == AcpState::STARTING || state == AcpState::CREATING_SESSION || state == AcpState::PROMPTING ||
           state == AcpState::LOADING;
  }
  auto FindConfigOption(const std::string &category) -> AcpConfigOption *;
  auto FindToolCall(const std::string &id) -> AcpToolCall *;

  auto HandleMessage(JsonRpcMsg &msg) -> void;
  // A line in the transcript from the editor, not the agent.
  auto AddNotice(std::string text) -> void;

private:
  auto UpdateState() -> void;
  auto CollectStderr() -> void;
  auto AddError(std::string text) -> void; // a notice that is also recorded in new_errors
  auto SnapshotToolPaths(const AcpToolCall &call) -> void;
  auto CheckSnapshots(const AcpToolCall &call) -> void;
  auto NoteChangesAtStart() -> void;
  auto AddCommandChanges() -> void;
  auto RulesPath() const -> std::string;
  auto LoadPermissionRules() -> void;
  auto SavePermissionRules() const -> void;
  auto MatchPermissionRule(const AcpToolCall &call, const std::string &title) const -> const AcpPermissionRule *;
  auto AppendChunk(AcpEntryKind kind, const std::string &text, const std::string &message_id) -> void;

  // What LoadSession replaced, put back if the load fails.
  struct Stash {
    std::string session_id;
    std::vector<AcpEntry> entries;
    std::vector<AcpConfigOption> config_options;
    AcpUsage usage;
  };
  Stash before_load;
  auto HandleSessionUpdate(cJSON *update) -> void;
  auto HandleRequest(JsonRpcMsg &msg) -> void;
  auto HandleResponse(JsonRpcMsg &msg) -> void;
  auto ParseConfigOptions(cJSON *result) -> void;
  auto ClearPermissions() -> void;
  auto ApplyEditOverrides(const std::string &tool_call_id) -> void; // empty: all
  auto StartPrompt(const std::string &text, const std::vector<AcpAttachment> &attachments) -> void;
  auto SendQueuedPrompt() -> void;
};

// Text of an ACP content block: the text itself, or a short placeholder for
// images, audio and resources.
auto AcpContentText(cJSON *block) -> std::string;

// Indices of the commands matching `query` (what follows the "/"), best
// first: name starts with it, then a plugin command's own name does
// ("figma-use" for "figma:figma-use"), then the name contains it. Ignores case.
auto AcpMatchCommands(const std::vector<AcpSlashCommand> &commands, std::string_view query) -> std::vector<size_t>;

// The whole file after the tool call's diffs for `path` are applied to
// `original`. Agents send diffs as anything from a replaced snippet to the
// whole file; nullopt when a snippet isn't found exactly once.
auto AcpApplyDiffs(std::string original, const std::vector<AcpToolDiff> &diffs,
                   const std::string &path) -> std::optional<std::string>;
