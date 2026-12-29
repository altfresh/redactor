#include "test_common.hpp"
#include "Redactor/ClaudeBridge.hpp"
#include "test_app.hpp"
#include "Basics/FS.hpp"
#include "Basics/MainInbox.hpp"
#include "cJSON.h"
#include "test_raw_ws.hpp"
#include <cassert>
#include <string>
#include <vector>
#include <filesystem>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <mutex>
#include <thread>
#if !defined(REDACTOR_WEB)
#include <ixwebsocket/IXWebSocket.h>
#endif

void test_claude_bridge()
{
  MainInbox inbox;
  ClaudeBridge bridge(&inbox);
  bridge.workspace_dir = "/Users/test/project";

  // 1. Test initialize method
  std::string init_req = "{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"initialize\",\"params\":{}}";
  std::string init_resp = bridge.HandleJsonRpc(init_req);
  cJSON *init_json = cJSON_Parse(init_resp.c_str());
  assert(init_json != nullptr);
  cJSON *init_res = cJSON_GetObjectItem(init_json, "result");
  assert(init_res != nullptr);
  cJSON *sinfo = cJSON_GetObjectItem(init_res, "serverInfo");
  assert(sinfo != nullptr);
  assert(std::string(cJSON_GetObjectItem(sinfo, "name")->valuestring) == "Redactor");
  cJSON_Delete(init_json);

  // 2. Test tools/list method
  std::string list_req = "{\"jsonrpc\":\"2.0\",\"id\":2,\"method\":\"tools/list\"}";
  std::string list_resp = bridge.HandleJsonRpc(list_req);
  cJSON *list_json = cJSON_Parse(list_resp.c_str());
  assert(list_json != nullptr);
  cJSON *list_res = cJSON_GetObjectItem(list_json, "result");
  assert(list_res != nullptr);
  cJSON *tools_arr = cJSON_GetObjectItem(list_res, "tools");
  assert(tools_arr != nullptr && cJSON_IsArray(tools_arr));
  assert(cJSON_GetArraySize(tools_arr) == 16);
  cJSON_Delete(list_json);

  // 3. Test tools/call: getWorkspaceFolders
  std::string ws_req = "{\"jsonrpc\":\"2.0\",\"id\":3,\"method\":\"tools/call\",\"params\":{\"name\":\"getWorkspaceFolders\",\"arguments\":{}}}";
  std::string ws_resp = bridge.HandleJsonRpc(ws_req);
  cJSON *ws_json = cJSON_Parse(ws_resp.c_str());
  assert(ws_json != nullptr);
  cJSON *ws_res = cJSON_GetObjectItem(ws_json, "result");
  assert(ws_res != nullptr);
  cJSON *content_arr = cJSON_GetObjectItem(ws_res, "content");
  assert(content_arr != nullptr && cJSON_GetArraySize(content_arr) > 0);
  std::string ws_text = cJSON_GetObjectItem(cJSON_GetArrayItem(content_arr, 0), "text")->valuestring;
  cJSON *ws_payload = cJSON_Parse(ws_text.c_str());
  assert(ws_payload != nullptr);
  cJSON *folders = cJSON_GetObjectItem(ws_payload, "workspaceFolders");
  assert(folders != nullptr && cJSON_GetArraySize(folders) > 0);
  assert(std::string(cJSON_GetArrayItem(folders, 0)->valuestring) == "/Users/test/project");
  cJSON_Delete(ws_payload);
  cJSON_Delete(ws_json);

  // 4. Test tools/call: getCurrentSelection with no editor
  std::string sel_req = "{\"jsonrpc\":\"2.0\",\"id\":4,\"method\":\"tools/call\",\"params\":{\"name\":\"getCurrentSelection\",\"arguments\":{}}}";
  std::string sel_resp = bridge.HandleJsonRpc(sel_req);
  cJSON *sel_json = cJSON_Parse(sel_resp.c_str());
  assert(sel_json != nullptr);
  cJSON *sel_res = cJSON_GetObjectItem(sel_json, "result");
  assert(sel_res != nullptr);
  cJSON_Delete(sel_json);

  // 4b. getDiagnostics with no delegate must still be the array shape the CLI parses
  std::string diag_req = "{\"jsonrpc\":\"2.0\",\"id\":6,\"method\":\"tools/call\",\"params\":{\"name\":\"getDiagnostics\",\"arguments\":{\"uri\":\"file:///tmp/x.cpp\"}}}";
  cJSON *diag_json = cJSON_Parse(bridge.HandleJsonRpc(diag_req).c_str());
  assert(diag_json != nullptr);
  cJSON *diag_content = cJSON_GetObjectItem(cJSON_GetObjectItem(diag_json, "result"), "content");
  cJSON *diag_payload = cJSON_Parse(cJSON_GetObjectItem(cJSON_GetArrayItem(diag_content, 0), "text")->valuestring);
  assert(diag_payload != nullptr && cJSON_IsArray(diag_payload));
  cJSON_Delete(diag_payload);
  cJSON_Delete(diag_json);

  // 4c. Selection payload uses the field names the CLI's selection_changed schema reads
  cJSON *sel_payload = ClaudeBridge::SelectionToJson("/tmp/foo.cpp", 2, 3, 4, 5, "abc");
  assert(std::string(cJSON_GetObjectItem(sel_payload, "filePath")->valuestring) == "/tmp/foo.cpp");
  assert(std::string(cJSON_GetObjectItem(sel_payload, "text")->valuestring) == "abc");
  cJSON *sel_obj = cJSON_GetObjectItem(sel_payload, "selection");
  assert(cJSON_GetObjectItem(cJSON_GetObjectItem(sel_obj, "start"), "character")->valueint == 3);
  assert(cJSON_GetObjectItem(cJSON_GetObjectItem(sel_obj, "end"), "line")->valueint == 4);
  assert(cJSON_IsFalse(cJSON_GetObjectItem(sel_obj, "isEmpty")));
  cJSON_Delete(sel_payload);

  // 4d. openDiff answers later, through send_later, once the delegate replies
  {
    std::string got_old, got_new, got_contents, got_tab;
    ClaudeToolReply pending_reply;
    bridge.delegates.openDiff = [&](const std::string &old_path, const std::string &new_path,
                                    const std::string &contents, const std::string &tab_name,
                                    ClaudeToolReply reply) {
      got_old = old_path; got_new = new_path; got_contents = contents; got_tab = tab_name;
      pending_reply = reply;
    };
    std::vector<std::string> sent;
    auto send_later = [&](const std::string &msg) { sent.push_back(msg); };

    std::string diff_req = "{\"jsonrpc\":\"2.0\",\"id\":\"d1\",\"method\":\"tools/call\",\"params\":{\"name\":\"openDiff\",\"arguments\":"
                           "{\"old_file_path\":\"/tmp/a.txt\",\"new_file_path\":\"/tmp/a.txt\",\"new_file_contents\":\"hi\\n\",\"tab_name\":\"tab-1\"}}}";
    assert(bridge.HandleJsonRpc(diff_req, send_later).empty()); // nothing until the user decides
    assert(got_old == "/tmp/a.txt" && got_new == "/tmp/a.txt" && got_contents == "hi\n" && got_tab == "tab-1");
    assert(sent.empty() && pending_reply);

    pending_reply({"FILE_SAVED", "hi\n"});
    assert(sent.size() == 1);
    cJSON *reply_json = cJSON_Parse(sent[0].c_str());
    assert(reply_json != nullptr);
    assert(std::string(cJSON_GetObjectItem(reply_json, "id")->valuestring) == "d1");
    cJSON *reply_content = cJSON_GetObjectItem(cJSON_GetObjectItem(reply_json, "result"), "content");
    assert(cJSON_GetArraySize(reply_content) == 2);
    assert(std::string(cJSON_GetObjectItem(cJSON_GetArrayItem(reply_content, 0), "text")->valuestring) == "FILE_SAVED");
    assert(std::string(cJSON_GetObjectItem(cJSON_GetArrayItem(reply_content, 1), "text")->valuestring) == "hi\n");
    cJSON_Delete(reply_json);

    // Without a way to answer later it is rejected right away
    cJSON *now_json = cJSON_Parse(bridge.HandleJsonRpc(diff_req).c_str());
    cJSON *now_content = cJSON_GetObjectItem(cJSON_GetObjectItem(now_json, "result"), "content");
    assert(std::string(cJSON_GetObjectItem(cJSON_GetArrayItem(now_content, 0), "text")->valuestring) == "DIFF_REJECTED");
    cJSON_Delete(now_json);
    bridge.delegates.openDiff = nullptr;

    std::string close_req = "{\"jsonrpc\":\"2.0\",\"id\":7,\"method\":\"tools/call\",\"params\":{\"name\":\"close_tab\",\"arguments\":{\"tab_name\":\"tab-1\"}}}";
    cJSON *close_json = cJSON_Parse(bridge.HandleJsonRpc(close_req).c_str());
    cJSON *close_content = cJSON_GetObjectItem(cJSON_GetObjectItem(close_json, "result"), "content");
    assert(std::string(cJSON_GetObjectItem(cJSON_GetArrayItem(close_content, 0), "text")->valuestring) == "TAB_CLOSED");
    cJSON_Delete(close_json);
  }

  // 5. Test error handling on unknown method and bad JSON
  std::string unknown_req = "{\"jsonrpc\":\"2.0\",\"id\":5,\"method\":\"nonexistent/method\"}";
  std::string unknown_resp = bridge.HandleJsonRpc(unknown_req);
  cJSON *err_json = cJSON_Parse(unknown_resp.c_str());
  assert(err_json != nullptr);
  assert(cJSON_GetObjectItem(err_json, "error") != nullptr);
  assert(cJSON_GetObjectItem(cJSON_GetObjectItem(err_json, "error"), "code")->valueint == -32601);
  cJSON_Delete(err_json);

  std::string bad_json_resp = bridge.HandleJsonRpc("invalid json string");
  cJSON *bad_json = cJSON_Parse(bad_json_resp.c_str());
  assert(bad_json != nullptr);
  assert(cJSON_GetObjectItem(bad_json, "error") != nullptr);
  assert(cJSON_GetObjectItem(cJSON_GetObjectItem(bad_json, "error"), "code")->valueint == -32700);
  cJSON_Delete(bad_json);

  // 6. Test lifecycle and lockfile creation/cleanup
  bool start_ok = bridge.Start("/Users/test/project");
  assert(start_ok);
  assert(bridge.running);
  assert(bridge.port > 0);
  assert(!bridge.token.empty());

  if (!bridge.lockfile_path.empty()) {
    assert(std::filesystem::exists(bridge.lockfile_path));
    auto lock_content = FS::ReadRawFileString(bridge.lockfile_path);
    assert(lock_content.has_value());
    cJSON *lf_json = cJSON_Parse(lock_content->c_str());
    assert(lf_json != nullptr);
    assert(cJSON_GetObjectItem(lf_json, "port")->valueint == bridge.port);
    assert(std::string(cJSON_GetObjectItem(lf_json, "ideName")->valuestring) == "Redactor");
    assert(std::string(cJSON_GetObjectItem(lf_json, "transport")->valuestring) == "ws");
    assert(cJSON_GetObjectItem(lf_json, "pid")->valueint > 0);
    assert(std::string(cJSON_GetObjectItem(lf_json, "authToken")->valuestring) == bridge.token);
    cJSON_Delete(lf_json);
  }

  // 7. Test selection_changed push dedup bookkeeping. No client is attached in this
  // test, so the notification itself is a no-op, but the dedup state must still track
  // the last-sent selection so a redundant call (same cursor position) is skipped.
  assert(!bridge.has_last_selection);
  bridge.NotifySelectionChanged("/tmp/foo.cpp", 1, 0, 1, 0, "");
  assert(bridge.has_last_selection);
  assert(bridge.last_selection_file == "/tmp/foo.cpp");
  assert(bridge.last_selection_start_line == 1);

  bridge.NotifySelectionChanged("/tmp/foo.cpp", 1, 0, 1, 0, ""); // redundant, should be a no-op
  assert(bridge.last_selection_start_line == 1);

  bridge.NotifySelectionChanged("/tmp/foo.cpp", 2, 3, 2, 3, "x");
  assert(bridge.last_selection_start_line == 2);
  assert(bridge.last_selection_start_col == 3);

  std::string saved_lockfile = bridge.lockfile_path;
  bridge.Stop();
  assert(!bridge.running);
  assert(!bridge.has_last_selection);
  if (!saved_lockfile.empty()) {
    assert(!std::filesystem::exists(saved_lockfile));
  }
}
REGISTER_TEST(test_claude_bridge);

// getPullRequests and planPrMerge answer later, and nothing here can merge.
void test_claude_bridge_pull_request_tools()
{
  ClaudeBridge bridge;
  std::string tools = bridge.HandleJsonRpc("{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"tools/list\"}");
  cJSON *list = cJSON_Parse(tools.c_str());
  cJSON *arr = cJSON_GetObjectItem(cJSON_GetObjectItem(list, "result"), "tools");
  bool has_get = false, has_plan = false;
  cJSON *tool;
  cJSON_ArrayForEach(tool, arr) {
    std::string name = cJSON_GetObjectItem(tool, "name")->valuestring;
    has_get |= name == "getPullRequests";
    has_plan |= name == "planPrMerge";
    // the one tool that mentions merging only plans it
    std::string lower = name;
    for (char &c : lower) c = (char)tolower((unsigned char)c);
    if (lower.find("merge") != std::string::npos) assert(name == "planPrMerge");
  }
  assert(has_get && has_plan);
  cJSON_Delete(list);

  std::string call = "{\"jsonrpc\":\"2.0\",\"id\":7,\"method\":\"tools/call\",\"params\":{\"name\":\"getPullRequests\",\"arguments\":{}}}";

  // no delegate, or no way to answer later: an answer that says so, now
  std::string now = bridge.HandleJsonRpc(call);
  assert(now.find("not available") != std::string::npos);

  std::vector<ClaudeToolReply> replies;
  bridge.delegates.getPullRequests = [&](ClaudeToolReply reply) { replies.push_back(reply); };
  std::vector<int> planned;
  bridge.delegates.planPrMerge = [&](int upto, ClaudeToolReply reply) { planned.push_back(upto); replies.push_back(reply); };

  std::vector<std::string> sent;
  auto send_later = [&](const std::string &msg) { sent.push_back(msg); };
  // deferred: nothing now, the reply later carries the request's id
  assert(bridge.HandleJsonRpc(call, send_later).empty());
  assert(sent.empty() && replies.size() == 1);
  replies[0]({"{\"success\":true}"});
  assert(sent.size() == 1 && sent[0].find("\"id\":7") != std::string::npos && sent[0].find("success") != std::string::npos);

  std::string plan_call = "{\"jsonrpc\":\"2.0\",\"id\":8,\"method\":\"tools/call\",\"params\":{\"name\":\"planPrMerge\",\"arguments\":{\"pr\":12}}}";
  assert(bridge.HandleJsonRpc(plan_call, send_later).empty());
  assert(planned == std::vector<int>{12});
  // a plan needs the PR it goes up to
  std::string bad = bridge.HandleJsonRpc("{\"jsonrpc\":\"2.0\",\"id\":9,\"method\":\"tools/call\",\"params\":{\"name\":\"planPrMerge\",\"arguments\":{}}}", send_later);
  assert(bad.find("required") != std::string::npos && planned.size() == 1);
}
REGISTER_TEST(test_claude_bridge_pull_request_tools);

#if !defined(REDACTOR_WEB)
// Stop with a client still connected: stopping the server joins the
// connection threads, and a closing connection's callback takes the bridge's
// lock, so Stop must not hold it then (it used to hang here).
void test_claude_bridge_stop_with_client_connected()
{
  MainInbox inbox;
  ClaudeBridge bridge(&inbox);
  assert(bridge.Start(std::filesystem::temp_directory_path().string(), 0));

  ix::WebSocket client;
  client.setUrl("ws://127.0.0.1:" + std::to_string(bridge.port));
  client.setExtraHeaders({{"x-claude-code-ide-authorization", bridge.token}});
  client.disableAutomaticReconnection();
  client.setOnMessageCallback([](const ix::WebSocketMessagePtr &) {});
  client.start();
  for (int i = 0; i < 250 && !bridge.HasClient(); i++) {
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
  }
  assert(bridge.HasClient());

  std::atomic<bool> stopped{false};
  std::thread stopper([&] {
    bridge.Stop();
    stopped.store(true);
  });
  for (int i = 0; i < 250 && !stopped.load(); i++) {
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
  }
  if (!stopped.load()) {
    printf("ClaudeBridge::Stop hung with a client connected\n");
    std::_Exit(1); // the stopper can't be joined
  }
  stopper.join();
  assert(!bridge.running && !bridge.HasClient());
  client.stop();
}
REGISTER_TEST(test_claude_bridge_stop_with_client_connected);

// Only a client with the lockfile's token gets in: no auth header (what a
// browser page would send) and a wrong token are both closed with 4001.
void test_claude_bridge_rejects_missing_or_wrong_token()
{
  MainInbox inbox;
  ClaudeBridge bridge(&inbox);
  assert(bridge.Start(std::filesystem::temp_directory_path().string(), 0));

  auto try_connect = [&](const ix::WebSocketHttpHeaders &headers) -> int {
    ix::WebSocket client;
    std::atomic<int> close_code{-1};
    client.setUrl("ws://127.0.0.1:" + std::to_string(bridge.port));
    client.setExtraHeaders(headers);
    client.disableAutomaticReconnection();
    client.setOnMessageCallback([&](const ix::WebSocketMessagePtr &msg) {
      if (msg->type == ix::WebSocketMessageType::Close) close_code.store(msg->closeInfo.code);
    });
    client.start();
    for (int i = 0; i < 250 && close_code.load() == -1; i++) {
      std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    client.stop();
    return close_code.load();
  };

  assert(try_connect({}) == 4001);
  assert(!bridge.HasClient());
  assert(try_connect({{"x-claude-code-ide-authorization", bridge.token + "x"}}) == 4001);
  assert(!bridge.HasClient());

  bridge.Stop();
}
REGISTER_TEST(test_claude_bridge_rejects_missing_or_wrong_token);
#endif

#if !defined(REDACTOR_WEB)
// A Claude Code stand-in: connects to `bridge` with its token and keeps the
// text messages it receives.
struct TestClaudeClient
{
  ix::WebSocket ws;
  std::mutex mtx;
  std::vector<std::string> received;
  std::atomic<bool> open{false};

  bool Connect(ClaudeBridge &bridge)
  {
    ws.setUrl("ws://127.0.0.1:" + std::to_string(bridge.port));
    ws.setExtraHeaders({{"x-claude-code-ide-authorization", bridge.token}});
    ws.disableAutomaticReconnection();
    ws.setOnMessageCallback([this](const ix::WebSocketMessagePtr &msg) {
      if (msg->type == ix::WebSocketMessageType::Open) open.store(true);
      if (msg->type != ix::WebSocketMessageType::Message) return;
      std::lock_guard<std::mutex> lock(mtx);
      received.push_back(msg->str);
    });
    ws.start();
    for (int i = 0; i < 250 && !(open.load() && bridge.HasClient()); i++) {
      std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    return open.load() && bridge.HasClient();
  }
  size_t Count()
  {
    std::lock_guard<std::mutex> lock(mtx);
    return received.size();
  }
  ~TestClaudeClient() { ws.stop(); }
};

static bool WaitFor(const std::function<bool()> &done, int ms = 5000)
{
  for (int i = 0; i < ms / 10; i++) {
    if (done()) return true;
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
  return done();
}

static const char *WORKSPACE_FOLDERS_CALL =
    "{\"jsonrpc\":\"2.0\",\"id\":7,\"method\":\"tools/call\",\"params\":{\"name\":\"getWorkspaceFolders\",\"arguments\":{}}}";

// A client's message waits in the MainInbox, and is handled (its tool run, its
// answer sent) on the main thread when that is drained, not on ix's thread.
void test_claude_bridge_messages_handled_at_main_inbox_drain()
{
  MainInbox inbox;
  ClaudeBridge bridge(&inbox);
  std::atomic<int> calls{0};
  std::atomic<bool> on_main{false};
  bridge.delegates.getWorkspaceFolders = [&]() -> std::string {
    calls++;
    on_main.store(inbox.IsMainThread());
    return "{\"workspaceFolders\":[]}";
  };
  assert(bridge.Start(std::filesystem::temp_directory_path().string(), 0));
  {
    TestClaudeClient client;
    assert(client.Connect(bridge));
    client.ws.sendText(WORKSPACE_FOLDERS_CALL);
    assert(WaitFor([&] { return inbox.Pending() == 1; }));
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    assert(calls == 0 && client.Count() == 0); // not before the drain

    assert(inbox.Drain() == 1);
    assert(calls == 1 && on_main.load());
    assert(WaitFor([&] { return client.Count() == 1; }));
    std::lock_guard<std::mutex> lock(client.mtx);
    assert(client.received[0].find("\"id\":7") != std::string::npos);
  }
  bridge.Stop();
}
REGISTER_TEST(test_claude_bridge_messages_handled_at_main_inbox_drain);

#ifndef _WIN32
// Frames pipelined with a rejected handshake (no auth header, or a wrong
// token) never reach the main inbox, so no tool runs; the same frame with
// the right token does.
void test_claude_bridge_preauth_frames_ignored()
{
  MainInbox inbox;
  ClaudeBridge bridge(&inbox);
  std::atomic<int> calls{0};
  bridge.delegates.getWorkspaceFolders = [&]() -> std::string {
    calls++;
    return "{\"workspaceFolders\":[]}";
  };
  assert(bridge.Start(std::filesystem::temp_directory_path().string(), 0));

  std::string frame = ClientFrame(0x1, WORKSPACE_FOLDERS_CALL);
  SendPipelined(bridge.port, "/", {}, frame + frame);
  SendPipelined(bridge.port, "/", {{"x-claude-code-ide-authorization", bridge.token + "x"}}, frame + frame);
  std::this_thread::sleep_for(std::chrono::milliseconds(200));
  assert(inbox.Pending() == 0);
  inbox.Drain();
  assert(calls == 0);

  SendPipelined(bridge.port, "/", {{"x-claude-code-ide-authorization", bridge.token}}, frame);
  assert(WaitFor([&] { return inbox.Pending() == 1; }));
  inbox.Drain();
  assert(calls == 1);

  bridge.Stop();
}
REGISTER_TEST(test_claude_bridge_preauth_frames_ignored);
#endif

// What a client sent before Stop is never handled: not after Stop, and not by
// the bridge once it's started again.
void test_claude_bridge_messages_before_stop_dropped()
{
  MainInbox inbox;
  ClaudeBridge bridge(&inbox);
  std::atomic<int> calls{0};
  bridge.delegates.getWorkspaceFolders = [&]() -> std::string {
    calls++;
    return "{\"workspaceFolders\":[]}";
  };
  std::string dir = std::filesystem::temp_directory_path().string();
  assert(bridge.Start(dir, 0));
  {
    TestClaudeClient client;
    assert(client.Connect(bridge));
    client.ws.sendText(WORKSPACE_FOLDERS_CALL);
    assert(WaitFor([&] { return inbox.Pending() == 1; }));
    bridge.Stop();
    inbox.Drain();
    assert(calls == 0);
  }
  // Again, with a restart between the post and the drain.
  assert(bridge.Start(dir, 0));
  {
    TestClaudeClient client;
    assert(client.Connect(bridge));
    client.ws.sendText(WORKSPACE_FOLDERS_CALL);
    assert(WaitFor([&] { return inbox.Pending() >= 1; }));
    bridge.Stop();
    assert(bridge.Start(dir, 0));
    inbox.Drain();
    assert(calls == 0);

    // The new session's messages do get handled.
    TestClaudeClient fresh;
    assert(fresh.Connect(bridge));
    fresh.ws.sendText(WORKSPACE_FOLDERS_CALL);
    assert(WaitFor([&] { return inbox.Pending() == 1; }));
    assert(inbox.Drain() == 1 && calls == 1);
  }
  bridge.Stop();
}
REGISTER_TEST(test_claude_bridge_messages_before_stop_dropped);

// The selection_changed pushes `client` got so far: each one's filePath.
static std::vector<std::string> SelectionPushes(TestClaudeClient &client)
{
  std::vector<std::string> files;
  std::lock_guard<std::mutex> lock(client.mtx);
  for (const std::string &raw : client.received) {
    cJSON *msg = cJSON_Parse(raw.c_str());
    cJSON *method = msg ? cJSON_GetObjectItem(msg, "method") : nullptr;
    if (method && cJSON_IsString(method) && std::string(method->valuestring) == "selection_changed") {
      cJSON *path = cJSON_GetObjectItem(cJSON_GetObjectItem(msg, "params"), "filePath");
      files.push_back(path && cJSON_IsString(path) ? path->valuestring : "");
    }
    cJSON_Delete(msg);
  }
  return files;
}

static bool EndsWith(const std::string &s, const std::string &tail)
{
  return s.size() >= tail.size() && s.compare(s.size() - tail.size(), tail.size(), tail) == 0;
}

// With two windows each showing a file, Claude Code hears the focused one's
// selection, once, not the two taking turns every frame.
void test_app_claude_selection_from_focused_window_only()
{
  TestApp t({{"a.txt", "alpha\n"}, {"b.txt", "beta\n"}}, "a.txt");
  RedactorWindow *second = t.app->CreateWindow("second", 800, 600);
  t.Frames(2);
  OpenFile(*second, (t.workspace / "b.txt").string());
  t.Frames(2);
  assert(GetClaudeSelectionInfo(t.Window(0)).has_file && GetClaudeSelectionInfo(*second).has_file);

  auto focus = [&](size_t index) {
    SDL_Event e{};
    e.type = SDL_EVENT_WINDOW_FOCUS_GAINED;
    e.window.windowID = t.WindowID(index);
    t.Send(e);
  };
  focus(0);
  // The bridge is off by default (claude_bridge in the config): start it.
  assert(t.app->claude_bridge.Start(t.workspace.string(), 0));
  TestClaudeClient client;
  assert(client.Connect(t.app->claude_bridge));
  t.Frames(10);
  WaitFor([&] { return SelectionPushes(client).size() >= 2; }, 300);
  std::vector<std::string> pushes = SelectionPushes(client);
  if (pushes.size() != 1) printf("selection_changed pushes: %zu\n", pushes.size());
  assert(pushes.size() == 1 && EndsWith(pushes[0], "a.txt"));

  focus(1);
  t.Frames(10);
  WaitFor([&] { return SelectionPushes(client).size() >= 3; }, 300);
  pushes = SelectionPushes(client);
  assert(pushes.size() == 2 && EndsWith(pushes[1], "b.txt"));
}
REGISTER_TEST(test_app_claude_selection_from_focused_window_only);

// The workspace Claude Code is told about (lock file, getWorkspaceFolders,
// the PR tools' cwd) is the open project, not where the app was started from.
void test_app_claude_workspace_is_project_root()
{
  TestApp::UserConfig("claude_bridge = true");
  TestApp t({{"a.txt", "alpha\n"}}, "a.txt");
  t.Frames(2);
  ClaudeBridge &bridge = t.app->claude_bridge;
  assert(bridge.running);
  if (bridge.workspace_dir != t.workspace.string()) printf("workspace_dir: %s\n", bridge.workspace_dir.c_str());
  assert(bridge.workspace_dir == t.workspace.string());
  assert(!bridge.lockfile_path.empty());
  cJSON *lock = cJSON_Parse(TestApp::ReadFile(bridge.lockfile_path).c_str());
  assert(lock);
  cJSON *folders = cJSON_GetObjectItem(lock, "workspaceFolders");
  assert(folders && cJSON_GetArraySize(folders) == 1);
  assert(std::string(cJSON_GetArrayItem(folders, 0)->valuestring) == t.workspace.string());
  assert(std::string(cJSON_GetObjectItem(lock, "authToken")->valuestring) == bridge.token);
  cJSON_Delete(lock);
}
REGISTER_TEST(test_app_claude_workspace_is_project_root);
#endif
