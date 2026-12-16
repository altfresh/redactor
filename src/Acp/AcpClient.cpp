#include "AcpClient.hpp"
#include "Doctor/Doctor.hpp"
#include "Basics/Base64.hpp"
#include "LSP/JsonWriter.hpp"
#include "cJSON.h"
#include <algorithm>
#include <cctype>
#include <filesystem>
#include "Basics/FS.hpp"
#include "UsageHistory.hpp"
#include <ctime>

static Doctor::LogContext _ACPAt()
{
  return Doctor::At("ACP");
}

// JSON-RPC error codes ACP uses besides the standard ones.
static constexpr int ACP_AUTH_REQUIRED = -32000;
static constexpr int ACP_RESOURCE_NOT_FOUND = -32002;
static constexpr int JSONRPC_METHOD_NOT_FOUND = -32601;
static constexpr int JSONRPC_INTERNAL_ERROR = -32603;

// The timeouts are there so a hung agent can't leave the panel waiting
// forever ("Starting...", a session that never opens, a setting never
// confirmed), not to cut real work short:
//   session/prompt   none: a turn can run for many minutes, and the user
//                    can stop it (session/cancel)
//   initialize       5 min: the agent may be fetched or set up first (npx)
//   session/new      5 min: it may sign in or start MCP servers
//   session/load     5 min: it replays the whole conversation
//   everything else  1 min (session/list, setting changes)
// A request that times out takes its method's error path in HandleResponse.
auto AcpNodeMajorFromLine(std::string_view line) -> int
{
  while (!line.empty() && (line.back() == ' ' || line.back() == '\t')) line.remove_suffix(1);
  constexpr std::string_view prefix = "Node.js v";
  if (!line.starts_with(prefix)) return 0;
  line.remove_prefix(prefix.size());
  int major = 0;
  UZ i = 0;
  for (; i < line.size() && line[i] >= '0' && line[i] <= '9' && i < 4; i++) major = major * 10 + (line[i] - '0');
  if (i == 0 || (i < line.size() && line[i] != '.')) return 0;
  return major;
}

auto AcpRequestTimeoutMs(std::string_view method) -> U64
{
  if (method == "session/prompt") return 0;
  if (method == "initialize" || method == "session/new" || method == "session/load") return 300'000;
  return 60'000;
}

static auto _Str(const cJSON *obj, const char *key) -> std::string
{
  const char *value = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(obj, key));
  return value ? value : "";
}

static auto _Count(const cJSON *obj, const char *key) -> U64
{
  cJSON *value = cJSON_GetObjectItemCaseSensitive(obj, key);
  return cJSON_IsNumber(value) && value->valuedouble > 0 ? (U64)value->valuedouble : 0;
}

static auto _ErrorMessage(const cJSON *error) -> std::string
{
  std::string message = _Str(error, "message");
  cJSON *data = cJSON_GetObjectItemCaseSensitive(error, "data");
  if (cJSON_IsString(data)) {
    message += ": ";
    message += data->valuestring;
  } else if (cJSON_IsObject(data) && !_Str(data, "message").empty()) {
    message += ": " + _Str(data, "message");
  }
  return message.empty() ? "unknown error" : message;
}

static auto _ErrorCode(const cJSON *error) -> int
{
  cJSON *code = cJSON_GetObjectItemCaseSensitive(error, "code");
  return cJSON_IsNumber(code) ? code->valueint : 0;
}

auto AcpContentText(cJSON *block) -> std::string
{
  std::string type = _Str(block, "type");
  if (type == "text") {
    return _Str(block, "text");
  }
  if (type == "resource_link") {
    std::string name = _Str(block, "name");
    return "[" + (name.empty() ? _Str(block, "uri") : name) + "]";
  }
  if (type == "resource") {
    cJSON *resource = cJSON_GetObjectItemCaseSensitive(block, "resource");
    std::string text = _Str(resource, "text");
    return text.empty() ? "[" + _Str(resource, "uri") + "]" : text;
  }
  if (type == "image") {
    return "[image]";
  }
  if (type == "audio") {
    return "[audio]";
  }
  return "";
}

AcpClient::AcpClient(std::vector<std::string> args, std::string work_dir)
  : cwd(std::move(work_dir))
{
  for (const auto &arg : args) {
    if (!this->command.empty()) this->command += ' ';
    this->command += arg;
  }

  this->rpc = Box<JsonRpc>::Make(std::move(args), JsonRpcFraming::NEWLINE, this->cwd);
  this->rpc->timeout_for = AcpRequestTimeoutMs;
  this->LoadPermissionRules();

  JsonWriter writer;
  writer.BeginObject();
    writer.Key("protocolVersion").Number(1);
    writer.Key("clientCapabilities").BeginObject();
      writer.Key("fs").BeginObject();
        writer.Key("readTextFile").Bool(true);
        writer.Key("writeTextFile").Bool(true);
      writer.EndObject();
      writer.Key("terminal").Bool(false);
    writer.EndObject();
    writer.Key("clientInfo").BeginObject();
      writer.Key("name").String("redactor");
      writer.Key("title").String("Redactor");
      writer.Key("version").String("0");
    writer.EndObject();
  writer.EndObject();
  this->rpc->Send(JsonRpcMsg::Kind::REQUEST, "initialize", writer);
}

AcpClient::~AcpClient()
{
  // The app may be tearing down what the delegates touch.
  this->delegates = {};
  // Don't leave the agent blocked on questions nobody will answer; the
  // process is killed with the JsonRpc right after anyway.
  if (this->state == AcpState::PROMPTING) {
    this->Cancel();
  }
}

// The agent's stderr is mostly routine noise, so it only reaches the error log
// (and turns the Log button red) next to a failure: the recent lines go in just
// before the failures that are waiting in new_errors, or after the agent is gone.
auto AcpClient::CollectStderr() -> void
{
  std::vector<std::string> lines;
  UZ dropped = this->rpc->shared->TakeStderr(lines);
  this->stderr_tail.insert(this->stderr_tail.end(), std::make_move_iterator(lines.begin()),
                           std::make_move_iterator(lines.end()));
  this->stderr_dropped += dropped;
  while (this->stderr_tail.size() > STDERR_TAIL_LINES) {
    this->stderr_tail.pop_front();
    this->stderr_dropped++;
  }

  bool gone = this->state == AcpState::FAILED || this->state == AcpState::EXITED;
  if (this->stderr_tail.empty() || (this->new_errors.empty() && !gone)) {
    return;
  }
  // Node's last words name its version: too old for the agent, say so.
  int node_major = 0;
  if (gone && this->min_node_major > 0 && !this->node_hint_given) {
    for (const std::string &line : this->stderr_tail) {
      if (int major = AcpNodeMajorFromLine(line)) node_major = major;
    }
  }
  std::vector<std::string> report;
  if (this->stderr_dropped > 0) {
    report.push_back("stderr: (" + std::to_string(this->stderr_dropped) + " earlier lines skipped)");
  }
  for (std::string &line : this->stderr_tail) {
    report.push_back("stderr: " + std::move(line));
  }
  this->stderr_tail.clear();
  this->stderr_dropped = 0;
  this->new_errors.insert(this->new_errors.begin(), std::make_move_iterator(report.begin()),
                          std::make_move_iterator(report.end()));
  if (node_major > 0 && node_major < this->min_node_major) {
    this->node_hint_given = true;
    this->status = "The agent needs Node.js " + std::to_string(this->min_node_major) + " or newer; it ran on Node.js " +
                   std::to_string(node_major) + ". Install a newer Node and restart Redactor.";
    this->AddError(this->status);
  }
}

auto AcpClient::Update() -> void
{
  this->UpdateState();
  this->CollectStderr();
}

auto AcpClient::UpdateState() -> void
{
  JsonRpcMsg msg;
  while (this->rpc->Recv(msg)) {
    this->HandleMessage(msg);
  }

  if (this->state == AcpState::FAILED || this->state == AcpState::EXITED) {
    return;
  }
  if (!this->rpc->shared->is_command_valid && !this->command.empty()) {
    this->state = AcpState::FAILED;
    this->status = "Couldn't start `" + this->command + "`. Is it installed and on PATH? "
                   "Set agent_cmd in redactor.toml to use another agent.";
    this->new_errors.push_back(this->status);
    this->revision++;
  } else if (this->rpc->HasExited()) {
    this->state = AcpState::EXITED;
    this->status = "The agent exited.";
    this->new_errors.push_back(this->status);
    this->ClearPermissions();
    this->edit_overrides.clear(); // nothing applied them; don't write over the files later
    this->AddNotice(this->status);
  }
}

auto AcpClient::HandleMessage(JsonRpcMsg &msg) -> void
{
  switch (msg.kind) {
  case JsonRpcMsg::Kind::RESPONSE:
    this->HandleResponse(msg);
    break;
  case JsonRpcMsg::Kind::REQUEST:
    this->HandleRequest(msg);
    break;
  case JsonRpcMsg::Kind::NOTIFICATION:
    if (msg.method == "session/update") {
      std::string session = _Str(msg.params, "sessionId");
      if (session == this->session_id) {
        this->HandleSessionUpdate(cJSON_GetObjectItemCaseSensitive(msg.params, "update"));
      }
    }
    break;
  }
}

auto AcpClient::HandleResponse(JsonRpcMsg &msg) -> void
{
  if (msg.method == "initialize") {
    if (msg.error) {
      this->state = AcpState::FAILED;
      this->status = (msg.timed_out ? "The agent didn't start: " : "The agent refused to start: ") +
                     _ErrorMessage(msg.error);
      this->new_errors.push_back(this->status);
      this->revision++;
      return;
    }
    cJSON *info = cJSON_GetObjectItemCaseSensitive(msg.params, "agentInfo");
    this->agent_name = _Str(info, "title");
    if (this->agent_name.empty()) this->agent_name = _Str(info, "name");
    this->agent_version = _Str(info, "version");

    cJSON *caps = cJSON_GetObjectItemCaseSensitive(msg.params, "agentCapabilities");
    this->can_load_sessions = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(caps, "loadSession"));
    cJSON *prompt_caps = cJSON_GetObjectItemCaseSensitive(caps, "promptCapabilities");
    this->can_embed_context = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(prompt_caps, "embeddedContext"));
    this->can_send_images = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(prompt_caps, "image"));
    cJSON *session_caps = cJSON_GetObjectItemCaseSensitive(caps, "sessionCapabilities");
    this->can_list_sessions = cJSON_GetObjectItemCaseSensitive(session_caps, "list") != nullptr;

    cJSON *auth_methods = cJSON_GetObjectItemCaseSensitive(msg.params, "authMethods");
    cJSON *method;
    cJSON_ArrayForEach(method, auth_methods) {
      std::string hint = _Str(method, "description");
      if (hint.empty()) hint = _Str(method, "name");
      if (!hint.empty()) {
        this->auth_hint = hint;
        break;
      }
    }

    JsonWriter writer;
    writer.BeginObject();
      writer.Key("cwd").String(this->cwd);
      writer.Key("mcpServers").BeginArray();
      writer.EndArray();
    writer.EndObject();
    this->rpc->Send(JsonRpcMsg::Kind::REQUEST, "session/new", writer);
    this->state = AcpState::CREATING_SESSION;
    this->revision++;
  } else if (msg.method == "session/new") {
    if (msg.error) {
      this->state = AcpState::FAILED;
      this->status = "Couldn't open a session: " + _ErrorMessage(msg.error);
      if (_ErrorCode(msg.error) == ACP_AUTH_REQUIRED && !this->auth_hint.empty()) {
        this->status += ". " + this->auth_hint;
      }
      this->new_errors.push_back(this->status);
      this->revision++;
      return;
    }
    this->session_id = _Str(msg.params, "sessionId");
    this->ParseConfigOptions(msg.params);
    this->ReapplyChosenModel();
    this->state = AcpState::READY;
    this->revision++;
    this->SendQueuedPrompt();
  } else if (msg.method == "session/list") {
    this->sessions_loading = false;
    if (msg.error) {
      _ACPAt().Error("session/list failed: %s", _ErrorMessage(msg.error).c_str());
    } else {
      if (!this->sessions_appending) this->sessions.clear();
      cJSON *item;
      cJSON_ArrayForEach(item, cJSON_GetObjectItemCaseSensitive(msg.params, "sessions")) {
        this->sessions.push_back({_Str(item, "sessionId"), _Str(item, "title"), _Str(item, "updatedAt")});
      }
      this->sessions_next_cursor = _Str(msg.params, "nextCursor");
    }
    this->sessions_appending = false;
    this->revision++;
  } else if (msg.method == "session/load") {
    if (msg.error) {
      // Back to the session that was open before.
      this->session_id = std::move(this->before_load.session_id);
      this->entries = std::move(this->before_load.entries);
      this->config_options = std::move(this->before_load.config_options);
      this->usage = std::move(this->before_load.usage);
      this->AddError("Couldn't open that session: " + _ErrorMessage(msg.error));
    } else {
      this->ParseConfigOptions(msg.params);
      this->ReapplyChosenModel();
    }
    this->before_load = {};
    this->state = AcpState::READY;
    this->revision++;
    this->SendQueuedPrompt();
  } else if (msg.method == "session/prompt") {
    if (this->state == AcpState::PROMPTING) {
      this->state = AcpState::READY;
    }
    this->ClearPermissions();
    // Edits the user changed but whose tool call never reported finishing.
    this->ApplyEditOverrides("");
    this->AddCommandChanges(); // before a queued prompt starts the next turn
    if (msg.error) {
      this->AddError("Error: " + _ErrorMessage(msg.error));
      this->SendQueuedPrompt();
      return;
    }
    if (cJSON *used = cJSON_GetObjectItemCaseSensitive(msg.params, "usage")) {
      this->usage.input_tokens += _Count(used, "inputTokens");
      this->usage.output_tokens += _Count(used, "outputTokens");
      this->usage.cached_tokens += _Count(used, "cachedReadTokens");
      this->usage.thought_tokens += _Count(used, "thoughtTokens");
      this->revision++;
    }
    this->RecordUsage(UsageHistory::DateOf(std::time(nullptr)));
    std::string stop = _Str(msg.params, "stopReason");
    if (stop == "cancelled") {
      this->AddNotice("Stopped.");
    } else if (stop == "max_tokens") {
      this->AddNotice("Stopped: the response hit the token limit.");
    } else if (stop == "max_turn_requests") {
      this->AddNotice("Stopped: too many requests in one turn.");
    } else if (stop == "refusal") {
      this->AddNotice("The agent refused to continue.");
    }
    this->revision++;
    // Stop dropped what was queued before it, so this was sent after.
    this->SendQueuedPrompt();
  } else if (msg.method == "session/set_config_option" || msg.method == "session/set_model" ||
             msg.method == "session/set_mode") {
    // Each change was shown right away; put back the old value if refused.
    cJSON *id = cJSON_GetObjectItemCaseSensitive(msg.json, "id");
    auto pending = std::find_if(this->pending_changes.begin(), this->pending_changes.end(),
      [&](const PendingChange &change) { return cJSON_IsNumber(id) && change.rpc_id == (UZ)id->valuedouble; });
    if (msg.error) {
      if (pending != this->pending_changes.end()) {
        for (auto &option : this->config_options) {
          if (option.id == pending->option_id) option.value = pending->old_value;
        }
      }
      this->AddError("Couldn't change the setting: " + _ErrorMessage(msg.error));
    } else {
      // set_config_option answers with every option, as some depend on others
      // (a model's effort levels).
      this->ParseConfigOptions(msg.params);
    }
    if (pending != this->pending_changes.end()) this->pending_changes.erase(pending);
    this->revision++;
  } else if (msg.error) {
    _ACPAt().Error("%s failed: %s", msg.method.c_str(), _ErrorMessage(msg.error).c_str());
  }
}

auto AcpClient::HandleRequest(JsonRpcMsg &msg) -> void
{
  if (msg.method == "session/request_permission") {
    AcpPermissionRequest request;
    request.rpc_id = RefCnt<JsonDocument>::Make(cJSON_Duplicate(msg.id, cJSON_True));
    cJSON *tool = cJSON_GetObjectItemCaseSensitive(msg.params, "toolCall");
    request.tool_call_id = _Str(tool, "toolCallId");
    request.title = _Str(tool, "title");
    if (request.title.empty()) {
      if (AcpToolCall *call = this->FindToolCall(request.tool_call_id)) {
        request.title = call->title;
      }
    }
    cJSON *option;
    cJSON_ArrayForEach(option, cJSON_GetObjectItemCaseSensitive(msg.params, "options")) {
      request.options.push_back({_Str(option, "optionId"), _Str(option, "name"), _Str(option, "kind")});
    }
    // The tool call it's about may arrive only here.
    if (tool && !request.tool_call_id.empty()) {
      JsonDocument doc(cJSON_Duplicate(tool, cJSON_True));
      cJSON *update = doc.root;
      cJSON_AddStringToObject(update, "sessionUpdate",
                              this->FindToolCall(request.tool_call_id) ? "tool_call_update" : "tool_call");
      this->HandleSessionUpdate(update);
    }
    // A rule the user made answers it.
    if (const AcpToolCall *call = this->FindToolCall(request.tool_call_id)) {
      if (const AcpPermissionRule *rule = this->MatchPermissionRule(*call, request.title)) {
        bool allow = rule->allow;
        std::string title = request.title.empty() ? call->title : request.title;
        this->permissions.push_back(std::move(request));
        if (this->AnswerPermissionFor(call->id, allow)) {
          this->auto_decisions.push_back({std::move(title), allow});
          this->revision++;
          return;
        }
        // No option of that kind: ask after all.
        AcpPermissionRequest asked = std::move(this->permissions.back());
        this->permissions.pop_back();
        request = std::move(asked);
      }
    }
    this->asked_calls.push_back(request.tool_call_id);
    this->permissions.push_back(std::move(request));
    this->revision++;
    if (this->delegates.permissionAsked) {
      const AcpPermissionRequest &asked = this->permissions.back();
      this->delegates.permissionAsked(asked, this->FindToolCall(asked.tool_call_id));
    }
  } else if (msg.method == "fs/read_text_file") {
    std::string path = _Str(msg.params, "path");
    std::optional<std::string> content;
    if (this->delegates.readTextFile) {
      content = this->delegates.readTextFile(path);
    }
    if (!content) {
      this->rpc->RespondError(msg.id, ACP_RESOURCE_NOT_FOUND, "Can't read " + path);
      return;
    }

    // line is 1-based; both it and limit are optional.
    cJSON *line_item = cJSON_GetObjectItemCaseSensitive(msg.params, "line");
    cJSON *limit_item = cJSON_GetObjectItemCaseSensitive(msg.params, "limit");
    if (cJSON_IsNumber(line_item) || cJSON_IsNumber(limit_item)) {
      UZ first = cJSON_IsNumber(line_item) && line_item->valuedouble > 1 ? (UZ)line_item->valuedouble - 1 : 0;
      UZ count = cJSON_IsNumber(limit_item) && limit_item->valuedouble >= 0 ? (UZ)limit_item->valuedouble : (UZ)-1;
      UZ begin = 0;
      for (UZ i = 0; i < first && begin != std::string::npos; i++) {
        begin = content->find('\n', begin);
        if (begin != std::string::npos) begin++;
      }
      if (begin == std::string::npos) {
        content = "";
      } else {
        UZ end = begin;
        for (UZ i = 0; i < count && end != std::string::npos; i++) {
          end = content->find('\n', end);
          if (end != std::string::npos) end++;
        }
        content = content->substr(begin, end == std::string::npos ? std::string::npos : end - begin);
      }
    }

    JsonWriter writer;
    writer.BeginObject();
      writer.Key("content").String(*content);
    writer.EndObject();
    this->rpc->Respond(msg.id, writer);
  } else if (msg.method == "fs/write_text_file") {
    std::string path = _Str(msg.params, "path");
    std::string content = _Str(msg.params, "content");
    std::string error = this->delegates.writeTextFile
      ? this->delegates.writeTextFile(path, content)
      : "Writing files isn't supported";
    if (!error.empty()) {
      this->rpc->RespondError(msg.id, JSONRPC_INTERNAL_ERROR, error);
      return;
    }
    JsonWriter writer;
    this->rpc->Respond(msg.id, writer);
  } else {
    // terminal/* isn't offered in clientCapabilities, so agents shouldn't ask.
    this->rpc->RespondError(msg.id, JSONRPC_METHOD_NOT_FOUND, "Unsupported method: " + msg.method);
  }
}

auto AcpClient::HandleSessionUpdate(cJSON *update) -> void
{
  std::string kind = _Str(update, "sessionUpdate");
  cJSON *content = cJSON_GetObjectItemCaseSensitive(update, "content");

  if (kind == "agent_message_chunk") {
    this->AppendChunk(AcpEntryKind::AGENT, AcpContentText(content), _Str(update, "messageId"));
  } else if (kind == "agent_thought_chunk") {
    this->AppendChunk(AcpEntryKind::THOUGHT, AcpContentText(content), _Str(update, "messageId"));
  } else if (kind == "user_message_chunk") {
    // Our own prompt is already in the transcript; this is for replays.
    if (this->state != AcpState::PROMPTING) {
      std::string text = AcpContentText(content);
      if (text.find("[Request interrupted by user") != std::string::npos) {
        this->AddNotice("Stopped.");
      } else {
        this->AppendChunk(AcpEntryKind::USER, text, _Str(update, "messageId"));
      }
    }
  } else if (kind == "tool_call" || kind == "tool_call_update") {
    std::string id = _Str(update, "toolCallId");
    AcpToolCall *call = this->FindToolCall(id);
    if (!call) {
      AcpEntry entry;
      entry.kind = AcpEntryKind::TOOL_CALL;
      entry.tool.id = id;
      entry.tool.status = "pending";
      entry.tool.started = std::chrono::steady_clock::now();
      this->entries.push_back(std::move(entry));
      call = &this->entries.back().tool;
    }

    std::string old_status = call->status;

    // An update carries only the fields that changed.
    if (cJSON_IsString(cJSON_GetObjectItemCaseSensitive(update, "title"))) call->title = _Str(update, "title");
    // The shell command, for "Open in terminal": a string, or argv as an array.
    cJSON *raw_input = cJSON_GetObjectItemCaseSensitive(update, "rawInput");
    if (cJSON_IsString(cJSON_GetObjectItemCaseSensitive(raw_input, "cwd"))) call->command_cwd = _Str(raw_input, "cwd");
    cJSON *raw_command = cJSON_GetObjectItemCaseSensitive(raw_input, "command");
    if (cJSON_IsString(raw_command) && raw_command->valuestring[0]) {
      call->command = raw_command->valuestring;
    } else if (cJSON_IsArray(raw_command) && cJSON_GetArraySize(raw_command) > 0) {
      call->command.clear();
      cJSON *arg;
      cJSON_ArrayForEach(arg, raw_command) {
        if (!cJSON_IsString(arg)) continue;
        if (!call->command.empty()) call->command += ' ';
        call->command += arg->valuestring;
      }
    }
    // claude-agent-acp tags a subagent's calls with the parent Task call; later updates may omit it.
    cJSON *meta_claude = cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(update, "_meta"), "claudeCode");
    if (cJSON_IsString(cJSON_GetObjectItemCaseSensitive(meta_claude, "parentToolUseId"))) {
      call->parent_id = _Str(meta_claude, "parentToolUseId");
    }
    if (cJSON_IsString(cJSON_GetObjectItemCaseSensitive(update, "kind"))) call->kind = _Str(update, "kind");
    if (cJSON_IsString(cJSON_GetObjectItemCaseSensitive(update, "status"))) call->status = _Str(update, "status");

    cJSON *locations = cJSON_GetObjectItemCaseSensitive(update, "locations");
    if (cJSON_IsArray(locations)) {
      call->locations.clear();
      cJSON *location;
      cJSON_ArrayForEach(location, locations) {
        cJSON *line = cJSON_GetObjectItemCaseSensitive(location, "line");
        call->locations.push_back({_Str(location, "path"), cJSON_IsNumber(line) ? line->valueint : 0});
      }
    }

    if (cJSON_IsArray(content)) {
      call->text.clear();
      call->diffs.clear();
      cJSON *item;
      cJSON_ArrayForEach(item, content) {
        std::string type = _Str(item, "type");
        if (type == "content") {
          std::string text = AcpContentText(cJSON_GetObjectItemCaseSensitive(item, "content"));
          if (!call->text.empty() && !text.empty()) call->text += '\n';
          call->text += text;
        } else if (type == "diff") {
          call->diffs.push_back({_Str(item, "path"), _Str(item, "oldText"), _Str(item, "newText")});
        } else if (type == "terminal") {
          if (!call->text.empty()) call->text += '\n';
          call->text += "[terminal " + _Str(item, "terminalId") + "]";
        }
      }
    }

    if (call->status != "completed" && call->status != "failed") this->SnapshotToolPaths(*call);

    bool finished = call->status == "completed" || call->status == "failed";
    bool was_finished = old_status == "completed" || old_status == "failed";
    if (finished && !was_finished) {
      if (call->status == "completed") this->CheckSnapshots(*call);
      this->ApplyEditOverrides(id);
      // Its notices went into `entries`, which may have moved `call`.
      call = this->FindToolCall(id);
    }

    if (call->status == "completed" && old_status != "completed" && this->delegates.fileChanged) {
      std::vector<std::string> paths;
      for (const auto &diff : call->diffs) paths.push_back(diff.path);
      if (call->kind == "edit" || call->kind == "delete" || call->kind == "move") {
        for (const auto &location : call->locations) paths.push_back(location.path);
      }
      for (size_t i = 0; i < paths.size(); i++) {
        if (paths[i].empty() || std::find(paths.begin(), paths.begin() + i, paths[i]) != paths.begin() + i) continue;
        this->delegates.fileChanged(paths[i]);
      }
    }
  } else if (kind == "plan" || kind == "plan_update" || kind == "plan_removed") {
    // `plan_update` carries a typed body; only the "items" kind maps onto entries (markdown and file
    // plans have no steps). One session plan, so a removal clears it whatever its planId.
    cJSON *source = update;
    if (kind == "plan_update") source = cJSON_GetObjectItemCaseSensitive(update, "plan");
    if (kind == "plan_removed") {
      this->plan.clear();
    } else if (cJSON_IsObject(source) && (kind == "plan" || _Str(source, "type") == "items")) {
      this->plan.clear();
      cJSON *entry;
      cJSON_ArrayForEach(entry, cJSON_GetObjectItemCaseSensitive(source, "entries")) {
        this->plan.push_back({_Str(entry, "content"), _Str(entry, "priority"), _Str(entry, "status")});
      }
    }
  } else if (kind == "available_commands_update") {
    this->commands.clear();
    cJSON *slash;
    cJSON_ArrayForEach(slash, cJSON_GetObjectItemCaseSensitive(update, "availableCommands")) {
      cJSON *input = cJSON_GetObjectItemCaseSensitive(slash, "input");
      this->commands.push_back({_Str(slash, "name"), _Str(slash, "description"), _Str(input, "hint")});
    }
  } else if (kind == "config_option_update") {
    this->ParseConfigOptions(update);
  } else if (kind == "current_mode_update") {
    // E.g. the agent left plan mode on its own.
    if (AcpConfigOption *mode = this->FindConfigOption("mode")) {
      mode->value = _Str(update, "currentModeId");
    }
  } else if (kind == "usage_update") {
    this->usage.context_used = _Count(update, "used");
    this->usage.context_size = _Count(update, "size");
    if (cJSON *cost = cJSON_GetObjectItemCaseSensitive(update, "cost")) {
      cJSON *amount = cJSON_GetObjectItemCaseSensitive(cost, "amount");
      this->usage.cost = cJSON_IsNumber(amount) ? amount->valuedouble : 0;
      this->usage.currency = _Str(cost, "currency");
    }
  }
  // Anything else (session_info_update...) isn't shown yet.
  this->revision++;
}

static void _ParseSelectOptions(cJSON *options, std::vector<AcpSelectOption> &out)
{
  cJSON *choice;
  cJSON_ArrayForEach(choice, options) {
    // Grouped options nest their choices one level down.
    cJSON *group = cJSON_GetObjectItemCaseSensitive(choice, "options");
    if (cJSON_IsArray(group)) {
      _ParseSelectOptions(group, out);
    } else {
      out.push_back({_Str(choice, "value"), _Str(choice, "name")});
    }
  }
}

auto AcpClient::ParseConfigOptions(cJSON *result) -> void
{
  cJSON *config_items = cJSON_GetObjectItemCaseSensitive(result, "configOptions");
  if (cJSON_IsArray(config_items)) {
    this->config_options.clear();
    cJSON *item;
    cJSON_ArrayForEach(item, config_items) {
      if (_Str(item, "type") != "select") continue; // the only kind ACP defines so far
      AcpConfigOption option;
      option.id = _Str(item, "id");
      option.name = _Str(item, "name");
      option.category = _Str(item, "category");
      option.value = _Str(item, "currentValue");
      _ParseSelectOptions(cJSON_GetObjectItemCaseSensitive(item, "options"), option.options);
      this->config_options.push_back(std::move(option));
    }
    return;
  }

  // Older agents: session models and modes.
  cJSON *models = cJSON_GetObjectItemCaseSensitive(result, "models");
  if (cJSON_IsObject(models)) {
    AcpConfigOption option;
    option.id = option.category = "model";
    option.name = "Model";
    option.api = AcpConfigOption::Api::SET_MODEL;
    option.value = _Str(models, "currentModelId");
    cJSON *model;
    cJSON_ArrayForEach(model, cJSON_GetObjectItemCaseSensitive(models, "availableModels")) {
      option.options.push_back({_Str(model, "modelId"), _Str(model, "name")});
    }
    this->config_options.push_back(std::move(option));
  }
  cJSON *modes = cJSON_GetObjectItemCaseSensitive(result, "modes");
  if (cJSON_IsObject(modes)) {
    AcpConfigOption option;
    option.id = option.category = "mode";
    option.name = "Mode";
    option.api = AcpConfigOption::Api::SET_MODE;
    option.value = _Str(modes, "currentModeId");
    cJSON *mode;
    cJSON_ArrayForEach(mode, cJSON_GetObjectItemCaseSensitive(modes, "availableModes")) {
      option.options.push_back({_Str(mode, "id"), _Str(mode, "name")});
    }
    this->config_options.insert(this->config_options.begin(), std::move(option));
  }
}

auto AcpConfigOption::ValueName() const -> std::string
{
  for (const auto &option : this->options) {
    if (option.value == this->value) {
      return option.name.empty() ? option.value : option.name;
    }
  }
  return this->value;
}

auto AcpClient::FindConfigOption(const std::string &category) -> AcpConfigOption *
{
  for (auto &option : this->config_options) {
    if (option.category == category) return &option;
  }
  return nullptr;
}

auto AcpClient::FindToolCall(const std::string &id) -> AcpToolCall *
{
  for (auto it = this->entries.rbegin(); it != this->entries.rend(); ++it) {
    if (it->kind == AcpEntryKind::TOOL_CALL && it->tool.id == id) {
      return &it->tool;
    }
  }
  return nullptr;
}

auto AcpClient::AddError(std::string text) -> void
{
  this->new_errors.push_back(text);
  this->AddNotice(std::move(text));
}

auto AcpClient::AddNotice(std::string text) -> void
{
  AcpEntry entry;
  entry.kind = AcpEntryKind::NOTICE;
  entry.text = std::move(text);
  this->entries.push_back(std::move(entry));
  this->revision++;
}

auto AcpClient::AppendChunk(AcpEntryKind kind, const std::string &text, const std::string &message_id) -> void
{
  if (text.empty()) return;
  bool same_message = !this->entries.empty() && this->entries.back().kind == kind &&
                      (message_id.empty() || this->entries.back().message_id.empty() ||
                       this->entries.back().message_id == message_id);
  if (!same_message) {
    AcpEntry entry;
    entry.kind = kind;
    entry.message_id = message_id;
    this->entries.push_back(std::move(entry));
  }
  this->entries.back().text += text;
}

auto AcpClient::SendPrompt(const std::string &text, std::vector<AcpAttachment> attachments) -> bool
{
  if (text.empty()) return false;
  switch (this->state) {
  case AcpState::STARTING:
  case AcpState::CREATING_SESSION:
  case AcpState::LOADING:
  case AcpState::PROMPTING:
    if (this->queued_prompt.empty()) {
      this->queued_prompt = text;
    } else {
      // A command is the whole prompt ("/compact" plus text is its input).
      if (text[0] == '/' || this->queued_prompt[0] == '/') return false;
      this->queued_prompt += "\n\n" + text;
    }
    this->queued_attachments.insert(this->queued_attachments.end(), std::make_move_iterator(attachments.begin()),
                                    std::make_move_iterator(attachments.end()));
    this->revision++;
    return true;
  case AcpState::READY:
    this->StartPrompt(text, attachments);
    return true;
  default:
    return false;
  }
}

auto AcpClient::StartPrompt(const std::string &text, const std::vector<AcpAttachment> &attachments) -> void
{
  AcpEntry entry;
  entry.kind = AcpEntryKind::USER;
  entry.text = text;
  entry.prompt = text;
  if (!attachments.empty()) {
    entry.text += "\n\nAttached:";
    for (const auto &attachment : attachments) entry.text += " " + attachment.Label(this->cwd);
  }
  this->entries.push_back(std::move(entry));
  this->checkpoints.push_back({this->entries.size() - 1, {}});
  this->asked_calls.clear();
  this->NoteChangesAtStart();
  // The plan is the to-do list for the whole task, so a follow-up ("continue",
  // "fix step 3") keeps it; the agent's next plan replaces it. /clear starts over.
  if (text == "/clear") this->plan.clear();

  JsonWriter writer;
  writer.BeginObject();
    writer.Key("sessionId").String(this->session_id);
    writer.Key("prompt").BeginArray();
      for (const auto &note : this->context_notes) {
        writer.BeginObject();
          writer.Key("type").String("text");
          writer.Key("text").String("[Note from the editor] " + note);
        writer.EndObject();
      }
      writer.BeginObject();
        writer.Key("type").String("text");
        writer.Key("text").String(text);
      writer.EndObject();
      for (const auto &attachment : attachments) {
        if (attachment.data && !attachment.data->empty()) {
          if (!this->can_send_images) continue; // noted in the transcript below
          writer.BeginObject();
            writer.Key("type").String("image");
            writer.Key("mimeType").String(attachment.mime_type);
            writer.Key("data").String(Base64::Encode({(const U8 *)attachment.data->data(), attachment.data->size()}));
            if (!attachment.path.empty()) writer.Key("uri").String("file://" + attachment.path);
          writer.EndObject();
          continue;
        }
        std::string uri = "file://" + attachment.path;
        if (attachment.first_line > 0) {
          uri += "#L" + std::to_string(attachment.first_line);
          if (attachment.last_line > attachment.first_line) uri += "-L" + std::to_string(attachment.last_line);
        }
        writer.BeginObject();
        if (attachment.text && !attachment.text->empty() && this->can_embed_context) {
          writer.Key("type").String("resource");
          writer.Key("resource").BeginObject();
            writer.Key("uri").String(uri);
            writer.Key("mimeType").String("text/plain");
            writer.Key("text").String(*attachment.text);
          writer.EndObject();
        } else {
          // The agent reads it itself.
          writer.Key("type").String("resource_link");
          writer.Key("uri").String(uri);
          writer.Key("name").String(attachment.Label(this->cwd));
        }
        writer.EndObject();
      }
    writer.EndArray();
  writer.EndObject();
  this->rpc->Send(JsonRpcMsg::Kind::REQUEST, "session/prompt", writer);
  this->context_notes.clear();
  if (!this->can_send_images) {
    for (const auto &attachment : attachments) {
      if (attachment.data && !attachment.data->empty()) {
        this->AddNotice("Not sent: " + attachment.Label(this->cwd) + " (this agent doesn't take images)");
      }
    }
  }
  this->state = AcpState::PROMPTING;
  this->revision++;
}

auto AcpClient::SendQueuedPrompt() -> void
{
  if (this->state != AcpState::READY || this->queued_prompt.empty()) return;
  std::string text = std::move(this->queued_prompt);
  std::vector<AcpAttachment> attachments = std::move(this->queued_attachments);
  this->queued_prompt.clear();
  this->queued_attachments.clear();
  this->StartPrompt(text, attachments);
}

auto AcpClient::DropQueuedPrompt() -> void
{
  if (this->queued_prompt.empty() && this->queued_attachments.empty()) return;
  this->queued_prompt.clear();
  this->queued_attachments.clear();
  this->revision++;
}

auto AcpClient::Cancel() -> void
{
  this->DropQueuedPrompt();
  if (this->state != AcpState::PROMPTING) return;

  while (!this->permissions.empty()) {
    this->AnswerPermission(0, "");
  }
  JsonWriter writer;
  writer.BeginObject();
    writer.Key("sessionId").String(this->session_id);
  writer.EndObject();
  this->rpc->Send(JsonRpcMsg::Kind::NOTIFICATION, "session/cancel", writer);
  // Still PROMPTING: the turn ends when session/prompt answers "cancelled".
}

auto AcpClient::AnswerPermission(size_t index, const std::string &option_id) -> void
{
  if (index >= this->permissions.size()) return;
  AcpPermissionRequest request = std::move(this->permissions[index]);
  this->permissions.erase(this->permissions.begin() + index);
  if (this->delegates.permissionSettled) {
    this->delegates.permissionSettled(request.tool_call_id);
  }
  if (AcpToolCall *call = this->FindToolCall(request.tool_call_id)) {
    call->started = std::chrono::steady_clock::now();
  }

  JsonWriter writer;
  writer.BeginObject();
    writer.Key("outcome").BeginObject();
      if (option_id.empty()) {
        writer.Key("outcome").String("cancelled");
      } else {
        writer.Key("outcome").String("selected");
        writer.Key("optionId").String(option_id);
      }
    writer.EndObject();
  writer.EndObject();
  this->rpc->Respond(request.rpc_id->root, writer);
  this->revision++;
}

auto AcpClient::ReapplyChosenModel() -> void
{
  if (!this->chosen_model.empty()) {
    for (size_t i = 0; i < this->config_options.size(); i++) {
      AcpConfigOption &opt = this->config_options[i];
      if (opt.id == "model" || opt.category == "model" || opt.api == AcpConfigOption::Api::SET_MODEL) {
        if (opt.value != this->chosen_model) {
          for (const auto &choice : opt.options) {
            if (choice.value == this->chosen_model) {
              this->SetConfigOption(i, this->chosen_model);
              break;
            }
          }
        }
        break;
      }
    }
  }
  // The other picks (mode, effort...). Copy: SetConfigOption records into wanted_options.
  std::map<std::string, std::string> wanted = this->wanted_options;
  for (const auto &[id, value] : wanted) {
    for (size_t i = 0; i < this->config_options.size(); i++) {
      const AcpConfigOption &opt = this->config_options[i];
      if (opt.id != id || opt.value == value) continue;
      if (opt.id == "model" || opt.category == "model" || opt.api == AcpConfigOption::Api::SET_MODEL) break;
      bool offered = false;
      for (const auto &choice : opt.options) offered = offered || choice.value == value;
      if (offered) this->SetConfigOption(i, value);
      break;
    }
  }
}

auto AcpClient::SetConfigOption(size_t index, const std::string &value) -> void
{
  if (this->session_id.empty() || index >= this->config_options.size()) return;
  AcpConfigOption &option = this->config_options[index];
  if (option.id == "model" || option.category == "model" || option.api == AcpConfigOption::Api::SET_MODEL) {
    this->chosen_model = value;
  }
  this->wanted_options[option.id] = value;
  if (value == option.value) return;

  const char *method = "session/set_config_option";
  JsonWriter writer;
  writer.BeginObject();
    writer.Key("sessionId").String(this->session_id);
    switch (option.api) {
    case AcpConfigOption::Api::CONFIG_OPTION:
      writer.Key("configId").String(option.id);
      writer.Key("value").String(value);
      break;
    case AcpConfigOption::Api::SET_MODEL:
      method = "session/set_model";
      writer.Key("modelId").String(value);
      break;
    case AcpConfigOption::Api::SET_MODE:
      method = "session/set_mode";
      writer.Key("modeId").String(value);
      break;
    }
  writer.EndObject();
  this->pending_changes.push_back({this->rpc->NextId(), option.id, option.value});
  this->rpc->Send(JsonRpcMsg::Kind::REQUEST, method, writer);
  // Shown right away; the reply confirms it (or reports the error).
  option.value = value;
  this->revision++;
}

auto AcpClient::AnswerPermissionFor(const std::string &tool_call_id, bool allow) -> bool
{
  for (size_t i = 0; i < this->permissions.size(); i++) {
    if (this->permissions[i].tool_call_id != tool_call_id) continue;
    const char *once = allow ? "allow_once" : "reject_once";
    const char *prefix = allow ? "allow" : "reject";
    const AcpPermissionOption *pick = nullptr;
    for (const auto &option : this->permissions[i].options) {
      if (option.kind == once) { pick = &option; break; }
      if (!pick && option.kind.rfind(prefix, 0) == 0) pick = &option;
    }
    if (!pick) return false;
    std::string option_id = pick->id;
    this->AnswerPermission(i, option_id);
    return true;
  }
  return false;
}

auto AcpClient::ClearPermissions() -> void
{
  std::vector<AcpPermissionRequest> cleared = std::move(this->permissions);
  this->permissions.clear();
  if (this->delegates.permissionSettled) {
    for (const auto &request : cleared) this->delegates.permissionSettled(request.tool_call_id);
  }
}

auto AcpClient::OverrideEditResult(const std::string &tool_call_id, const std::string &path, std::string text) -> void
{
  this->edit_overrides.push_back({tool_call_id, path, std::move(text)});
}

// `path` as the user knows it: relative to the agent's folder when inside it.
static std::string _RelToCwd(const std::string &path, const std::string &cwd)
{
  if (path.size() > cwd.size() + 1 && path.compare(0, cwd.size(), cwd) == 0 &&
      (path[cwd.size()] == '/' || path[cwd.size()] == '\\')) {
    return path.substr(cwd.size() + 1);
  }
  return path;
}

auto AcpClient::ApplyEditOverrides(const std::string &tool_call_id) -> void
{
  for (size_t i = 0; i < this->edit_overrides.size();) {
    EditOverride &edit = this->edit_overrides[i];
    if (!tool_call_id.empty() && edit.tool_call_id != tool_call_id) {
      i++;
      continue;
    }
    bool unsaved_kept = false;
    std::string error = this->delegates.overrideEdit
      ? this->delegates.overrideEdit(edit.path, edit.text, unsaved_kept)
      : "Writing files isn't supported";
    std::string shown = _RelToCwd(edit.path, this->cwd);
    if (error.empty()) {
      this->AddNotice(unsaved_kept
        ? "Wrote your reviewed version of " + shown + " to disk in place of the agent's edit; "
          "its tab keeps your unsaved changes."
        : "Saved your reviewed version of " + shown + " in place of the agent's edit.");
      this->context_notes.push_back("The user changed your edit to " + edit.path +
                                    " before accepting it, so the file differs from what you wrote. "
                                    "Read it again before editing it further.");
    } else {
      this->AddNotice("Couldn't write your reviewed version of " + shown + ": " + error);
    }
    this->edit_overrides.erase(this->edit_overrides.begin() + i);
  }
}

auto AcpApplyDiffs(std::string text, const std::vector<AcpToolDiff> &diffs,
                   const std::string &path) -> std::optional<std::string>
{
  bool any = false;
  for (const auto &diff : diffs) {
    if (diff.path != path) continue;
    any = true;
    if (diff.old_text.empty()) {
      // A new file, or the whole file written.
      text = diff.new_text;
      continue;
    }
    size_t at = text.find(diff.old_text);
    if (at == std::string::npos || text.find(diff.old_text, at + 1) != std::string::npos) {
      return std::nullopt;
    }
    text.replace(at, diff.old_text.size(), diff.new_text);
  }
  if (!any) return std::nullopt;
  return text;
}

auto AcpMatchCommands(const std::vector<AcpSlashCommand> &commands, std::string_view query) -> std::vector<size_t>
{
  auto lower = [](std::string_view text) {
    std::string out(text);
    for (char &c : out) c = (char)tolower((unsigned char)c);
    return out;
  };
  std::string q = lower(query);
  std::vector<size_t> ranked[3];
  for (size_t i = 0; i < commands.size(); i++) {
    std::string name = lower(commands[i].name);
    size_t colon = name.rfind(':');
    if (name.rfind(q, 0) == 0) {
      ranked[0].push_back(i);
    } else if (colon != std::string::npos && name.compare(colon + 1, q.size(), q) == 0) {
      ranked[1].push_back(i);
    } else if (!q.empty() && name.find(q) != std::string::npos) {
      ranked[2].push_back(i);
    }
  }
  std::vector<size_t> out = std::move(ranked[0]);
  out.insert(out.end(), ranked[1].begin(), ranked[1].end());
  out.insert(out.end(), ranked[2].begin(), ranked[2].end());
  return out;
}

auto AcpClient::ListSessions(bool more) -> void
{
  if (!this->can_list_sessions || this->sessions_loading) return;
  if (more && this->sessions_next_cursor.empty()) return;
  JsonWriter writer;
  writer.BeginObject();
    writer.Key("cwd").String(this->cwd);
    if (more) writer.Key("cursor").String(this->sessions_next_cursor);
  writer.EndObject();
  this->rpc->Send(JsonRpcMsg::Kind::REQUEST, "session/list", writer);
  this->sessions_loading = true;
  this->sessions_appending = more;
  this->revision++;
}

// Bigger files aren't kept (a rewind would leave them as they are).
static constexpr size_t CHECKPOINT_MAX_FILE = 8 << 20;

auto AcpClient::SnapshotToolPaths(const AcpToolCall &call) -> void
{
  if (this->state != AcpState::PROMPTING || this->checkpoints.empty()) return;
  if (call.kind != "edit" && call.kind != "delete" && call.kind != "move") return;
  std::vector<std::string> paths;
  for (const auto &diff : call.diffs) paths.push_back(diff.path);
  for (const auto &location : call.locations) paths.push_back(location.path);
  AcpCheckpoint &checkpoint = this->checkpoints.back();
  for (const auto &path : paths) {
    if (path.empty()) continue;
    bool seen = false;
    for (const auto &file : checkpoint.files) seen = seen || file.path == path;
    if (seen) continue;
    AcpFileSnapshot snapshot;
    snapshot.path = path;
    snapshot.call_id = call.id;
    std::error_code ec;
    if (!std::filesystem::exists(path, ec)) {
      snapshot.existed = false;
    } else {
      auto size = std::filesystem::file_size(path, ec);
      if (ec || size > CHECKPOINT_MAX_FILE) continue;
      auto data = FS::ReadRawFileString(path);
      if (!data) continue;
      snapshot.content = std::move(*data);
    }
    checkpoint.files.push_back(std::move(snapshot));
  }
}

// `text` with `diffs` (of `path`) taken back out, newest first: each new
// text, found once, becomes its old text again. Nullopt when that can't be
// done (a whole-file write, or a new text that isn't there exactly once).
static std::optional<std::string> _UnapplyDiffs(std::string text, const std::vector<AcpToolDiff> &diffs,
                                                const std::string &path)
{
  for (size_t i = diffs.size(); i-- > 0;) {
    const AcpToolDiff &diff = diffs[i];
    if (diff.path != path) continue;
    if (diff.old_text.empty() || diff.new_text.empty()) return std::nullopt;
    size_t at = text.find(diff.new_text);
    if (at == std::string::npos || text.find(diff.new_text, at + 1) != std::string::npos) return std::nullopt;
    text.replace(at, diff.new_text.size(), diff.old_text);
  }
  return text;
}

// An agent may write a file before the client hears the edit is under way,
// so a snapshot can already hold the new text. Once the edit is done its
// diffs say what the file was: a snapshot still the same as the file, when
// the edit changed it, was taken too late and is put right from them (or
// dropped, when they can't say), so a rewind doesn't leave the edit in place.
auto AcpClient::CheckSnapshots(const AcpToolCall &call) -> void
{
  if (this->checkpoints.empty() || call.diffs.empty()) return;
  auto &files = this->checkpoints.back().files;
  for (size_t i = 0; i < files.size();) {
    AcpFileSnapshot &file = files[i];
    i++;
    if (file.call_id != call.id || file.checked) continue;
    file.checked = true;
    bool changes = false, created = true;
    for (const auto &diff : call.diffs) {
      if (diff.path != file.path) continue;
      changes = changes || diff.old_text != diff.new_text;
      created = created && diff.old_text.empty();
    }
    std::optional<std::string> now = FS::ReadRawFileString(file.path);
    if (!changes || !file.existed || !now || *now != file.content) continue; // taken in time
    if (created) {
      file.existed = false;
      file.content.clear();
      continue;
    }
    std::optional<std::string> before = _UnapplyDiffs(*now, call.diffs, file.path);
    if (before && AcpApplyDiffs(*before, call.diffs, file.path) == now) {
      file.content = std::move(*before);
    } else if (!AcpApplyDiffs(file.content, call.diffs, file.path)) {
      // Neither before the edit (it doesn't apply) nor after it: what it was
      // is unknown, and no rewind is better than a wrong one.
      files.erase(files.begin() + (--i));
    } // else not written yet, though reported done: the snapshot is right

  }
}

// How many changed files a turn looks at, at its start and at its end: past
// that (an unignored build folder, say) the rest go unnoticed.
static constexpr size_t MAX_COMMAND_FILES = 500;

auto AcpClient::NoteChangesAtStart() -> void
{
  this->changed_at_start.clear();
  this->user_saves.clear();
  this->tracking_commands = false;
  if (!this->delegates.changedFiles) return;
  std::optional<std::vector<std::string>> changed = this->delegates.changedFiles(this->cwd);
  if (!changed) return;
  this->tracking_commands = true;
  for (const std::string &path : *changed) {
    if (this->changed_at_start.size() >= MAX_COMMAND_FILES) break;
    AcpFileSnapshot snapshot;
    snapshot.path = path;
    std::error_code ec;
    if (!std::filesystem::exists(path, ec)) {
      snapshot.existed = false; // deleted, not yet committed
    } else {
      auto size = std::filesystem::file_size(path, ec);
      if (ec || size > CHECKPOINT_MAX_FILE) continue;
      std::optional<std::string> data = FS::ReadRawFileString(path);
      if (!data) continue;
      snapshot.content = std::move(*data);
    }
    this->changed_at_start.push_back(std::move(snapshot));
  }
}

static auto _CanonicalPath(const std::string &path) -> std::string
{
  std::error_code ec;
  std::filesystem::path canonical = std::filesystem::weakly_canonical(path, ec);
  return ec ? std::filesystem::path(path).lexically_normal().string() : canonical.string();
}

auto AcpClient::NoteUserSave(const std::string &path, RefCnt<const std::string> content) -> void
{
  if (!this->tracking_commands) return; // no turn running, or no way to tell what commands changed
  // Any file, not only those under cwd: git lists the whole repository's
  // changes (changedFiles asks from its root), and cwd may be a subfolder.
  std::string canonical = _CanonicalPath(path);
  // Too large to compare, or past the cap: kept as saved with no content,
  // which leaves the file out of the turn's changes rather than taking the
  // user's save for the turn's. Past ten times the cap, saves are dropped.
  if (content && content->size() > CHECKPOINT_MAX_FILE) content = RefCnt<const std::string>();
  for (auto &saved : this->user_saves) {
    if (saved.path == canonical) {
      saved.content = std::move(content);
      return;
    }
  }
  if (this->user_saves.size() >= 10 * MAX_COMMAND_FILES) return;
  if (this->user_saves.size() >= MAX_COMMAND_FILES) content = RefCnt<const std::string>();
  this->user_saves.push_back({.path = std::move(canonical), .content = std::move(content)});
}

// The files the turn changed that no edit tool call named: those whose git
// state or content moved since NoteChangesAtStart. A file unchanged from its
// commit then was as the commit has it. One the user saved during the turn
// is compared with what they saved: still that, it's their change, not the
// turn's; changed since, the turn's change is what came after their save.
auto AcpClient::AddCommandChanges() -> void
{
  bool tracking = std::exchange(this->tracking_commands, false);
  std::vector<AcpFileSnapshot> at_start = std::move(this->changed_at_start);
  this->changed_at_start.clear();
  std::vector<AcpUserSave> saves = std::move(this->user_saves);
  this->user_saves.clear();
  if (!tracking || this->checkpoints.empty() || !this->delegates.changedFiles) return;
  std::optional<std::vector<std::string>> changed = this->delegates.changedFiles(this->cwd);
  if (!changed) return;
  std::vector<std::string> paths;
  for (const auto &file : at_start) paths.push_back(file.path);
  for (const auto &path : *changed) {
    if (std::find(paths.begin(), paths.end(), path) == paths.end()) paths.push_back(path);
  }
  AcpCheckpoint &checkpoint = this->checkpoints.back();
  size_t looked = 0;
  for (const std::string &path : paths) {
    bool known = false;
    for (const auto &file : checkpoint.files) known = known || file.path == path;
    if (known || looked++ >= MAX_COMMAND_FILES) continue;
    AcpFileSnapshot before;
    auto started = std::find_if(at_start.begin(), at_start.end(), [&](const AcpFileSnapshot &f) { return f.path == path; });
    const AcpUserSave *user_saved = nullptr;
    if (!saves.empty()) {
      std::string canonical = _CanonicalPath(path);
      for (const auto &saved : saves) {
        if (saved.path == canonical) user_saved = &saved;
      }
    }
    if (user_saved && !user_saved->content) {
      continue; // saved by the user, content not kept: theirs, not the turn's
    } else if (user_saved) {
      before.path = path;
      before.content = *user_saved->content;
    } else if (started != at_start.end()) {
      before = *started;
    } else {
      before.path = path;
      std::optional<std::string> committed = this->delegates.committedText ? this->delegates.committedText(path)
                                                                            : std::nullopt;
      if (committed) before.content = std::move(*committed);
      else before.existed = false; // untracked: new this turn
    }
    std::error_code ec;
    bool exists = std::filesystem::exists(path, ec);
    if (exists) {
      auto size = std::filesystem::file_size(path, ec);
      if (ec || size > CHECKPOINT_MAX_FILE) continue;
    }
    std::optional<std::string> now = exists ? FS::ReadRawFileString(path) : std::nullopt;
    if (exists != before.existed || (now && *now != before.content)) {
      before.by_command = true;
      before.checked = true;
      checkpoint.files.push_back(std::move(before));
      if (this->delegates.fileChanged) this->delegates.fileChanged(path);
    }
  }
}

auto AcpClient::CheckpointForEntry(size_t entry) const -> const AcpCheckpoint *
{
  for (const auto &checkpoint : this->checkpoints) {
    if (checkpoint.entry == entry) return &checkpoint;
  }
  return nullptr;
}

auto AcpClient::UnfinishedToolCalls() const -> std::vector<const AcpToolCall *>
{
  std::vector<const AcpToolCall *> calls;
  for (const auto &entry : this->entries) {
    if (entry.kind != AcpEntryKind::TOOL_CALL) continue;
    if (entry.tool.status == "completed" || entry.tool.status == "failed") continue;
    calls.push_back(&entry.tool);
  }
  return calls;
}

auto AcpClient::ToolCallChildCount(const std::string &parent_id) const -> size_t
{
  size_t count = 0;
  for (const auto &entry : this->entries) {
    if (entry.kind == AcpEntryKind::TOOL_CALL && entry.tool.parent_id == parent_id) count++;
  }
  return count;
}

// Puts a file back as its snapshot had it: its content, or gone if the agent created it.
static bool _RestoreSnapshot(const AcpFileSnapshot &file)
{
  std::error_code ec;
  if (file.existed) {
    std::filesystem::create_directories(std::filesystem::path(file.path).parent_path(), ec);
    return FS::WriteRawFile(file.path, {(const U8 *)file.content.data(), file.content.size()});
  }
  std::filesystem::remove(file.path, ec);
  return !ec;
}

auto AcpClient::CanRevertFile(const std::string &path) const -> bool
{
  // Only the newest checkpoint: an older one's snapshots would bring back edits from later turns.
  if (this->state != AcpState::READY || this->checkpoints.empty()) return false;
  for (const auto &file : this->checkpoints.back().files) {
    if (file.path == path) return true;
  }
  return false;
}

auto AcpClient::RevertFile(const std::string &path) -> bool
{
  if (!this->CanRevertFile(path)) return false;
  auto &files = this->checkpoints.back().files;
  auto file = std::find_if(files.begin(), files.end(), [&](const AcpFileSnapshot &f) { return f.path == path; });
  if (!_RestoreSnapshot(*file)) {
    this->AddNotice("Couldn't restore " + path);
    return false;
  }
  if (this->delegates.fileChanged) this->delegates.fileChanged(path);
  this->context_notes.push_back("The user reverted " + path + " to how it was before the last prompt's edits. "
                                "Your edits to it are undone on disk.");
  // Now that file is as it was before this turn, so a later rewind must not put it back.
  files.erase(file);
  this->AddNotice("Reverted " + path + ".");
  return true;
}

auto AcpClient::TurnSnapshot(const std::string &path) const -> const AcpFileSnapshot *
{
  if (!this->CanRevertFile(path)) return nullptr;
  for (const auto &file : this->checkpoints.back().files) {
    if (file.path == path) return &file;
  }
  return nullptr;
}

auto AcpClient::TurnFilesToReview(bool unseen_only) const -> std::vector<std::string>
{
  std::vector<std::string> paths;
  if (this->state != AcpState::READY || this->checkpoints.empty()) return paths;
  const AcpCheckpoint &checkpoint = this->checkpoints.back();
  for (const AcpFileSnapshot &file : checkpoint.files) {
    std::optional<std::string> now = FS::ReadRawFileString(file.path);
    if (!now) continue; // deleted: Revert, not a review
    if (file.existed && *now == file.content) continue;
    if (unseen_only) {
      // Seen when each finished edit of it this turn was asked about.
      bool touched = false, all_asked = true;
      for (size_t i = checkpoint.entry + 1; i < this->entries.size(); i++) {
        const AcpToolCall &call = this->entries[i].tool;
        if (this->entries[i].kind != AcpEntryKind::TOOL_CALL || call.status != "completed") continue;
        bool touches = false;
        for (const auto &diff : call.diffs) touches = touches || diff.path == file.path;
        for (const auto &location : call.locations) touches = touches || location.path == file.path;
        if (!touches) continue;
        touched = true;
        all_asked = all_asked && std::find(this->asked_calls.begin(), this->asked_calls.end(), call.id) != this->asked_calls.end();
      }
      if (touched && all_asked) continue;
    }
    paths.push_back(file.path);
  }
  return paths;
}

auto AcpClient::KeepReviewedTurnFile(const std::string &path, size_t turn_entry, const std::string &reviewed,
                                     const std::string &kept) -> bool
{
  std::string shown = _RelToCwd(path, this->cwd);
  const AcpFileSnapshot *before = this->TurnSnapshot(path);
  if (!before || this->checkpoints.back().entry != turn_entry) {
    this->AddNotice("Didn't write your review of " + shown + ": the agent has had another prompt since.");
    return false;
  }
  if (FS::ReadRawFileString(path).value_or("") != reviewed) {
    this->AddNotice("Didn't write your review of " + shown + ": it changed on disk while you reviewed it.");
    return false;
  }
  if (kept == reviewed) return true; // all of it kept
  if (kept == (before->existed ? before->content : std::string())) return this->RevertFile(path);
  bool unsaved_kept = false;
  std::string error = this->delegates.overrideEdit ? this->delegates.overrideEdit(path, kept, unsaved_kept)
                                                   : "Writing files isn't supported";
  if (!error.empty()) {
    this->AddNotice("Couldn't write your review of " + shown + ": " + error);
    return false;
  }
  this->context_notes.push_back("The user reviewed your edits to " + path + " from the last prompt and undid some "
                                "of them, so the file differs from what you wrote. Read it again before editing it further.");
  this->AddNotice(unsaved_kept
    ? "Wrote what you kept of the agent's edits to " + shown + " to disk; its tab keeps your unsaved changes."
    : "Saved what you kept of the agent's edits to " + shown + ".");
  return true;
}

auto AcpClient::Rewind(size_t index) -> int
{
  if (this->state != AcpState::READY || index >= this->checkpoints.size()) return -1;
  int restored = 0;
  std::vector<std::string> names;
  // Latest first, so each file ends up as the earliest snapshot had it.
  for (size_t i = this->checkpoints.size(); i-- > index;) {
    for (const auto &file : this->checkpoints[i].files) {
      if (!_RestoreSnapshot(file)) {
        this->AddNotice("Couldn't restore " + file.path);
        continue;
      }
      restored++;
      if (std::find(names.begin(), names.end(), file.path) == names.end()) names.push_back(file.path);
      if (this->delegates.fileChanged) this->delegates.fileChanged(file.path);
    }
  }
  std::string note = "The user rewound the project's files to before an earlier prompt";
  if (!names.empty()) {
    note += "; restored:";
    for (const auto &name : names) note += " " + name;
  }
  note += ". Your edits since then are undone on disk.";
  this->context_notes.push_back(std::move(note));
  this->checkpoints.resize(index);
  this->AddNotice("Rewound " + std::to_string(names.size()) + " file(s) to before that prompt.");
  return restored;
}

auto AcpPermissionRule::Describe() const -> std::string
{
  return std::string(allow ? "Allow " : "Reject ") + kind + (command.empty() ? " (all)" : ": " + command);
}

auto AcpClient::RulesPath() const -> std::string
{
  return this->cwd.empty() ? "" : this->cwd + "/.redactor/agent_permissions.json";
}

auto AcpClient::LoadPermissionRules() -> void
{
  std::string path = this->RulesPath();
  if (path.empty()) return;
  auto text = FS::ReadRawFileString(path);
  if (!text) return;
  JsonDocument doc(cJSON_Parse(text->c_str()));
  cJSON *rule;
  cJSON_ArrayForEach(rule, doc.root) {
    AcpPermissionRule loaded{_Str(rule, "kind"), _Str(rule, "command"), _Str(rule, "decision") != "reject"};
    if (!loaded.kind.empty()) this->permission_rules.push_back(std::move(loaded));
  }
}

auto AcpClient::SavePermissionRules() const -> void
{
  std::string path = this->RulesPath();
  if (path.empty()) return;
  JsonWriter writer;
  writer.BeginArray();
  for (const auto &rule : this->permission_rules) {
    writer.BeginObject();
      writer.Key("kind").String(rule.kind);
      writer.Key("command").String(rule.command);
      writer.Key("decision").String(rule.allow ? "allow" : "reject");
    writer.EndObject();
  }
  writer.EndArray();
  std::error_code ec;
  std::filesystem::create_directories(std::filesystem::path(path).parent_path(), ec);
  std::string data = writer.ToString();
  FS::WriteRawFile(path, {(const U8 *)data.data(), data.size()});
}

auto AcpClient::AddPermissionRule(AcpPermissionRule rule) -> void
{
  for (const auto &existing : this->permission_rules) {
    if (existing.kind == rule.kind && existing.command == rule.command) return;
  }
  this->permission_rules.push_back(std::move(rule));
  this->SavePermissionRules();
  this->revision++;
}

auto AcpClient::RemovePermissionRule(size_t index) -> void
{
  if (index >= this->permission_rules.size()) return;
  this->permission_rules.erase(this->permission_rules.begin() + index);
  this->SavePermissionRules();
  this->revision++;
}

auto AcpClient::UpdatePermissionRule(size_t index, AcpPermissionRule rule) -> size_t
{
  if (index >= this->permission_rules.size()) return index;
  for (size_t i = this->permission_rules.size(); i-- > 0;) {
    if (i != index && this->permission_rules[i].kind == rule.kind && this->permission_rules[i].command == rule.command) {
      this->permission_rules.erase(this->permission_rules.begin() + i);
      if (i < index) index--;
    }
  }
  this->permission_rules[index] = std::move(rule);
  this->SavePermissionRules();
  this->revision++;
  return index;
}

auto AcpClient::RuleForRequest(const AcpPermissionRequest &request, bool allow) const
  -> std::optional<AcpPermissionRule>
{
  const AcpToolCall *call = nullptr;
  for (const auto &entry : this->entries) {
    if (entry.kind == AcpEntryKind::TOOL_CALL && entry.tool.id == request.tool_call_id) call = &entry.tool;
  }
  if (!call || call->kind.empty() || call->kind == "other") return std::nullopt;
  AcpPermissionRule rule{call->kind, "", allow};
  if (call->kind == "execute" || call->kind == "fetch") {
    rule.command = !call->command.empty() ? call->command : request.title.empty() ? call->title : request.title;
    if (rule.command.empty()) return std::nullopt;
  }
  return rule;
}

auto AcpClient::MatchPermissionRule(const AcpToolCall &call, const std::string &title) const
  -> const AcpPermissionRule *
{
  for (const auto &rule : this->permission_rules) {
    if (rule.kind != call.kind) continue;
    if (rule.command.empty()) return &rule;
    if (rule.command == call.command || rule.command == title || rule.command == call.title) return &rule;
  }
  return nullptr;
}

auto AcpClient::RecordUsage(const std::string &today) -> void
{
  if (this->usage_history_path.empty() || this->session_id.empty()) return;
  // Read-modify-write, so another running Redactor's turns aren't lost.
  UsageHistory history = UsageHistory::Load(this->usage_history_path);
  AcpUsage::Saved &saved = this->usage.saved;
  // If saved.cost is 0 (e.g. after restart or session reload), initialize baseline
  // from whatever was already recorded for this session in history.
  if (saved.cost <= 0.0 && !this->usage.currency.empty()) {
    saved.cost = history.SessionCost(this->session_id);
  }
  UsageRecord delta;
  delta.session = this->session_id;
  delta.agent = this->agent_name;
  delta.date = today;
  delta.input_tokens = this->usage.input_tokens - std::min(this->usage.input_tokens, saved.input_tokens);
  delta.output_tokens = this->usage.output_tokens - std::min(this->usage.output_tokens, saved.output_tokens);
  delta.cached_tokens = this->usage.cached_tokens - std::min(this->usage.cached_tokens, saved.cached_tokens);
  delta.thought_tokens = this->usage.thought_tokens - std::min(this->usage.thought_tokens, saved.thought_tokens);
  if (!this->usage.currency.empty()) {
    delta.cost = std::max(0.0, this->usage.cost - saved.cost);
    delta.currency = this->usage.currency;
  }
  if (!delta.input_tokens && !delta.output_tokens && !delta.cached_tokens && !delta.thought_tokens && !delta.cost) {
    return;
  }
  history.Add(delta);
  history.Prune(today);
  this->usage_history = history;
  if (!history.Save(this->usage_history_path)) {
    _ACPAt().Error("couldn't save %s", this->usage_history_path.c_str());
    return;
  }
  saved = {this->usage.input_tokens, this->usage.output_tokens, this->usage.cached_tokens,
           this->usage.thought_tokens, this->usage.currency.empty() ? 0 : this->usage.cost};
}

auto AcpClient::LoadSession(const std::string &id) -> bool
{
  if (!this->can_load_sessions || this->state != AcpState::READY || id.empty() || id == this->session_id) {
    return false;
  }
  this->before_load = {this->session_id, std::move(this->entries), this->config_options, std::move(this->usage)};
  this->usage = {};
  this->usage.saved.cost = this->usage_history.SessionCost(id);
  this->checkpoints.clear();
  this->auto_decisions.clear();
  this->entries.clear();
  this->plan.clear();
  this->edit_overrides.clear();
  this->context_notes.clear();
  // The replay arrives as session/update for this id, before the answer.
  this->session_id = id;

  JsonWriter writer;
  writer.BeginObject();
    writer.Key("sessionId").String(id);
    writer.Key("cwd").String(this->cwd);
    writer.Key("mcpServers").BeginArray();
    writer.EndArray();
  writer.EndObject();
  this->rpc->Send(JsonRpcMsg::Kind::REQUEST, "session/load", writer);
  this->state = AcpState::LOADING;
  this->revision++;
  return true;
}

auto AcpAttachment::Label(const std::string &cwd) const -> std::string
{
  if (this->path.empty()) return this->name;
  std::string label = this->path;
  if (label.size() > cwd.size() + 1 && label.compare(0, cwd.size(), cwd) == 0 &&
      (label[cwd.size()] == '/' || label[cwd.size()] == '\\')) {
    label.erase(0, cwd.size() + 1);
  }
  if (this->first_line > 0) {
    label += ":" + std::to_string(this->first_line);
    if (this->last_line > this->first_line) label += "-" + std::to_string(this->last_line);
  }
  return label;
}
