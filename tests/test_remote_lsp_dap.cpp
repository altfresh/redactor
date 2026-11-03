#include "test_common.hpp"
#include "Services/RemoteClient.hpp"
#include "Redactor/RedactorServer.hpp"
#include "DAP/DapService.hpp"
#include "LSP/JsonWriter.hpp"
#include <atomic>
#include <cassert>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <thread>
#if !defined(REDACTOR_WEB)
#include <ixwebsocket/IXWebSocketServer.h>
#include <ixwebsocket/IXGetFreePort.h>
#endif

void test_remote_lsp_dap_helpers()
{
  namespace fs = std::filesystem;
  fs::path root = fs::temp_directory_path() / "test_remote_lsp_dap_helpers";
  fs::remove_all(root);
  fs::create_directories(root);
  std::ofstream(root / "main.cpp") << "int main() { return 0; }\n";

  RedactorServer server;
  server.workspace_dir = fs::weakly_canonical(root).string();

  RemoteClient client;
  client.SetDirectDispatcher(
    [&server](const std::string &raw, const std::string &cid) { return server.HandleJsonRpc(raw, cid); },
    "test-cid",
    [&server](const std::string &raw) { return server.HandleBinary(raw); });
  assert(client.IsConnected());

  // Binary write goes through the 0x02 frame, and escapes are rejected.
  std::string payload("bin\0data", 8);
  assert(client.FsWriteFileBinary("blob.bin", std::span<const U8>((const U8*)payload.data(), payload.size())));
  auto back = client.FsReadFileString("blob.bin");
  assert(back && *back == payload);
  assert(!client.FsWriteFileBinary("../escape.bin", std::span<const U8>((const U8*)payload.data(), payload.size())));

  // LSP helpers: whether or not a language server is installed, they must
  // not crash, and an unknown session yields an error rather than a result.
  auto hover = client.LspHover("nope", 0, 0);
  assert(hover && hover->root && cJSON_GetObjectItem(hover->root, "error"));
  auto def = client.LspDefinition("nope", 0, 0);
  assert(def && def->root && cJSON_GetObjectItem(def->root, "error"));
  auto ren = client.LspRename("nope", 0, 0, "x");
  assert(ren && ren->root && cJSON_GetObjectItem(ren->root, "error"));
  assert(!client.LspDiagnostics("nope").has_value());

  // DAP helpers against unknown sessions fail cleanly.
  assert(!client.DapToggleBreakpoint("nope", "main.cpp", 1).has_value());
  assert(!client.DapStepOver("nope"));
  assert(!client.DapEvaluate("nope", "1").has_value());
  assert(!client.DapStop("nope"));

  // Escaping program path is refused by dap.start.
  assert(!client.DapStart("", "../../bin/sh").has_value());

  client.Disconnect();
  fs::remove_all(root);
}
REGISTER_TEST(test_remote_lsp_dap_helpers);

void test_dap_service_remote_forwarding()
{
  DapService dap;
  // Without a remote client, behaviour is the local one: toggling just records.
  dap.ToggleBreakpoint("a.py", 3);
  assert(dap.HasBreakpoint("a.py", 3));
  dap.ToggleBreakpoint("a.py", 3);
  assert(!dap.HasBreakpoint("a.py", 3));
  dap.SetRemoteClient(nullptr);
  assert(dap.remote_session_id.empty());
}
REGISTER_TEST(test_dap_service_remote_forwarding);

// Answers a request the way a server with one paused session ("s1") would:
// dap.start opens it, dap.state says it's paused at main.py:7, dap.evaluate
// gives "42", and the rest just succeed.
static std::string FakeDapReply(const std::string &raw, std::string *method_out = nullptr)
{
  JsonDocument req(cJSON_Parse(raw.c_str()));
  cJSON *id = req.root ? cJSON_GetObjectItem(req.root, "id") : nullptr;
  cJSON *method = req.root ? cJSON_GetObjectItem(req.root, "method") : nullptr;
  std::string m = cJSON_IsString(method) ? method->valuestring : "";
  if (method_out) *method_out = m;

  JsonDocument resp(cJSON_CreateObject());
  cJSON_AddStringToObject(resp.root, "jsonrpc", "2.0");
  cJSON_AddNumberToObject(resp.root, "id", cJSON_IsNumber(id) ? id->valuedouble : 0);
  cJSON *result = cJSON_CreateObject();
  if (m == "dap.start") cJSON_AddStringToObject(result, "sessionId", "s1");
  if (m == "dap.state") {
    cJSON_AddStringToObject(result, "state", "PAUSED");
    cJSON_AddStringToObject(result, "stoppedFile", "main.py");
    cJSON_AddNumberToObject(result, "stoppedLine", 7);
  }
  if (m == "dap.evaluate") cJSON_AddStringToObject(result, "result", "42");
  cJSON_AddItemToObject(resp.root, "result", result);
  return JsonPrint(resp.root).value_or("");
}

// Remote replies reach DapService's state in a later Update, on the main
// thread, and only while they still belong to the current session.
void test_dap_service_remote_async_replies()
{
  RemoteClient client;
  client.SetDirectDispatcher([](const std::string &raw, const std::string &) { return FakeDapReply(raw); },
                             "test-dap-async");
  DapService dap;
  dap.SetRemoteClient(&client);
  assert(dap.StartDebuggingForFile("main.py"));
  assert(dap.remote_session_id == "s1");

  // The poll is answered at once here, but applied by the next Update.
  dap.Update();
  assert(dap.stopped_line == 0);
  dap.Update();
  assert(dap.state == DapSessionState::PAUSED && dap.stopped_file == "main.py" && dap.stopped_line == 7);

  std::string evaluated;
  dap.EvaluateExpression("x", [&evaluated](const std::string &r) { evaluated = r; });
  assert(evaluated.empty());
  dap.Update();
  assert(evaluated == "42");

  // The poll sent before Continue (answered "paused") is dropped; Continue's
  // own answer makes it RUNNING.
  dap.Continue();
  assert(dap.state == DapSessionState::PAUSED);
  dap.Update();
  assert(dap.state == DapSessionState::RUNNING && dap.stopped_line == 0);

  // Replies for a session that has ended are dropped, evaluations included.
  bool late_eval = false;
  dap.EvaluateExpression("y", [&late_eval](const std::string &) { late_eval = true; });
  dap.StopDebugging();
  dap.Update();
  dap.Update();
  assert(dap.state == DapSessionState::IDLE && dap.stopped_line == 0 && dap.stopped_file.empty());
  assert(!late_eval);

  client.Disconnect();
}
REGISTER_TEST(test_dap_service_remote_async_replies);

#if !defined(REDACTOR_WEB)
// Answers after delay_ms, or never if it's negative. Counts what it gets.
struct RemoteDapTestServer
{
  // Before the server, so they outlive its threads.
  std::atomic<int> received{0}, answered{0}, state_polls{0};
  int port = ix::getFreePort();
  ix::WebSocketServer server{port, "127.0.0.1"};
  explicit RemoteDapTestServer(int delay_ms)
  {
    server.setOnClientMessageCallback([this, delay_ms](std::shared_ptr<ix::ConnectionState>, ix::WebSocket &ws, const ix::WebSocketMessagePtr &msg) {
      if (msg->type != ix::WebSocketMessageType::Message) return;
      std::string method;
      std::string reply = FakeDapReply(msg->str, &method);
      if (method == "dap.state") this->state_polls++;
      this->received++;
      if (delay_ms < 0) return;
      std::this_thread::sleep_for(std::chrono::milliseconds(delay_ms));
      ws.sendText(reply);
      this->answered++;
    });
    assert(server.listenAndStart());
  }
};

static void RemoteDapConnect(RemoteClient &client, int port)
{
  assert(client.Connect("127.0.0.1", port, "token"));
  for (int i = 0; i < 100 && !client.IsConnected(); i++) std::this_thread::sleep_for(std::chrono::milliseconds(20));
  assert(client.IsConnected());
}

// Remote debugging polled dap.state with a blocking Call every frame: a
// network round trip per frame on the UI thread, 5 s per frame against a
// server that stopped answering.
void test_dap_service_remote_update_does_not_block()
{
  RemoteDapTestServer silent(-1);
  RemoteClient client;
  RemoteDapConnect(client, silent.port);
  {
    DapService dap;
    dap.SetRemoteClient(&client);
    dap.remote_session_id = "s1";

    auto start = std::chrono::steady_clock::now();
    for (int i = 0; i < 5; i++) dap.Update();
    dap.StepOver();
    dap.ToggleBreakpoint("main.py", 3);
    dap.Continue();
    dap.EvaluateExpression("x", [](const std::string &) {});
    for (int i = 0; i < 5; i++) dap.Update();
    assert(std::chrono::steady_clock::now() - start < std::chrono::milliseconds(50));

    // One poll out at a time, however many frames go by.
    for (int i = 0; i < 100 && silent.received < 5; i++) std::this_thread::sleep_for(std::chrono::milliseconds(10));
    assert(silent.received == 5 && silent.state_polls == 1);
  } // gone with its calls still pending
  client.Disconnect(); // fails them now, into the mailbox the DapService left
}
REGISTER_TEST(test_dap_service_remote_update_does_not_block);

// A real round trip: the polled state shows up after a few Updates, and
// answers that come after the DapService is gone land harmlessly.
void test_dap_service_remote_reply_after_destroy()
{
  RemoteDapTestServer slow(100);
  RemoteClient client;
  RemoteDapConnect(client, slow.port);
  {
    DapService dap;
    dap.SetRemoteClient(&client);
    dap.remote_session_id = "s1";
    for (int i = 0; i < 300 && dap.stopped_line != 7; i++) {
      dap.Update();
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    assert(dap.state == DapSessionState::PAUSED && dap.stopped_file == "main.py" && dap.stopped_line == 7);
    dap.StepOver();
  } // a poll, the step and the stop are still out
  for (int i = 0; i < 300 && (slow.answered < slow.received || slow.received < 4); i++) {
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
  assert(slow.answered == slow.received);
  // Give the socket's thread a moment to run the callbacks for those answers.
  std::this_thread::sleep_for(std::chrono::milliseconds(50));
  client.Disconnect();
}
REGISTER_TEST(test_dap_service_remote_reply_after_destroy);
#endif
