#pragma once

// Client side of the Agent Client Protocol (https://agentclientprotocol.com):
// JSON-RPC over a coding agent's stdin/stdout, one message per line. Works
// with any ACP agent: `opencode acp`, Gemini CLI, Claude Code through its
// ACP adapter... This file only keeps the conversation's state; the Agent
// panel (Redactor/AgentView) draws it.

#include "Basics/Box.hpp"
#include "Basics/RefCnt.hpp"
#include "Basics/Types.hpp"
#include "LSP/JsonRpc.hpp"
#include <functional>
#include <optional>
#include <string>
#include <vector>

enum class AcpState
{
  STARTING,         // initialize sent
  CREATING_SESSION, // session/new sent
  READY,            // waiting for the user's prompt
  PROMPTING,        // session/prompt in flight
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
  AcpToolCall tool; // TOOL_CALL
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

struct AcpSlashCommand
{
  std::string name;
  std::string description;
};

struct AcpClientDelegates
{
  // fs/read_text_file: the open editor's text when there is one, so the agent
  // sees unsaved changes. nullopt when the file can't be read. Only agents
  // that read through the client call this; opencode (1.18) reads the disk.
  std::function<std::optional<std::string>(const std::string &path)> readTextFile;
  // fs/write_text_file: returns an error message, empty on success.
  std::function<std::string(const std::string &path, const std::string &content)> writeTextFile;
  // A tool call that edits files finished: these may have changed on disk
  // behind Redactor's back (agents that don't write through the client).
  std::function<void(const std::string &path)> fileChanged;
};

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

  std::vector<AcpConfigOption> config_options;

  std::vector<AcpEntry> entries;
  std::vector<AcpPlanEntry> plan; // latest plan; replaced as a whole on each update
  std::vector<AcpPermissionRequest> permissions;
  std::vector<AcpSlashCommand> commands;

  // Typed before the session was ready; sent as soon as it is.
  std::string queued_prompt;

  // Settings changed but not yet confirmed, to undo if the agent refuses.
  struct PendingChange {
    UZ rpc_id;
    std::string option_id;
    std::string old_value;
  };
  std::vector<PendingChange> pending_changes;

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

  // Returns false when the agent can't take a prompt now (one is in flight,
  // or the agent is gone).
  auto SendPrompt(const std::string &text) -> bool;
  // Stops the current turn; pending permission requests are answered cancelled.
  auto Cancel() -> void;
  // option_id empty: cancelled.
  auto AnswerPermission(size_t index, const std::string &option_id) -> void;
  auto SetConfigOption(size_t index, const std::string &value) -> void;

  auto IsBusy() const -> bool { return state == AcpState::STARTING || state == AcpState::CREATING_SESSION || state == AcpState::PROMPTING; }
  auto FindConfigOption(const std::string &category) -> AcpConfigOption *;
  auto FindToolCall(const std::string &id) -> AcpToolCall *;

  auto HandleMessage(JsonRpcMsg &msg) -> void;

private:
  auto AddNotice(std::string text) -> void;
  auto AppendChunk(AcpEntryKind kind, const std::string &text) -> void;
  auto HandleSessionUpdate(cJSON *update) -> void;
  auto HandleRequest(JsonRpcMsg &msg) -> void;
  auto HandleResponse(JsonRpcMsg &msg) -> void;
  auto ParseConfigOptions(cJSON *result) -> void;
  auto StartPrompt(const std::string &text) -> void;
};

// Text of an ACP content block: the text itself, or a short placeholder for
// images, audio and resources.
auto AcpContentText(cJSON *block) -> std::string;
