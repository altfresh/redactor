#include "Basics/FS.hpp"
#include <fstream>
#include <filesystem>
#include "test_common.hpp"
#include "Acp/AcpClient.hpp"
#include "cJSON.h"
#include <SDL3/SDL_timer.h>
#include <cassert>
#include <cstdlib>
#include <functional>
#include <string>
#include <vector>

// The client's JsonRpc has no process (empty args): what it sends piles up in
// msg_in, and what the "agent" says is pushed into msg_out.

static std::vector<cJSON *> _AcpDrainSent(AcpClient &client)
{
  std::vector<cJSON *> sent;
  MsgQue::Packet packet;
  while (client.rpc->shared->msg_in.Peek(packet)) {
    std::string line(packet.begin(), packet.end());
    // Newline framing: exactly one line per message.
    assert(!line.empty() && line.back() == '\n');
    assert(line.find('\n') == line.size() - 1);
    cJSON *json = cJSON_Parse(line.c_str());
    assert(json != nullptr);
    sent.push_back(json);
  }
  return sent;
}

static void _AcpFree(std::vector<cJSON *> &sent)
{
  for (cJSON *json : sent) cJSON_Delete(json);
  sent.clear();
}

static void _AcpFeed(AcpClient &client, const std::string &json)
{
  std::vector<U8> data(json.begin(), json.end());
  client.rpc->shared->msg_out.Send({data.data(), data.size()});
  client.Update();
}

static std::string _AcpStr(cJSON *obj, const char *key)
{
  const char *value = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(obj, key));
  return value ? value : "";
}

static std::string _AcpMethod(cJSON *msg)
{
  return _AcpStr(msg, "method");
}

static cJSON *_AcpParams(cJSON *msg)
{
  return cJSON_GetObjectItemCaseSensitive(msg, "params");
}

static cJSON *_AcpResult(cJSON *msg)
{
  return cJSON_GetObjectItemCaseSensitive(msg, "result");
}

void test_acp_client_session()
{
  AcpClient client({}, "/work/project");
  std::string last_write_path, last_write_content;
  client.delegates.readTextFile = [](const std::string &path) -> std::optional<std::string> {
    if (path == "/work/project/a.txt") return std::string("one\ntwo\nthree\n");
    return std::nullopt;
  };
  client.delegates.writeTextFile = [&](const std::string &path, const std::string &content) -> std::string {
    last_write_path = path;
    last_write_content = content;
    return "";
  };
  std::vector<std::string> changed;
  client.delegates.fileChanged = [&](const std::string &path) { changed.push_back(path); };

  // 1. initialize goes out first, offering file access but no terminal.
  auto sent = _AcpDrainSent(client);
  assert(sent.size() == 1);
  assert(_AcpMethod(sent[0]) == "initialize");
  cJSON *caps = cJSON_GetObjectItemCaseSensitive(_AcpParams(sent[0]), "clientCapabilities");
  assert(cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(caps, "fs"), "readTextFile")));
  assert(cJSON_IsFalse(cJSON_GetObjectItemCaseSensitive(caps, "terminal")));
  assert(cJSON_GetObjectItemCaseSensitive(_AcpParams(sent[0]), "protocolVersion")->valueint == 1);
  _AcpFree(sent);
  assert(client.state == AcpState::STARTING);

  // 2. Its answer opens a session in the project folder.
  _AcpFeed(client, R"({"jsonrpc":"2.0","id":1,"result":{"protocolVersion":1,
    "agentInfo":{"name":"OpenCode","version":"1.2"},
    "authMethods":[{"id":"login","name":"Login","description":"Run `opencode auth login`"}]}})");
  assert(client.agent_name == "OpenCode");
  assert(client.auth_hint == "Run `opencode auth login`");
  assert(client.state == AcpState::CREATING_SESSION);
  sent = _AcpDrainSent(client);
  assert(sent.size() == 1);
  assert(_AcpMethod(sent[0]) == "session/new");
  assert(_AcpStr(_AcpParams(sent[0]), "cwd") == "/work/project");
  assert(cJSON_IsArray(cJSON_GetObjectItemCaseSensitive(_AcpParams(sent[0]), "mcpServers")));
  _AcpFree(sent);

  // 3. A prompt typed before the session is ready waits for it.
  assert(client.SendPrompt("Explain main.cpp"));
  assert(client.queued_prompt == "Explain main.cpp");
  assert(_AcpDrainSent(client).empty());

  // Shaped like Claude's adapter: modes (old API) and the same as config options.
  _AcpFeed(client, R"({"jsonrpc":"2.0","id":2,"result":{"sessionId":"ses_1",
    "modes":{"currentModeId":"default","availableModes":[{"id":"default","name":"Manual"},{"id":"plan","name":"Plan"}]},
    "configOptions":[
    {"id":"mode","name":"Mode","category":"mode","type":"select","currentValue":"default",
     "options":[{"value":"default","name":"Manual"},{"value":"plan","name":"Plan"}]},
    {"id":"model","name":"Model","category":"model","type":"select","currentValue":"zen/b",
     "options":[{"group":"Zen","name":"Zen","options":[{"value":"zen/a","name":"Model A"},{"value":"zen/b","name":"Model B"}]}]},
    {"id":"secret","name":"Unknown","type":"text","currentValue":"x"}]}})");
  assert(client.session_id == "ses_1");
  assert(client.config_options.size() == 2); // the non-select one is skipped
  assert(client.FindConfigOption("model")->options.size() == 2); // grouped options flattened
  assert(client.FindConfigOption("model")->ValueName() == "Model B");
  assert(client.FindConfigOption("mode")->ValueName() == "Manual");
  assert(client.queued_prompt.empty());
  assert(client.state == AcpState::PROMPTING);
  sent = _AcpDrainSent(client);
  assert(sent.size() == 1);
  assert(_AcpMethod(sent[0]) == "session/prompt");
  assert(_AcpStr(_AcpParams(sent[0]), "sessionId") == "ses_1");
  cJSON *block = cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(_AcpParams(sent[0]), "prompt"), 0);
  assert(_AcpStr(block, "type") == "text" && _AcpStr(block, "text") == "Explain main.cpp");
  int prompt_id = cJSON_GetObjectItemCaseSensitive(sent[0], "id")->valueint;
  _AcpFree(sent);
  assert(client.entries.size() == 1 && client.entries[0].kind == AcpEntryKind::USER);

  // 4. Streamed chunks join into one message; other sessions' updates are ignored.
  _AcpFeed(client, R"({"jsonrpc":"2.0","method":"session/update","params":{"sessionId":"ses_1",
    "update":{"sessionUpdate":"agent_thought_chunk","content":{"type":"text","text":"Reading it."}}}})");
  _AcpFeed(client, R"({"jsonrpc":"2.0","method":"session/update","params":{"sessionId":"ses_1",
    "update":{"sessionUpdate":"agent_message_chunk","content":{"type":"text","text":"Hel"}}}})");
  _AcpFeed(client, R"({"jsonrpc":"2.0","method":"session/update","params":{"sessionId":"ses_1",
    "update":{"sessionUpdate":"agent_message_chunk","content":{"type":"text","text":"lo\nworld"}}}})");
  _AcpFeed(client, R"({"jsonrpc":"2.0","method":"session/update","params":{"sessionId":"other",
    "update":{"sessionUpdate":"agent_message_chunk","content":{"type":"text","text":"nope"}}}})");
  assert(client.entries.size() == 3);
  assert(client.entries[1].kind == AcpEntryKind::THOUGHT && client.entries[1].text == "Reading it.");
  assert(client.entries[2].kind == AcpEntryKind::AGENT && client.entries[2].text == "Hello\nworld");

  // 5. A tool call, then an update that only carries what changed.
  _AcpFeed(client, R"({"jsonrpc":"2.0","method":"session/update","params":{"sessionId":"ses_1",
    "update":{"sessionUpdate":"tool_call","toolCallId":"t1","title":"Edit main.cpp","kind":"edit",
    "status":"pending","locations":[{"path":"/work/project/main.cpp","line":12}]}}})");
  assert(changed.empty());
  _AcpFeed(client, R"({"jsonrpc":"2.0","method":"session/update","params":{"sessionId":"ses_1",
    "update":{"sessionUpdate":"tool_call_update","toolCallId":"t1","status":"completed",
    "content":[{"type":"diff","path":"/work/project/main.cpp","oldText":"a\n","newText":"a\nb\n"},
               {"type":"content","content":{"type":"text","text":"Edited."}}]}}})");
  AcpToolCall *tool = client.FindToolCall("t1");
  assert(tool != nullptr);
  assert(client.entries.size() == 4);
  assert(tool->title == "Edit main.cpp" && tool->kind == "edit" && tool->status == "completed");
  assert(tool->locations.size() == 1 && tool->locations[0].line == 12);
  assert(tool->diffs.size() == 1 && tool->diffs[0].new_text == "a\nb\n");
  assert(tool->text == "Edited.");
  // Finishing an edit reports the file once (it's both the diff's and the location's path).
  assert(changed.size() == 1 && changed[0] == "/work/project/main.cpp");
  _AcpFeed(client, R"({"jsonrpc":"2.0","method":"session/update","params":{"sessionId":"ses_1",
    "update":{"sessionUpdate":"tool_call_update","toolCallId":"t1","status":"completed"}}})");
  assert(changed.size() == 1); // only on the transition to completed

  // 6. Plans replace each other whole.
  _AcpFeed(client, R"({"jsonrpc":"2.0","method":"session/update","params":{"sessionId":"ses_1",
    "update":{"sessionUpdate":"plan","entries":[{"content":"Read","priority":"high","status":"completed"},
    {"content":"Write","priority":"high","status":"in_progress"}]}}})");
  assert(client.plan.size() == 2 && client.plan[1].status == "in_progress");

  // Draft plan operations: an items body replaces the plan, markdown leaves it, removal clears it.
  _AcpFeed(client, R"({"jsonrpc":"2.0","method":"session/update","params":{"sessionId":"ses_1",
    "update":{"sessionUpdate":"plan_update","plan":{"type":"items","planId":"p","entries":[
    {"content":"A","priority":"high","status":"pending"}]}}}})");
  assert(client.plan.size() == 1 && client.plan[0].content == "A");
  _AcpFeed(client, R"({"jsonrpc":"2.0","method":"session/update","params":{"sessionId":"ses_1",
    "update":{"sessionUpdate":"plan_update","plan":{"type":"markdown","planId":"q","content":"# x"}}}})");
  assert(client.plan.size() == 1);
  _AcpFeed(client, R"({"jsonrpc":"2.0","method":"session/update","params":{"sessionId":"ses_1",
    "update":{"sessionUpdate":"plan_removed","planId":"p"}}})");
  assert(client.plan.empty());

  // 7. fs/read_text_file: 1-based line and a limit, with a string request id.
  _AcpFeed(client, R"({"jsonrpc":"2.0","id":"r1","method":"fs/read_text_file",
    "params":{"sessionId":"ses_1","path":"/work/project/a.txt","line":2,"limit":1}})");
  sent = _AcpDrainSent(client);
  assert(sent.size() == 1);
  assert(_AcpStr(sent[0], "id") == "r1");
  assert(_AcpStr(_AcpResult(sent[0]), "content") == "two\n");
  _AcpFree(sent);

  _AcpFeed(client, R"({"jsonrpc":"2.0","id":8,"method":"fs/read_text_file",
    "params":{"sessionId":"ses_1","path":"/work/project/missing.txt"}})");
  sent = _AcpDrainSent(client);
  assert(sent.size() == 1);
  assert(cJSON_GetObjectItemCaseSensitive(sent[0], "error") != nullptr);
  assert(cJSON_GetObjectItemCaseSensitive(sent[0], "id")->valueint == 8);
  _AcpFree(sent);

  // 8. fs/write_text_file goes to the delegate and gets an empty result.
  _AcpFeed(client, R"({"jsonrpc":"2.0","id":9,"method":"fs/write_text_file",
    "params":{"sessionId":"ses_1","path":"/work/project/b.txt","content":"new\n"}})");
  assert(last_write_path == "/work/project/b.txt" && last_write_content == "new\n");
  sent = _AcpDrainSent(client);
  assert(sent.size() == 1);
  assert(cJSON_IsObject(_AcpResult(sent[0])));
  _AcpFree(sent);

  // 9. Permission requests wait for the user's answer.
  _AcpFeed(client, R"({"jsonrpc":"2.0","id":10,"method":"session/request_permission",
    "params":{"sessionId":"ses_1","toolCall":{"toolCallId":"t2","title":"Run make","kind":"execute"},
    "options":[{"optionId":"once","name":"Allow once","kind":"allow_once"},
               {"optionId":"no","name":"Reject","kind":"reject_once"}]}})");
  assert(client.permissions.size() == 1);
  assert(client.permissions[0].title == "Run make");
  assert(client.permissions[0].options.size() == 2);
  assert(client.FindToolCall("t2") != nullptr); // shown in the transcript too
  AcpToolCall *call = client.FindToolCall("t2");
  call->started -= std::chrono::seconds(10);
  auto started_before = call->started;
  assert(_AcpDrainSent(client).empty());
  client.AnswerPermission(0, "once");
  assert(call->started > started_before);
  assert(client.permissions.empty());
  sent = _AcpDrainSent(client);
  assert(sent.size() == 1);
  assert(cJSON_GetObjectItemCaseSensitive(sent[0], "id")->valueint == 10);
  cJSON *outcome = cJSON_GetObjectItemCaseSensitive(_AcpResult(sent[0]), "outcome");
  assert(_AcpStr(outcome, "outcome") == "selected" && _AcpStr(outcome, "optionId") == "once");
  _AcpFree(sent);

  // 10. Unknown agent requests get a method-not-found error, not silence.
  _AcpFeed(client, R"({"jsonrpc":"2.0","id":11,"method":"terminal/create","params":{"sessionId":"ses_1"}})");
  sent = _AcpDrainSent(client);
  assert(sent.size() == 1);
  assert(cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(sent[0], "error"), "code")->valueint == -32601);
  _AcpFree(sent);

  // 11. The turn ends.
  _AcpFeed(client, "{\"jsonrpc\":\"2.0\",\"id\":" + std::to_string(prompt_id) + ",\"result\":{\"stopReason\":\"end_turn\"}}");
  assert(client.state == AcpState::READY);

  // 12. Cancelling: pending permissions are answered "cancelled", then session/cancel.
  // The plan outlives a follow-up prompt.
  _AcpFeed(client, R"({"jsonrpc":"2.0","method":"session/update","params":{"sessionId":"ses_1",
    "update":{"sessionUpdate":"plan","entries":[{"content":"Fix","priority":"high","status":"pending"}]}}})");
  assert(client.SendPrompt("Do it"));
  assert(client.plan.size() == 1);
  sent = _AcpDrainSent(client);
  int second_prompt_id = cJSON_GetObjectItemCaseSensitive(sent[0], "id")->valueint;
  _AcpFree(sent);
  _AcpFeed(client, R"({"jsonrpc":"2.0","id":12,"method":"session/request_permission",
    "params":{"sessionId":"ses_1","toolCall":{"toolCallId":"t3"},
    "options":[{"optionId":"once","name":"Allow once","kind":"allow_once"}]}})");
  assert(client.SendPrompt("Again")); // waits for the turn
  assert(client.queued_prompt == "Again");
  client.Cancel(); // and goes with it
  assert(client.queued_prompt.empty());
  sent = _AcpDrainSent(client);
  assert(sent.size() == 2);
  assert(_AcpStr(cJSON_GetObjectItemCaseSensitive(_AcpResult(sent[0]), "outcome"), "outcome") == "cancelled");
  assert(_AcpMethod(sent[1]) == "session/cancel");
  assert(cJSON_GetObjectItemCaseSensitive(sent[1], "id") == nullptr); // a notification
  _AcpFree(sent);
  _AcpFeed(client, "{\"jsonrpc\":\"2.0\",\"id\":" + std::to_string(second_prompt_id) + ",\"result\":{\"stopReason\":\"cancelled\"}}");
  assert(client.state == AcpState::READY);
  assert(client.entries.back().kind == AcpEntryKind::NOTICE);

  // 13. Switching models: shown right away, then replaced by the agent's answer.
  client.SetConfigOption(1, "zen/a");
  assert(client.FindConfigOption("model")->value == "zen/a");
  sent = _AcpDrainSent(client);
  assert(sent.size() == 1);
  assert(_AcpMethod(sent[0]) == "session/set_config_option");
  assert(_AcpStr(_AcpParams(sent[0]), "configId") == "model");
  assert(_AcpStr(_AcpParams(sent[0]), "value") == "zen/a");
  int set_id = cJSON_GetObjectItemCaseSensitive(sent[0], "id")->valueint;
  _AcpFree(sent);
  _AcpFeed(client, "{\"jsonrpc\":\"2.0\",\"id\":" + std::to_string(set_id) + R"(,"result":{"configOptions":[
    {"id":"model","name":"Model","category":"model","type":"select","currentValue":"zen/a",
     "options":[{"value":"zen/a","name":"Model A"}]},
    {"id":"effort","name":"Effort","category":"thought_level","type":"select","currentValue":"high",
     "options":[{"value":"high","name":"High"}]}]}})");
  assert(client.config_options.size() == 2);
  assert(client.FindConfigOption("thought_level") != nullptr);
  assert(client.pending_changes.empty());

  // 14. A refused change is put back.
  client.SetConfigOption(0, "zen/missing");
  assert(client.config_options[0].value == "zen/missing");
  sent = _AcpDrainSent(client);
  set_id = cJSON_GetObjectItemCaseSensitive(sent[0], "id")->valueint;
  _AcpFree(sent);
  _AcpFeed(client, "{\"jsonrpc\":\"2.0\",\"id\":" + std::to_string(set_id) + R"(,"error":{"code":-32602,"message":"Unknown model"}})");
  assert(client.config_options[0].value == "zen/a");
  assert(client.entries.back().kind == AcpEntryKind::NOTICE);
  assert(client.pending_changes.empty());
}

void test_acp_client_auth_failure()
{
  AcpClient client({}, "/work");
  auto sent = _AcpDrainSent(client);
  _AcpFree(sent);
  _AcpFeed(client, R"({"jsonrpc":"2.0","id":1,"result":{"protocolVersion":1,
    "authMethods":[{"id":"login","name":"Login","description":"Run `agent login`"}]}})");
  _AcpFree(sent = _AcpDrainSent(client));
  _AcpFeed(client, R"({"jsonrpc":"2.0","id":2,"error":{"code":-32000,"message":"Authentication required"}})");
  assert(client.state == AcpState::FAILED);
  assert(client.status.find("Authentication required") != std::string::npos);
  assert(client.status.find("Run `agent login`") != std::string::npos);
  assert(!client.SendPrompt("hi"));
}

void test_acp_client_rewind()
{
  namespace fs = std::filesystem;
  fs::path dir = fs::temp_directory_path() / "redactor_acp_rewind";
  fs::remove_all(dir);
  fs::create_directories(dir);
  std::string kept = (dir / "kept.txt").string(), made = (dir / "made.txt").string();
  { std::ofstream(kept) << "one"; }

  AcpClient client({}, dir.string());
  std::vector<std::string> changed;
  client.delegates.fileChanged = [&](const std::string &path) { changed.push_back(path); };
  auto sent = _AcpDrainSent(client);
  _AcpFree(sent);
  _AcpFeed(client, R"({"jsonrpc":"2.0","id":1,"result":{"protocolVersion":1}})");
  _AcpFree(sent = _AcpDrainSent(client));
  _AcpFeed(client, R"({"jsonrpc":"2.0","id":2,"result":{"sessionId":"s"}})");

  assert(client.SendPrompt("edit"));
  _AcpFree(sent = _AcpDrainSent(client));
  int prompt_id = 3;
  // The agent announces its edits (before touching the files), then does them.
  for (const std::string &path : {kept, made}) {
    _AcpFeed(client, R"({"jsonrpc":"2.0","method":"session/update","params":{"sessionId":"s","update":{
      "sessionUpdate":"tool_call","toolCallId":")" + path + R"(","kind":"edit","status":"in_progress",
      "locations":[{"path":")" + path + R"("}]}}})");
  }
  { std::ofstream(kept) << "two"; }
  { std::ofstream(made) << "new"; }
  _AcpFeed(client, "{\"jsonrpc\":\"2.0\",\"id\":" + std::to_string(prompt_id) + ",\"result\":{\"stopReason\":\"end_turn\"}}");
  assert(client.state == AcpState::READY);
  assert(client.checkpoints.size() == 1 && client.checkpoints[0].files.size() == 2);
  assert(client.CheckpointForEntry(0) == &client.checkpoints[0]);

  assert(client.Rewind(0) == 2);
  assert(FS::ReadRawFileString(kept).value() == "one");
  assert(!fs::exists(made));
  assert(client.checkpoints.empty() && changed.size() == 2);
  assert(client.context_notes.size() == 1);
  assert(client.Rewind(0) == -1);
  fs::remove_all(dir);
}

void test_acp_client_revert_file()
{
  namespace fs = std::filesystem;
  fs::path dir = fs::temp_directory_path() / "redactor_acp_revert_file";
  fs::remove_all(dir);
  fs::create_directories(dir);
  std::string kept = (dir / "kept.txt").string(), made = (dir / "made.txt").string();
  { std::ofstream(kept) << "one"; }

  AcpClient client({}, dir.string());
  std::vector<std::string> changed;
  client.delegates.fileChanged = [&](const std::string &path) { changed.push_back(path); };
  auto sent = _AcpDrainSent(client);
  _AcpFree(sent);
  _AcpFeed(client, R"({"jsonrpc":"2.0","id":1,"result":{"protocolVersion":1}})");
  _AcpFree(sent = _AcpDrainSent(client));
  _AcpFeed(client, R"({"jsonrpc":"2.0","id":2,"result":{"sessionId":"s"}})");

  assert(client.SendPrompt("edit"));
  _AcpFree(sent = _AcpDrainSent(client));
  for (const std::string &path : {kept, made}) {
    _AcpFeed(client, R"({"jsonrpc":"2.0","method":"session/update","params":{"sessionId":"s","update":{
      "sessionUpdate":"tool_call","toolCallId":")" + path + R"(","kind":"edit","status":"in_progress",
      "locations":[{"path":")" + path + R"("}]}}})");
  }
  { std::ofstream(kept) << "two"; }
  { std::ofstream(made) << "new"; }
  _AcpFeed(client, "{\"jsonrpc\":\"2.0\",\"id\":3,\"result\":{\"stopReason\":\"end_turn\"}}");
  assert(client.state == AcpState::READY);

  assert(!client.CanRevertFile((dir / "other.txt").string()));
  assert(!client.RevertFile((dir / "other.txt").string()));
  assert(client.CanRevertFile(kept));
  assert(client.RevertFile(kept));
  assert(FS::ReadRawFileString(kept).value() == "one");
  assert(changed.size() == 1 && changed[0] == kept);
  assert(client.checkpoints[0].files.size() == 1);
  assert(!client.CanRevertFile(kept));
  // The reverted file's snapshot is gone, so a rewind only undoes the other file.
  assert(client.Rewind(0) == 1);
  assert(FS::ReadRawFileString(kept).value() == "one");
  assert(!fs::exists(made));
  fs::remove_all(dir);
}

void test_acp_client_permission_rules()
{
  namespace fs = std::filesystem;
  fs::path dir = fs::temp_directory_path() / "redactor_acp_rules";
  fs::remove_all(dir);
  fs::create_directories(dir);
  auto ask = [](AcpClient &client, int rpc_id, const std::string &call, const std::string &cmd) {
    _AcpFeed(client, "{\"jsonrpc\":\"2.0\",\"id\":" + std::to_string(rpc_id) + R"(,"method":"session/request_permission","params":{
      "sessionId":"s","toolCall":{"toolCallId":")" + call + R"(","title":")" + cmd + R"(","kind":"execute","rawInput":{"command":")" + cmd + R"("}},
      "options":[{"optionId":"y","name":"Yes","kind":"allow_once"},{"optionId":"n","name":"No","kind":"reject_once"}]}})");
  };
  {
    AcpClient client({}, dir.string());
    auto sent = _AcpDrainSent(client);
    _AcpFree(sent);
    _AcpFeed(client, R"({"jsonrpc":"2.0","id":1,"result":{"protocolVersion":1}})");
    _AcpFree(sent = _AcpDrainSent(client));
    _AcpFeed(client, R"({"jsonrpc":"2.0","id":2,"result":{"sessionId":"s"}})");
    assert(client.SendPrompt("go"));
    _AcpFree(sent = _AcpDrainSent(client));

    ask(client, 10, "c1", "git status");
    assert(client.permissions.size() == 1);
    auto rule = client.RuleForRequest(client.permissions[0], true);
    assert(rule && rule->kind == "execute" && rule->command == "git status");
    client.AddPermissionRule(*rule);
    client.AddPermissionRule(*rule);
    assert(client.permission_rules.size() == 1);
    assert(client.AnswerPermissionFor("c1", true));
    _AcpFree(sent = _AcpDrainSent(client));

    // The same command is answered without asking; a similar one is not.
    ask(client, 11, "c2", "git status");
    assert(client.permissions.empty() && client.auto_decisions.size() == 1);
    sent = _AcpDrainSent(client);
    assert(sent.size() == 1 && _AcpStr(cJSON_GetObjectItemCaseSensitive(_AcpResult(sent[0]), "outcome"), "optionId") == "y");
    _AcpFree(sent);
    ask(client, 12, "c3", "git status; rm -rf /");
    assert(client.permissions.size() == 1 && client.auto_decisions.size() == 1);
  }
  {
    // Rules outlive the client.
    AcpClient client({}, dir.string());
    assert(client.permission_rules.size() == 1 && client.permission_rules[0].command == "git status");
    // An edit (flip the decision, widen the scope) is saved too.
    AcpPermissionRule edited = client.permission_rules[0];
    edited.allow = false;
    client.UpdatePermissionRule(0, edited);
    client.AddPermissionRule({"execute", "ls", true});
    edited.command.clear();
    client.UpdatePermissionRule(1, edited);
    assert(client.permission_rules.size() == 2 && !client.permission_rules[1].allow && client.permission_rules[1].command.empty());
    edited = client.permission_rules[1];
    edited.command = "git status"; // collides with rule 0: that one is dropped
    assert(client.UpdatePermissionRule(1, edited) == 0); // the edited rule moved down to index 0
    assert(client.permission_rules.size() == 1 && client.permission_rules[0].command == "git status");
    assert(client.UpdatePermissionRule(0, edited) == 0); // no collision: stays
    assert(client.UpdatePermissionRule(5, edited) == 5 && client.permission_rules.size() == 1); // out of range: unchanged
  }
  {
    AcpClient client({}, dir.string());
    assert(client.permission_rules.size() == 1 && !client.permission_rules[0].allow);
    client.RemovePermissionRule(0);
  }
  AcpClient client({}, dir.string());
  assert(client.permission_rules.empty());
  fs::remove_all(dir);
}

void test_acp_client_older_models_api()
{
  AcpClient client({}, "/work");
  auto sent = _AcpDrainSent(client);
  _AcpFree(sent);
  _AcpFeed(client, R"({"jsonrpc":"2.0","id":1,"result":{"protocolVersion":1}})");
  _AcpFree(sent = _AcpDrainSent(client));
  _AcpFeed(client, R"({"jsonrpc":"2.0","id":2,"result":{"sessionId":"s","models":{"currentModelId":"m1",
    "availableModels":[{"modelId":"m1","name":"One"},{"modelId":"m2","name":"Two"}]}}})");
  assert(client.state == AcpState::READY);
  AcpConfigOption *model = client.FindConfigOption("model");
  assert(model && model->api == AcpConfigOption::Api::SET_MODEL && model->ValueName() == "One");
  client.SetConfigOption(0, "m2");
  sent = _AcpDrainSent(client);
  assert(sent.size() == 1);
  assert(_AcpMethod(sent[0]) == "session/set_model");
  assert(_AcpStr(_AcpParams(sent[0]), "modelId") == "m2");
  _AcpFree(sent);
}

void test_acp_client_older_modes_api()
{
  AcpClient client({}, "/work");
  auto sent = _AcpDrainSent(client);
  _AcpFree(sent);
  _AcpFeed(client, R"({"jsonrpc":"2.0","id":1,"result":{"protocolVersion":1}})");
  _AcpFree(sent = _AcpDrainSent(client));
  _AcpFeed(client, R"({"jsonrpc":"2.0","id":2,"result":{"sessionId":"s","modes":{"currentModeId":"ask",
    "availableModes":[{"id":"ask","name":"Ask"},{"id":"code","name":"Code"}]}}})");
  AcpConfigOption *mode = client.FindConfigOption("mode");
  assert(mode && mode->api == AcpConfigOption::Api::SET_MODE && mode->ValueName() == "Ask");
  client.SetConfigOption(0, "code");
  sent = _AcpDrainSent(client);
  assert(_AcpMethod(sent[0]) == "session/set_mode");
  assert(_AcpStr(_AcpParams(sent[0]), "modeId") == "code");
  _AcpFree(sent);

  // The agent can switch modes itself (e.g. leaving plan mode).
  _AcpFeed(client, R"({"jsonrpc":"2.0","method":"session/update","params":{"sessionId":"s",
    "update":{"sessionUpdate":"current_mode_update","currentModeId":"ask"}}})");
  assert(client.FindConfigOption("mode")->value == "ask");
}

void test_acp_apply_diffs()
{
  std::vector<AcpToolDiff> diffs = {{"/p/a.py", "    print(\"Hello \" + name)", "    print(f\"Hello {name}\")"}};
  auto out = AcpApplyDiffs("def greet(name):\n    print(\"Hello \" + name)\n", diffs, "/p/a.py");
  assert(out && *out == "def greet(name):\n    print(f\"Hello {name}\")\n");

  // Several edits in order; other files' diffs are ignored.
  diffs = {{"/p/a.py", "one", "1"}, {"/p/b.py", "x", "y"}, {"/p/a.py", "1 two", "1 2"}};
  out = AcpApplyDiffs("one two three", diffs, "/p/a.py");
  assert(out && *out == "1 2 three");

  // No old text: a new file, or the whole file written.
  out = AcpApplyDiffs("old", {{"/p/a.py", "", "new\n"}}, "/p/a.py");
  assert(out && *out == "new\n");

  // A snippet that isn't there, or is there twice, can't be placed.
  assert(!AcpApplyDiffs("abc", {{"/p/a.py", "zzz", "y"}}, "/p/a.py"));
  assert(!AcpApplyDiffs("x x", {{"/p/a.py", "x", "y"}}, "/p/a.py"));
  // Nothing for this file.
  assert(!AcpApplyDiffs("abc", {{"/p/b.py", "a", "b"}}, "/p/a.py"));
}

void test_acp_client_edit_review()
{
  AcpClient client({}, "/work");
  std::vector<std::string> asked, settled;
  std::vector<std::pair<std::string, std::string>> writes;
  client.delegates.permissionAsked = [&](const AcpPermissionRequest &request, const AcpToolCall *tool) {
    // The tool call (with the diff from the request) is there to review.
    assert(tool && tool->diffs.size() == 1 && tool->diffs[0].path == "/work/a.py");
    asked.push_back(request.tool_call_id);
  };
  client.delegates.permissionSettled = [&](const std::string &id) { settled.push_back(id); };
  client.delegates.writeTextFile = [&](const std::string &, const std::string &) -> std::string {
    assert(!"an override goes through overrideEdit, which keeps unsaved changes");
    return "";
  };
  bool unsaved = false;
  client.delegates.overrideEdit = [&](const std::string &path, const std::string &content,
                                      bool &unsaved_kept) -> std::string {
    writes.push_back({path, content});
    unsaved_kept = unsaved;
    return "";
  };

  auto sent = _AcpDrainSent(client);
  _AcpFree(sent);
  _AcpFeed(client, R"({"jsonrpc":"2.0","id":1,"result":{"protocolVersion":1}})");
  _AcpFree(sent = _AcpDrainSent(client));
  _AcpFeed(client, R"({"jsonrpc":"2.0","id":2,"result":{"sessionId":"s"}})");
  assert(client.SendPrompt("edit it"));
  sent = _AcpDrainSent(client);
  int prompt_id = cJSON_GetObjectItemCaseSensitive(sent[0], "id")->valueint;
  _AcpFree(sent);

  // 1. Asked about an edit: options in the order Claude's adapter sends them.
  const char *ask = R"({"jsonrpc":"2.0","id":20,"method":"session/request_permission","params":{"sessionId":"s",
    "toolCall":{"toolCallId":"e1","title":"Edit a.py","kind":"edit",
      "content":[{"type":"diff","path":"/work/a.py","oldText":"a","newText":"b"}]},
    "options":[{"optionId":"always","name":"Yes, all session","kind":"allow_always"},
               {"optionId":"once","name":"Yes","kind":"allow_once"},
               {"optionId":"no","name":"No","kind":"reject_once"}]}})";
  _AcpFeed(client, ask);
  assert(asked.size() == 1 && asked[0] == "e1");

  // 2. Saved after changing it: allowed (the one-time option), and the user's
  // text replaces the agent's once its edit is done.
  assert(client.AnswerPermissionFor("e1", true));
  assert(settled.size() == 1 && settled[0] == "e1");
  sent = _AcpDrainSent(client);
  assert(_AcpStr(cJSON_GetObjectItemCaseSensitive(_AcpResult(sent[0]), "outcome"), "optionId") == "once");
  _AcpFree(sent);
  client.OverrideEditResult("e1", "/work/a.py", "user version\n");
  assert(writes.empty());
  _AcpFeed(client, R"({"jsonrpc":"2.0","method":"session/update","params":{"sessionId":"s",
    "update":{"sessionUpdate":"tool_call_update","toolCallId":"e1","status":"completed"}}})");
  assert(writes.size() == 1 && writes[0].second == "user version\n");
  assert(client.edit_overrides.empty());
  assert(client.context_notes.size() == 1);
  assert(client.entries.back().kind == AcpEntryKind::NOTICE);
  assert(client.entries.back().text == "Saved your reviewed version of a.py in place of the agent's edit.");

  // 3. Rejected from a review: the one-time reject.
  _AcpFeed(client, std::string(ask).replace(std::string(ask).find("\"id\":20"), 7, "\"id\":21"));
  assert(client.AnswerPermissionFor("e1", false));
  sent = _AcpDrainSent(client);
  assert(_AcpStr(cJSON_GetObjectItemCaseSensitive(_AcpResult(sent[0]), "outcome"), "optionId") == "no");
  _AcpFree(sent);
  assert(!client.AnswerPermissionFor("e1", true)); // nothing left to answer

  // 4. A question still open when the turn ends is settled too.
  _AcpFeed(client, std::string(ask).replace(std::string(ask).find("\"id\":20"), 7, "\"id\":22"));
  settled.clear();
  _AcpFeed(client, "{\"jsonrpc\":\"2.0\",\"id\":" + std::to_string(prompt_id) + ",\"result\":{\"stopReason\":\"end_turn\"}}");
  assert(settled.size() == 1 && client.permissions.empty());

  // 5. The note about the changed edit goes with the next prompt, once.
  assert(client.SendPrompt("next"));
  sent = _AcpDrainSent(client);
  cJSON *prompt = cJSON_GetObjectItemCaseSensitive(_AcpParams(sent[0]), "prompt");
  assert(cJSON_GetArraySize(prompt) == 2);
  assert(_AcpStr(cJSON_GetArrayItem(prompt, 0), "text").find("/work/a.py") != std::string::npos);
  assert(_AcpStr(cJSON_GetArrayItem(prompt, 1), "text") == "next");
  assert(client.context_notes.empty());
  _AcpFree(sent);

  // 6. The file's tab had unsaved changes: they stay, only the disk gets the
  // user's version, and the notice says so.
  unsaved = true;
  writes.clear();
  std::string ask2 = std::string(ask).replace(std::string(ask).find("\"id\":20"), 7, "\"id\":23");
  ask2.replace(ask2.find("\"e1\""), 4, "\"e2\"");
  _AcpFeed(client, ask2);
  assert(client.AnswerPermissionFor("e2", true));
  _AcpFree(sent = _AcpDrainSent(client));
  client.OverrideEditResult("e2", "/work/a.py", "user version\n");
  _AcpFeed(client, R"({"jsonrpc":"2.0","method":"session/update","params":{"sessionId":"s",
    "update":{"sessionUpdate":"tool_call_update","toolCallId":"e2","status":"completed"}}})");
  assert(writes.size() == 1);
  assert(client.entries.back().text == "Wrote your reviewed version of a.py to disk in place of the agent's edit; "
                                       "its tab keeps your unsaved changes.");
}

void test_acp_slash_commands()
{
  AcpClient client({}, "/work");
  auto sent = _AcpDrainSent(client);
  _AcpFree(sent);
  _AcpFeed(client, R"({"jsonrpc":"2.0","id":1,"result":{"protocolVersion":1}})");
  _AcpFree(sent = _AcpDrainSent(client));
  _AcpFeed(client, R"({"jsonrpc":"2.0","id":2,"result":{"sessionId":"s"}})");
  _AcpFeed(client, R"({"jsonrpc":"2.0","method":"session/update","params":{"sessionId":"s","update":{
    "sessionUpdate":"available_commands_update","availableCommands":[
      {"name":"compact","description":"Summarize","input":{"hint":"<instructions>"}},
      {"name":"code-review","description":"Review the diff","input":null},
      {"name":"figma:figma-use","description":"Figma"},
      {"name":"review","description":"Review a PR"}]}}})");
  assert(client.commands.size() == 4);
  assert(client.commands[0].hint == "<instructions>");
  assert(client.commands[1].hint.empty() && client.commands[2].hint.empty());

  // Everything for an empty query, in the agent's order.
  assert(AcpMatchCommands(client.commands, "").size() == 4);
  // Name prefix first, then a plugin command's own name, then anywhere in the name.
  auto matches = AcpMatchCommands(client.commands, "Re");
  assert(matches.size() == 2 && matches[0] == 3 && matches[1] == 1); // review, then code-review
  matches = AcpMatchCommands(client.commands, "figma-u");
  assert(matches.size() == 1 && matches[0] == 2);
  matches = AcpMatchCommands(client.commands, "co");
  assert(matches.size() == 2 && matches[0] == 0 && matches[1] == 1);
  assert(AcpMatchCommands(client.commands, "zzz").empty());
}

void test_acp_client_sessions()
{
  AcpClient client({}, "/work");
  auto sent = _AcpDrainSent(client);
  _AcpFree(sent);
  _AcpFeed(client, R"({"jsonrpc":"2.0","id":1,"result":{"protocolVersion":1,
    "agentCapabilities":{"loadSession":true,"sessionCapabilities":{"list":{},"resume":{}}}}})");
  assert(client.can_load_sessions && client.can_list_sessions);
  _AcpFree(sent = _AcpDrainSent(client));
  _AcpFeed(client, R"({"jsonrpc":"2.0","id":2,"result":{"sessionId":"now"}})");
  assert(client.SendPrompt("current question"));
  sent = _AcpDrainSent(client);
  int prompt_id = cJSON_GetObjectItemCaseSensitive(sent[0], "id")->valueint;
  _AcpFree(sent);
  _AcpFeed(client, "{\"jsonrpc\":\"2.0\",\"id\":" + std::to_string(prompt_id) + ",\"result\":{\"stopReason\":\"end_turn\"}}");

  // 1. Listing this folder's sessions.
  client.ListSessions();
  assert(client.sessions_loading);
  sent = _AcpDrainSent(client);
  assert(_AcpMethod(sent[0]) == "session/list" && _AcpStr(_AcpParams(sent[0]), "cwd") == "/work");
  int list_id = cJSON_GetObjectItemCaseSensitive(sent[0], "id")->valueint;
  _AcpFree(sent);
  _AcpFeed(client, "{\"jsonrpc\":\"2.0\",\"id\":" + std::to_string(list_id) + R"(,"result":{"sessions":[
    {"sessionId":"old","cwd":"/work","title":"Fix the parser","updatedAt":"2026-10-05T21:22:30.838Z"},
    {"sessionId":"older","cwd":"/work"}]}})");
  assert(!client.sessions_loading && client.sessions.size() == 2);
  assert(client.sessions[0].title == "Fix the parser" && client.sessions[1].title.empty());

  // 2. Loading one: the transcript is replaced by the agent's replay, which
  // arrives as updates for the loaded id before the answer.
  assert(client.LoadSession("old"));
  assert(client.state == AcpState::LOADING && client.entries.empty() && client.session_id == "old");
  assert(!client.LoadSession("older")); // one at a time
  assert(client.SendPrompt("queued")); // waits for the load
  sent = _AcpDrainSent(client);
  assert(sent.size() == 1 && _AcpMethod(sent[0]) == "session/load");
  assert(_AcpStr(_AcpParams(sent[0]), "sessionId") == "old" && _AcpStr(_AcpParams(sent[0]), "cwd") == "/work");
  int load_id = cJSON_GetObjectItemCaseSensitive(sent[0], "id")->valueint;
  _AcpFree(sent);
  _AcpFeed(client, R"({"jsonrpc":"2.0","method":"session/update","params":{"sessionId":"old","update":{
    "sessionUpdate":"user_message_chunk","messageId":"u1","content":{"type":"text","text":"Why?"}}}})");
  _AcpFeed(client, R"({"jsonrpc":"2.0","method":"session/update","params":{"sessionId":"old","update":{
    "sessionUpdate":"agent_message_chunk","messageId":"a1","content":{"type":"text","text":"Because."}}}})");
  // A second agent message right after the first stays separate.
  _AcpFeed(client, R"({"jsonrpc":"2.0","method":"session/update","params":{"sessionId":"old","update":{
    "sessionUpdate":"agent_message_chunk","messageId":"a2","content":{"type":"text","text":"Also this."}}}})");
  // An interrupted request during replay is mapped to a "Stopped." notice instead of a user bubble.
  _AcpFeed(client, R"({"jsonrpc":"2.0","method":"session/update","params":{"sessionId":"old","update":{
    "sessionUpdate":"user_message_chunk","messageId":"u2","content":{"type":"text","text":"[Request interrupted by user for tool use]"}}}})");
  assert(client.entries.size() == 4);
  assert(client.entries[0].kind == AcpEntryKind::USER && client.entries[0].text == "Why?");
  assert(client.entries[2].text == "Also this.");
  assert(client.entries[3].kind == AcpEntryKind::NOTICE && client.entries[3].text == "Stopped.");
  _AcpFeed(client, "{\"jsonrpc\":\"2.0\",\"id\":" + std::to_string(load_id) + R"(,"result":{"configOptions":[
    {"id":"model","name":"Model","category":"model","type":"select","currentValue":"m","options":[{"value":"m","name":"M"}]}]}})");
  assert(client.FindConfigOption("model") != nullptr);
  // Loaded: the queued prompt goes to the loaded session.
  assert(client.state == AcpState::PROMPTING);
  sent = _AcpDrainSent(client);
  assert(_AcpMethod(sent[0]) == "session/prompt" && _AcpStr(_AcpParams(sent[0]), "sessionId") == "old");
  prompt_id = cJSON_GetObjectItemCaseSensitive(sent[0], "id")->valueint;
  _AcpFree(sent);
  _AcpFeed(client, "{\"jsonrpc\":\"2.0\",\"id\":" + std::to_string(prompt_id) + ",\"result\":{\"stopReason\":\"end_turn\"}}");

  // 3. A load that fails puts back the session that was open.
  size_t entries_before = client.entries.size();
  assert(client.LoadSession("older"));
  sent = _AcpDrainSent(client);
  load_id = cJSON_GetObjectItemCaseSensitive(sent[0], "id")->valueint;
  _AcpFree(sent);
  _AcpFeed(client, "{\"jsonrpc\":\"2.0\",\"id\":" + std::to_string(load_id) + R"(,"error":{"code":-32002,"message":"Session not found"}})");
  assert(client.state == AcpState::READY && client.session_id == "old");
  assert(client.entries.size() == entries_before + 1); // plus the notice
  assert(client.entries.back().kind == AcpEntryKind::NOTICE);
  assert(client.FindConfigOption("model") != nullptr);
}

void test_acp_tool_command()
{
  AcpClient client({}, "/work");
  auto sent = _AcpDrainSent(client);
  _AcpFree(sent);
  _AcpFeed(client, R"({"jsonrpc":"2.0","id":1,"result":{"protocolVersion":1}})");
  _AcpFree(sent = _AcpDrainSent(client));
  _AcpFeed(client, R"({"jsonrpc":"2.0","id":2,"result":{"sessionId":"s"}})");

  // opencode: the command and its folder in rawInput; the last update drops rawInput.
  _AcpFeed(client, R"({"jsonrpc":"2.0","method":"session/update","params":{"sessionId":"s","update":{
    "sessionUpdate":"tool_call","toolCallId":"b1","title":"bash","kind":"execute","status":"pending",
    "rawInput":{"cwd":"/work/sub"}}}})");
  assert(client.FindToolCall("b1")->command.empty());
  _AcpFeed(client, R"({"jsonrpc":"2.0","method":"session/update","params":{"sessionId":"s","update":{
    "sessionUpdate":"tool_call_update","toolCallId":"b1","title":"make test","status":"in_progress",
    "rawInput":{"command":"make test","cwd":"/work/sub"}}}})");
  _AcpFeed(client, R"({"jsonrpc":"2.0","method":"session/update","params":{"sessionId":"s","update":{
    "sessionUpdate":"tool_call_update","toolCallId":"b1","status":"completed","rawInput":null}}})");
  AcpToolCall *tool = client.FindToolCall("b1");
  assert(tool->command == "make test" && tool->command_cwd == "/work/sub");

  // argv as an array.
  _AcpFeed(client, R"({"jsonrpc":"2.0","method":"session/update","params":{"sessionId":"s","update":{
    "sessionUpdate":"tool_call","toolCallId":"b2","title":"Run","kind":"execute",
    "rawInput":{"command":["git","status","--short"]}}}})");
  assert(client.FindToolCall("b2")->command == "git status --short");
  assert(client.FindToolCall("b2")->command_cwd.empty());

  // claude-agent-acp: a subagent's calls carry the parent Task call in _meta; updates may omit it.
  _AcpFeed(client, R"({"jsonrpc":"2.0","method":"session/update","params":{"sessionId":"s","update":{
    "sessionUpdate":"tool_call","toolCallId":"task1","title":"Task","kind":"think","status":"in_progress"}}})");
  _AcpFeed(client, R"({"jsonrpc":"2.0","method":"session/update","params":{"sessionId":"s","update":{
    "sessionUpdate":"tool_call","toolCallId":"c1","title":"Read a.cpp","kind":"read","status":"in_progress",
    "_meta":{"claudeCode":{"toolName":"Read","parentToolUseId":"task1"}}}}})");
  _AcpFeed(client, R"({"jsonrpc":"2.0","method":"session/update","params":{"sessionId":"s","update":{
    "sessionUpdate":"tool_call_update","toolCallId":"c1","status":"completed"}}})");
  assert(client.FindToolCall("task1")->parent_id.empty());
  assert(client.FindToolCall("c1")->parent_id == "task1");
  assert(client.ToolCallChildCount("task1") == 1);
}

void test_acp_prompt_attachments()
{
  AcpClient client({}, "/work");
  auto sent = _AcpDrainSent(client);
  _AcpFree(sent);
  _AcpFeed(client, R"({"jsonrpc":"2.0","id":1,"result":{"protocolVersion":1,
    "agentCapabilities":{"promptCapabilities":{"embeddedContext":true}}}})");
  assert(client.can_embed_context);
  _AcpFree(sent = _AcpDrainSent(client));
  _AcpFeed(client, R"({"jsonrpc":"2.0","id":2,"result":{"sessionId":"s"}})");

  // A selection goes embedded (with its lines in the uri), a big file as a link.
  AcpAttachment selection{"/work/src/a.py", 3, 5, RefCnt<const std::string>::Make("x = 1\ny = 2\nz = 3\n"), {}, {}};
  AcpAttachment big_file{"/work/big.log", 0, 0, {}, {}, {}};
  assert(selection.Label("/work") == "src/a.py:3-5");
  assert(big_file.Label("/work") == "big.log");
  assert(client.SendPrompt("Explain", {selection, big_file}));
  sent = _AcpDrainSent(client);
  cJSON *prompt = cJSON_GetObjectItemCaseSensitive(_AcpParams(sent[0]), "prompt");
  assert(cJSON_GetArraySize(prompt) == 3);
  cJSON *embedded = cJSON_GetArrayItem(prompt, 1);
  assert(_AcpStr(embedded, "type") == "resource");
  cJSON *resource = cJSON_GetObjectItemCaseSensitive(embedded, "resource");
  assert(_AcpStr(resource, "uri") == "file:///work/src/a.py#L3-L5");
  assert(_AcpStr(resource, "text") == "x = 1\ny = 2\nz = 3\n");
  cJSON *link = cJSON_GetArrayItem(prompt, 2);
  assert(_AcpStr(link, "type") == "resource_link" && _AcpStr(link, "uri") == "file:///work/big.log");
  assert(_AcpStr(link, "name") == "big.log");
  _AcpFree(sent);
  // The transcript says what went with it.
  assert(client.entries.back().text.find("Attached: src/a.py:3-5 big.log") != std::string::npos);
}

void test_acp_image_attachments()
{
  AcpAttachment image;
  image.name = "Pasted image";
  image.mime_type = "image/png";
  image.data = RefCnt<const std::string>::Make(std::string("\x89PNG\r\n", 6));
  assert(image.Label("/work") == "Pasted image");

  for (bool takes_images : {true, false}) {
    AcpClient client({}, "/work");
    auto sent = _AcpDrainSent(client);
    _AcpFree(sent);
    _AcpFeed(client, std::string(R"({"jsonrpc":"2.0","id":1,"result":{"protocolVersion":1,
      "agentCapabilities":{"promptCapabilities":{"image":)") + (takes_images ? "true" : "false") + "}}}}");
    assert(client.can_send_images == takes_images);
    _AcpFree(sent = _AcpDrainSent(client));
    _AcpFeed(client, R"({"jsonrpc":"2.0","id":2,"result":{"sessionId":"s"}})");
    assert(client.SendPrompt("What is this?", {image}));
    sent = _AcpDrainSent(client);
    cJSON *prompt = cJSON_GetObjectItemCaseSensitive(_AcpParams(sent[0]), "prompt");
    if (takes_images) {
      assert(cJSON_GetArraySize(prompt) == 2);
      cJSON *block = cJSON_GetArrayItem(prompt, 1);
      assert(_AcpStr(block, "type") == "image" && _AcpStr(block, "mimeType") == "image/png");
      assert(_AcpStr(block, "data") == "iVBORw0K"); // base64 of the bytes
    } else {
      // Left out, and the transcript says so.
      assert(cJSON_GetArraySize(prompt) == 1);
      assert(client.entries.back().kind == AcpEntryKind::NOTICE);
    }
    _AcpFree(sent);
  }
}

void test_acp_session_pages()
{
  AcpClient client({}, "/work");
  auto sent = _AcpDrainSent(client);
  _AcpFree(sent);
  _AcpFeed(client, R"({"jsonrpc":"2.0","id":1,"result":{"protocolVersion":1,
    "agentCapabilities":{"loadSession":true,"sessionCapabilities":{"list":{}}}}})");
  _AcpFree(sent = _AcpDrainSent(client));
  _AcpFeed(client, R"({"jsonrpc":"2.0","id":2,"result":{"sessionId":"now"}})");

  // A first page that says there's more.
  client.ListSessions();
  sent = _AcpDrainSent(client);
  assert(cJSON_GetObjectItemCaseSensitive(_AcpParams(sent[0]), "cursor") == nullptr);
  int id = cJSON_GetObjectItemCaseSensitive(sent[0], "id")->valueint;
  _AcpFree(sent);
  _AcpFeed(client, "{\"jsonrpc\":\"2.0\",\"id\":" + std::to_string(id) +
    R"(,"result":{"sessions":[{"sessionId":"a","cwd":"/work"},{"sessionId":"b","cwd":"/work"}],"nextCursor":"offset:2"}})");
  assert(client.sessions.size() == 2 && client.sessions_next_cursor == "offset:2");

  // The next page: the cursor goes back, and its sessions are added.
  client.ListSessions(true);
  sent = _AcpDrainSent(client);
  assert(_AcpStr(_AcpParams(sent[0]), "cursor") == "offset:2");
  id = cJSON_GetObjectItemCaseSensitive(sent[0], "id")->valueint;
  _AcpFree(sent);
  _AcpFeed(client, "{\"jsonrpc\":\"2.0\",\"id\":" + std::to_string(id) +
    R"(,"result":{"sessions":[{"sessionId":"c","cwd":"/work"}]}})");
  assert(client.sessions.size() == 3 && client.sessions[2].id == "c");
  assert(client.sessions_next_cursor.empty());

  // No more pages: asking does nothing. A fresh list starts over.
  client.ListSessions(true);
  assert(_AcpDrainSent(client).empty());
  client.ListSessions();
  sent = _AcpDrainSent(client);
  id = cJSON_GetObjectItemCaseSensitive(sent[0], "id")->valueint;
  _AcpFree(sent);
  _AcpFeed(client, "{\"jsonrpc\":\"2.0\",\"id\":" + std::to_string(id) +
    R"(,"result":{"sessions":[{"sessionId":"z","cwd":"/work"}]}})");
  assert(client.sessions.size() == 1 && client.sessions[0].id == "z");
}

void test_acp_client_usage()
{
  AcpClient client({}, "/work");
  auto sent = _AcpDrainSent(client);
  _AcpFree(sent);
  _AcpFeed(client, R"({"jsonrpc":"2.0","id":1,"result":{"protocolVersion":1,
    "agentCapabilities":{"loadSession":true}}})");
  _AcpFree(sent = _AcpDrainSent(client));
  _AcpFeed(client, R"({"jsonrpc":"2.0","id":2,"result":{"sessionId":"s"}})");
  assert(!client.usage.Any());

  // 1. usage_update: context and cost; the latest replaces the earlier.
  _AcpFeed(client, R"({"jsonrpc":"2.0","method":"session/update","params":{"sessionId":"s","update":{
    "sessionUpdate":"usage_update","used":1000,"size":200000,"cost":{"amount":0.25,"currency":"USD"}}}})");
  _AcpFeed(client, R"({"jsonrpc":"2.0","method":"session/update","params":{"sessionId":"s","update":{
    "sessionUpdate":"usage_update","used":48200,"size":200000,"cost":{"amount":0.31,"currency":"USD"}}}})");
  assert(client.usage.Any() && client.usage.context_used == 48200 && client.usage.context_size == 200000);
  assert(client.usage.cost == 0.31 && client.usage.currency == "USD");

  // 2. Each turn's token usage adds up; a response without it changes nothing.
  for (int turn = 0; turn < 2; turn++) {
    assert(client.SendPrompt("hi"));
    sent = _AcpDrainSent(client);
    int prompt_id = cJSON_GetObjectItemCaseSensitive(sent[0], "id")->valueint;
    _AcpFree(sent);
    _AcpFeed(client, "{\"jsonrpc\":\"2.0\",\"id\":" + std::to_string(prompt_id) +
                         R"(,"result":{"stopReason":"end_turn","usage":{"inputTokens":100,"outputTokens":20,
      "totalTokens":120,"thoughtTokens":5,"cachedReadTokens":50}}})");
  }
  assert(client.usage.input_tokens == 200 && client.usage.output_tokens == 40);
  assert(client.usage.thought_tokens == 10 && client.usage.cached_tokens == 100);
  assert(client.SendPrompt("again"));
  sent = _AcpDrainSent(client);
  int prompt_id = cJSON_GetObjectItemCaseSensitive(sent[0], "id")->valueint;
  _AcpFree(sent);
  _AcpFeed(client, "{\"jsonrpc\":\"2.0\",\"id\":" + std::to_string(prompt_id) + R"(,"result":{"stopReason":"end_turn"}})");
  assert(client.usage.input_tokens == 200);

  // 3. Loading another session starts from zero; a failed load puts it back.
  assert(client.LoadSession("other"));
  assert(!client.usage.Any());
  sent = _AcpDrainSent(client);
  int load_id = cJSON_GetObjectItemCaseSensitive(sent[0], "id")->valueint;
  _AcpFree(sent);
  _AcpFeed(client, "{\"jsonrpc\":\"2.0\",\"id\":" + std::to_string(load_id) + R"(,"error":{"code":-32002,"message":"Not found"}})");
  assert(client.usage.input_tokens == 200 && client.usage.context_used == 48200);
}

// The id of the one session/prompt among `sent`, or -1.
static int _AcpPromptId(const std::vector<cJSON *> &sent)
{
  int id = -1;
  for (cJSON *msg : sent) {
    if (_AcpMethod(msg) != "session/prompt") continue;
    assert(id == -1);
    id = cJSON_GetObjectItemCaseSensitive(msg, "id")->valueint;
  }
  return id;
}

static std::string _AcpPromptText(cJSON *msg)
{
  return _AcpStr(cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(_AcpParams(msg), "prompt"), 0), "text");
}

void test_acp_prompt_queued_during_turn()
{
  AcpClient client({}, "/work");
  auto sent = _AcpDrainSent(client);
  _AcpFree(sent);
  _AcpFeed(client, R"({"jsonrpc":"2.0","id":1,"result":{"protocolVersion":1}})");
  _AcpFree(sent = _AcpDrainSent(client));
  _AcpFeed(client, R"({"jsonrpc":"2.0","id":2,"result":{"sessionId":"s"}})");

  // 1. A prompt sent mid-turn waits, attachments and all; it isn't sent yet.
  assert(client.SendPrompt("first"));
  sent = _AcpDrainSent(client);
  int first_id = _AcpPromptId(sent);
  _AcpFree(sent);
  AcpAttachment file{"/work/a.txt", 0, 0, RefCnt<const std::string>::Make("a\n"), {}, {}};
  assert(client.SendPrompt("second", {file}));
  assert(client.state == AcpState::PROMPTING);
  assert(client.queued_prompt == "second");
  assert(client.queued_attachments.size() == 1);
  assert(_AcpDrainSent(client).empty());
  size_t users = 0;
  for (const AcpEntry &entry : client.entries) users += entry.kind == AcpEntryKind::USER;
  assert(users == 1); // not in the transcript until it goes

  // 2. Another one joins it; a command isn't merged into it (or it into one).
  assert(client.SendPrompt("and third"));
  assert(client.queued_prompt == "second\n\nand third");
  assert(!client.SendPrompt("/compact"));
  assert(client.queued_prompt == "second\n\nand third");

  // 3. The turn ends: it's sent, once, as the next turn.
  _AcpFeed(client, "{\"jsonrpc\":\"2.0\",\"id\":" + std::to_string(first_id) + R"(,"result":{"stopReason":"end_turn"}})");
  assert(client.queued_prompt.empty() && client.queued_attachments.empty());
  assert(client.state == AcpState::PROMPTING);
  sent = _AcpDrainSent(client);
  assert(sent.size() == 1 && _AcpMethod(sent[0]) == "session/prompt");
  assert(_AcpPromptText(sent[0]) == "second\n\nand third");
  assert(cJSON_GetArraySize(cJSON_GetObjectItemCaseSensitive(_AcpParams(sent[0]), "prompt")) == 2); // the file
  int second_id = _AcpPromptId(sent);
  _AcpFree(sent);
  assert(client.entries.back().kind == AcpEntryKind::USER && client.entries.back().prompt == "second\n\nand third");

  // 4. After a failed turn it still goes.
  assert(client.SendPrompt("after the error"));
  _AcpFeed(client, "{\"jsonrpc\":\"2.0\",\"id\":" + std::to_string(second_id) + R"(,"error":{"code":-32000,"message":"Overloaded"}})");
  sent = _AcpDrainSent(client);
  assert(sent.size() == 1 && _AcpPromptText(sent[0]) == "after the error");
  int third_id = _AcpPromptId(sent);
  _AcpFree(sent);

  // 5. Stop drops what was queued before it: nothing goes after the cancelled turn.
  assert(client.SendPrompt("never sent", {file}));
  client.Cancel();
  assert(client.queued_prompt.empty() && client.queued_attachments.empty());
  sent = _AcpDrainSent(client);
  assert(sent.size() == 1 && _AcpMethod(sent[0]) == "session/cancel");
  _AcpFree(sent);
  // But one queued after Stop, while the agent winds down, is sent when it has.
  assert(client.state == AcpState::PROMPTING);
  assert(client.SendPrompt("after stop"));
  _AcpFeed(client, "{\"jsonrpc\":\"2.0\",\"id\":" + std::to_string(third_id) + R"(,"result":{"stopReason":"cancelled"}})");
  sent = _AcpDrainSent(client);
  assert(sent.size() == 1 && _AcpPromptText(sent[0]) == "after stop");
  int fourth_id = _AcpPromptId(sent);
  _AcpFree(sent);

  // 6. Nothing queued: the turn just ends.
  _AcpFeed(client, "{\"jsonrpc\":\"2.0\",\"id\":" + std::to_string(fourth_id) + R"(,"result":{"stopReason":"end_turn"}})");
  assert(client.state == AcpState::READY);
  assert(_AcpDrainSent(client).empty());
}

void test_acp_unfinished_tool_calls()
{
  AcpClient client({}, "/work");
  auto sent = _AcpDrainSent(client);
  _AcpFree(sent);
  _AcpFeed(client, R"({"jsonrpc":"2.0","id":1,"result":{"protocolVersion":1}})");
  _AcpFree(sent = _AcpDrainSent(client));
  _AcpFeed(client, R"({"jsonrpc":"2.0","id":2,"result":{"sessionId":"s"}})");
  assert(client.UnfinishedToolCalls().empty());

  // A command and a subagent running; the first is still going after the turn ends.
  _AcpFeed(client, R"({"jsonrpc":"2.0","method":"session/update","params":{"sessionId":"s","update":{
    "sessionUpdate":"tool_call","toolCallId":"run","title":"Run tests","kind":"execute","status":"in_progress",
    "rawInput":{"command":"make test"}}}})");
  _AcpFeed(client, R"({"jsonrpc":"2.0","method":"session/update","params":{"sessionId":"s","update":{
    "sessionUpdate":"tool_call","toolCallId":"sub","title":"Explore subagent","kind":"think","status":"pending"}}})");
  _AcpFeed(client, R"({"jsonrpc":"2.0","method":"session/update","params":{"sessionId":"s","update":{
    "sessionUpdate":"tool_call","toolCallId":"read","title":"Read main.cpp","kind":"read","status":"completed"}}})");

  auto running = client.UnfinishedToolCalls();
  assert(running.size() == 2);
  assert(running[0]->id == "run" && running[0]->command == "make test");
  assert(running[1]->id == "sub" && running[1]->status == "pending");
  assert(running[0]->started != std::chrono::steady_clock::time_point{});

  // Finished ones drop out, failed ones too.
  _AcpFeed(client, R"({"jsonrpc":"2.0","method":"session/update","params":{"sessionId":"s","update":{
    "sessionUpdate":"tool_call_update","toolCallId":"run","status":"failed"}}})");
  _AcpFeed(client, R"({"jsonrpc":"2.0","method":"session/update","params":{"sessionId":"s","update":{
    "sessionUpdate":"tool_call_update","toolCallId":"sub","status":"completed"}}})");
  assert(client.UnfinishedToolCalls().empty());
}

void test_acp_client_error_log()
{
  AcpClient client({}, "/work");
  auto sent = _AcpDrainSent(client);
  _AcpFree(sent);
  _AcpFeed(client, R"({"jsonrpc":"2.0","id":1,"result":{"protocolVersion":1}})");
  _AcpFree(sent = _AcpDrainSent(client));
  _AcpFeed(client, R"({"jsonrpc":"2.0","id":2,"result":{"sessionId":"s"}})");
  assert(client.new_errors.empty());

  // A failed prompt is a notice in the transcript and a line in the log.
  assert(client.SendPrompt("hi"));
  sent = _AcpDrainSent(client);
  int prompt_id = cJSON_GetObjectItemCaseSensitive(sent[0], "id")->valueint;
  _AcpFree(sent);
  _AcpFeed(client, "{\"jsonrpc\":\"2.0\",\"id\":" + std::to_string(prompt_id) + R"(,"error":{"code":-32000,"message":"Overloaded"}})");
  assert(client.new_errors.size() == 1);
  assert(client.new_errors[0].find("Overloaded") != std::string::npos);

  // A session that can't open is a failure too.
  AcpClient failing({}, "/work");
  _AcpFree(sent = _AcpDrainSent(failing));
  _AcpFeed(failing, R"({"jsonrpc":"2.0","id":1,"error":{"code":-32000,"message":"No"}})");
  assert(failing.state == AcpState::FAILED);
  assert(failing.new_errors.size() == 1 && failing.new_errors[0] == failing.status);
}

void test_acp_client_stderr()
{
  AcpClient client({}, "/work");
  auto sent = _AcpDrainSent(client);
  _AcpFree(sent);
  JsonRpcShared &shared = *client.rpc->shared;

  // Lines are split across chunks, \r\n is trimmed, long lines are cut.
  shared.PushStderr("warn: one\r\nwarn: tw");
  shared.PushStderr("o\n\n");
  shared.PushStderr(std::string(JsonRpcShared::STDERR_MAX_LINE + 500, 'x') + "\n");
  std::vector<std::string> lines;
  assert(shared.TakeStderr(lines) == 0);
  assert(lines.size() == 3);
  assert(lines[0] == "warn: one" && lines[1] == "warn: two");
  assert(lines[2].size() == JsonRpcShared::STDERR_MAX_LINE + 3 && lines[2].ends_with("..."));

  // Only the newest lines are kept.
  for (UZ i = 0; i < JsonRpcShared::STDERR_MAX_LINES + 5; i++) {
    shared.PushStderr("line " + std::to_string(i) + "\n");
  }
  lines.clear();
  assert(shared.TakeStderr(lines) == 5);
  assert(lines.size() == JsonRpcShared::STDERR_MAX_LINES && lines[0] == "line 5");

  // Routine noise stays out of the error log...
  shared.PushStderr("debug chatter\n");
  client.Update();
  assert(client.new_errors.empty());

  // ...but comes along, marked and ahead of it, when something fails.
  shared.PushStderr("Traceback: boom\n");
  _AcpFeed(client, R"({"jsonrpc":"2.0","id":1,"error":{"code":-32000,"message":"No"}})");
  assert(client.state == AcpState::FAILED);
  assert(client.new_errors.size() == 3);
  assert(client.new_errors[0] == "stderr: debug chatter");
  assert(client.new_errors[1] == "stderr: Traceback: boom");
  assert(client.new_errors[2] == client.status);

  // Once the agent is gone, whatever it still said is reported on its own.
  client.new_errors.clear();
  shared.PushStderr("late words\n");
  client.Update();
  assert(client.new_errors.size() == 1 && client.new_errors[0] == "stderr: late words");
}

void test_acp_node_major_from_line()
{
  assert(AcpNodeMajorFromLine("Node.js v18.19.1") == 18);
  assert(AcpNodeMajorFromLine("Node.js v22.11.0  ") == 22);
  assert(AcpNodeMajorFromLine("Node.js v9") == 9);
  assert(AcpNodeMajorFromLine("Node.js v") == 0);
  assert(AcpNodeMajorFromLine("Node.js vx") == 0);
  assert(AcpNodeMajorFromLine("Node.js v18x") == 0);
  assert(AcpNodeMajorFromLine("    at Node.js v18.19.1") == 0);
  assert(AcpNodeMajorFromLine("SyntaxError: Unexpected token 'with'") == 0);
}

// The Claude Code adapter dying on an old Node (it needs 22): the error says so.
void test_acp_client_old_node_hint()
{
  {
    AcpClient client({}, "/work");
    auto sent = _AcpDrainSent(client);
    _AcpFree(sent);
    client.min_node_major = 22;
    JsonRpcShared &shared = *client.rpc->shared;
    shared.PushStderr("SyntaxError: Unexpected token 'with'\n\nNode.js v18.19.1\n");
    _AcpFeed(client, R"({"jsonrpc":"2.0","id":1,"error":{"code":-32000,"message":"No"}})");
    assert(client.state == AcpState::FAILED);
    // Its stderr (blank lines dropped), the refusal, then the hint.
    assert(client.new_errors.size() == 4);
    assert(client.new_errors[1] == "stderr: Node.js v18.19.1");
    assert(client.new_errors[3] == client.status);
    assert(client.status.find("needs Node.js 22 or newer") != std::string::npos);
    assert(client.status.find("ran on Node.js 18") != std::string::npos);

    // Said once, not again with the agent's later output.
    client.new_errors.clear();
    shared.PushStderr("Node.js v18.19.1\n");
    client.Update();
    assert(client.new_errors.size() == 1 && client.new_errors[0] == "stderr: Node.js v18.19.1");
  }
  // A new enough Node, or an agent with no Node requirement: no hint.
  for (int min_major : {18, 0}) {
    AcpClient client({}, "/work");
    auto sent = _AcpDrainSent(client);
    _AcpFree(sent);
    client.min_node_major = min_major;
    client.rpc->shared->PushStderr("Node.js v18.19.1\n");
    _AcpFeed(client, R"({"jsonrpc":"2.0","id":1,"error":{"code":-32000,"message":"No"}})");
    assert(client.state == AcpState::FAILED);
    assert(client.status.find("Node.js") == std::string::npos);
  }
}

void test_acp_client_chosen_model_reapplied()
{
  AcpClient client({}, "/work");
  auto sent = _AcpDrainSent(client);
  _AcpFree(sent);
  _AcpFeed(client, R"({"jsonrpc":"2.0","id":1,"result":{"protocolVersion":1,
    "agentCapabilities":{"loadSession":true}}})");
  assert(client.can_load_sessions);
  _AcpFree(sent = _AcpDrainSent(client));
  _AcpFeed(client, R"({"jsonrpc":"2.0","id":2,"result":{"sessionId":"s1","configOptions":[
    {"id":"model","name":"Model","category":"model","type":"select","currentValue":"opus",
     "options":[{"value":"opus","name":"Opus"},{"value":"haiku","name":"Haiku"}]}]}})");
  assert(client.state == AcpState::READY);
  assert(client.chosen_model.empty());

  // User selects haiku
  client.SetConfigOption(0, "haiku");
  assert(client.chosen_model == "haiku");
  sent = _AcpDrainSent(client);
  assert(sent.size() == 1 && _AcpMethod(sent[0]) == "session/set_config_option");
  _AcpFree(sent);

  // Loading an old session defaults back to opus, and re-applies haiku
  assert(client.LoadSession("s3"));
  sent = _AcpDrainSent(client);
  assert(sent.size() == 1 && _AcpMethod(sent[0]) == "session/load");
  int load_id = cJSON_GetObjectItemCaseSensitive(sent[0], "id")->valueint;
  _AcpFree(sent);
  _AcpFeed(client, "{\"jsonrpc\":\"2.0\",\"id\":" + std::to_string(load_id) + R"(,"result":{"sessionId":"s3","configOptions":[
    {"id":"model","name":"Model","category":"model","type":"select","currentValue":"opus",
     "options":[{"value":"opus","name":"Opus"},{"value":"haiku","name":"Haiku"}]}]}})");
  assert(client.state == AcpState::READY);
  sent = _AcpDrainSent(client);
  assert(sent.size() == 1 && _AcpMethod(sent[0]) == "session/set_config_option");
  assert(_AcpStr(_AcpParams(sent[0]), "configId") == "model");
  assert(_AcpStr(_AcpParams(sent[0]), "value") == "haiku");
  _AcpFree(sent);

  // A fresh client started with chosen_model re-applies it on session/new
  AcpClient client2({}, "/work");
  client2.chosen_model = "haiku";
  sent = _AcpDrainSent(client2);
  _AcpFree(sent);
  _AcpFeed(client2, R"({"jsonrpc":"2.0","id":1,"result":{"protocolVersion":1}})");
  sent = _AcpDrainSent(client2);
  assert(sent.size() == 1 && _AcpMethod(sent[0]) == "session/new");
  int new_id = cJSON_GetObjectItemCaseSensitive(sent[0], "id")->valueint;
  _AcpFree(sent);
  _AcpFeed(client2, "{\"jsonrpc\":\"2.0\",\"id\":" + std::to_string(new_id) + R"(,"result":{"sessionId":"s4","configOptions":[
    {"id":"model","name":"Model","category":"model","type":"select","currentValue":"opus",
     "options":[{"value":"opus","name":"Opus"},{"value":"haiku","name":"Haiku"}]}]}})");
  assert(client2.state == AcpState::READY);
  sent = _AcpDrainSent(client2);
  assert(sent.size() == 1 && _AcpMethod(sent[0]) == "session/set_config_option");
  assert(_AcpStr(_AcpParams(sent[0]), "configId") == "model");
  assert(_AcpStr(_AcpParams(sent[0]), "value") == "haiku");
  _AcpFree(sent);

  // Other picks (mode here) that the user made in an earlier session are re-applied to a new one.
  AcpClient client3({}, "/work");
  client3.wanted_options["mode"] = "plan";
  sent = _AcpDrainSent(client3);
  _AcpFree(sent);
  _AcpFeed(client3, R"({"jsonrpc":"2.0","id":1,"result":{"protocolVersion":1}})");
  sent = _AcpDrainSent(client3);
  new_id = cJSON_GetObjectItemCaseSensitive(sent[0], "id")->valueint;
  _AcpFree(sent);
  _AcpFeed(client3, "{\"jsonrpc\":\"2.0\",\"id\":" + std::to_string(new_id) + R"(,"result":{"sessionId":"s5","configOptions":[
    {"id":"mode","name":"Mode","category":"mode","type":"select","currentValue":"default",
     "options":[{"value":"default","name":"Default"},{"value":"plan","name":"Plan"}]}]}})");
  sent = _AcpDrainSent(client3);
  assert(sent.size() == 1 && _AcpMethod(sent[0]) == "session/set_config_option");
  assert(_AcpStr(_AcpParams(sent[0]), "configId") == "mode");
  assert(_AcpStr(_AcpParams(sent[0]), "value") == "plan");
  _AcpFree(sent);
}

REGISTER_TEST(test_acp_client_stderr);
REGISTER_TEST(test_acp_node_major_from_line);
REGISTER_TEST(test_acp_client_old_node_hint);
REGISTER_TEST(test_acp_client_error_log);
REGISTER_TEST(test_acp_client_usage);
REGISTER_TEST(test_acp_client_session);
REGISTER_TEST(test_acp_session_pages);
REGISTER_TEST(test_acp_image_attachments);
REGISTER_TEST(test_acp_prompt_attachments);
REGISTER_TEST(test_acp_tool_command);
REGISTER_TEST(test_acp_client_sessions);
REGISTER_TEST(test_acp_slash_commands);
REGISTER_TEST(test_acp_apply_diffs);
REGISTER_TEST(test_acp_client_edit_review);
REGISTER_TEST(test_acp_client_auth_failure);
REGISTER_TEST(test_acp_client_older_models_api);
REGISTER_TEST(test_acp_client_rewind);
REGISTER_TEST(test_acp_client_permission_rules);
REGISTER_TEST(test_acp_client_older_modes_api);
REGISTER_TEST(test_acp_unfinished_tool_calls);
REGISTER_TEST(test_acp_prompt_queued_during_turn);
REGISTER_TEST(test_acp_client_chosen_model_reapplied);


// ---- Request timeouts, against fake_acp_agent.py --hang. The deadlines are on
// the test's clock, so a slow machine only makes the waits for real answers
// longer.

static bool _AcpPumpUntil(AcpClient &client, const std::function<bool()> &done)
{
  for (int i = 0; i < 2000 && !done(); i++) {
    client.Update();
    SDL_Delay(5);
  }
  return done();
}

static std::vector<std::string> _FakeAgent(const char *hang)
{
  if (std::system("python3 --version > /dev/null 2>&1") != 0) TestSkip("no python3 for the fake agent");
  std::string script = (std::filesystem::path(__FILE__).parent_path() / "fake_acp_agent.py").string();
  return {"python3", "-I", script, "--hang", hang};
}

void test_acp_hung_request_times_out()
{
  assert(AcpRequestTimeoutMs("session/prompt") == 0);
  assert(AcpRequestTimeoutMs("session/new") > AcpRequestTimeoutMs("session/list"));

  std::string dir = std::filesystem::temp_directory_path().string();
  {
    // A session that never opens: the panel fails with why, instead of
    // showing it opening forever.
    AcpClient client(_FakeAgent("session/new"), dir);
    U64 now = SDL_GetTicks();
    client.rpc->clock = [&now] { return now; };
    assert(_AcpPumpUntil(client, [&] { return client.state == AcpState::CREATING_SESSION; }));
    now += AcpRequestTimeoutMs("session/new") - 1;
    client.Update();
    assert(client.state == AcpState::CREATING_SESSION);
    now += 1;
    client.Update();
    assert(client.state == AcpState::FAILED);
    assert(client.status == "Couldn't open a session: No answer to session/new within 5 min");
    assert(client.rpc->ids.empty());
  }
  {
    // A turn has no deadline: it may run as long as the agent works.
    AcpClient client(_FakeAgent("session/prompt"), dir);
    U64 now = SDL_GetTicks();
    client.rpc->clock = [&now] { return now; };
    assert(_AcpPumpUntil(client, [&] { return client.state == AcpState::READY; }));
    assert(client.SendPrompt("hello"));
    assert(client.state == AcpState::PROMPTING);
    now += 24ull * 3'600'000;
    client.Update();
    assert(client.state == AcpState::PROMPTING);
    assert(client.rpc->ids.size() == 1 && client.rpc->ids[0].method == "session/prompt");
  }
}
REGISTER_TEST(test_acp_hung_request_times_out);
