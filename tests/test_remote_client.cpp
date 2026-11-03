#include "test_common.hpp"
#include "Services/RemoteClient.hpp"
#include "Redactor/RedactorServer.hpp"
#include "Services/LspService.hpp"
#include "Basics/FS.hpp"
#include <atomic>
#include <cassert>
#include <filesystem>
#include <fstream>
#include <thread>
#include <chrono>
#if !defined(REDACTOR_WEB)
#include <ixwebsocket/IXWebSocketServer.h>
#include <ixwebsocket/IXGetFreePort.h>
#endif

void test_remote_client_direct_fs()
{
  namespace fs = std::filesystem;
  fs::path root = fs::temp_directory_path() / "test_remote_client_direct_fs";
  fs::remove_all(root);
  fs::create_directories(root / "subdir");

  std::ofstream(root / "hello.txt", std::ios::binary) << "hello remote world\n";
  std::ofstream(root / "subdir" / "inner.txt", std::ios::binary) << "nested remote content\n";

  RedactorServer server;
  server.workspace_dir = fs::weakly_canonical(root).string();

  RemoteClient client;
  client.SetDirectDispatcher([&server](const std::string &raw, const std::string &cid) {
    return server.HandleJsonRpc(raw, cid);
  }, "test-client-id");

  assert(client.IsConnected());

  // 1. FsListDir
  auto list = client.FsListDir(".");
  assert(list.has_value());
  assert(list->size() == 2);
  bool saw_hello = false, saw_subdir = false;
  for (const auto &entry : *list) {
    if (entry.path == "hello.txt" && !entry.is_dir) saw_hello = true;
    if (entry.path == "subdir" && entry.is_dir) saw_subdir = true;
  }
  assert(saw_hello && saw_subdir);

  // 2. FsReadFileString
  auto hello_str = client.FsReadFileString("hello.txt");
  assert(hello_str.has_value());
  assert(*hello_str == "hello remote world\n");

  auto inner_str = client.FsReadFileString("subdir/inner.txt");
  assert(inner_str.has_value());
  assert(*inner_str == "nested remote content\n");

  // Non-existent file
  assert(!client.FsReadFileString("does_not_exist.txt").has_value());

  // Escape attempt rejected by server
  assert(!client.FsReadFileString("../escape.txt").has_value());

  // 3. FsWriteFile
  bool write_ok = client.FsWriteFile("new_file.txt", "created via RemoteClient\n");
  assert(write_ok);

  auto read_back = client.FsReadFileString("new_file.txt");
  assert(read_back.has_value());
  assert(*read_back == "created via RemoteClient\n");

  // 4. FsStat
  auto stat_file = client.FsStat("hello.txt");
  assert(stat_file.has_value());
  assert(!stat_file->is_dir);

  auto stat_dir = client.FsStat("subdir");
  assert(stat_dir.has_value());
  assert(stat_dir->is_dir);

  client.Disconnect();
  assert(!client.IsConnected());

  fs::remove_all(root);
}
REGISTER_TEST(test_remote_client_direct_fs);

void test_remote_client_direct_lsp_and_term()
{
  namespace fs = std::filesystem;
  fs::path root = fs::temp_directory_path() / "test_remote_client_direct_lsp_and_term";
  fs::remove_all(root);
  fs::create_directories(root);
  std::ofstream(root / "main.cpp") << "int main() { return 0; }\n";

  RedactorServer server;
  server.workspace_dir = fs::weakly_canonical(root).string();
#ifndef _WIN32
  // A language server for .cpp that reads and never answers, so the test
  // doesn't need clangd installed: open, change, attach and close only track
  // the session on the server.
  LspLaunch launch;
  launch.name = "fake";
  launch.lang_ids = {{".cpp", "cpp"}};
  launch.args = {"sh", "-c", "cat > /dev/null"};
  server.custom_lsp_launches = {launch};
#endif

  RemoteClient client;
  client.SetDirectDispatcher([&server](const std::string &raw, const std::string &cid) {
    return server.HandleJsonRpc(raw, cid);
  }, "test-client-cid");

  // 1. LSP session lifecycle
  auto sid = client.LspOpen("main.cpp", "int main() { return 0; }\n", "cpp");
  assert(sid.has_value());
  assert(!sid->empty());
  assert(client.active_lsp_sessions.count("main.cpp") == 1);

  // Edit document
  bool change_ok = client.LspChange(*sid, "int main() { int x = 42; return x; }\n");
  assert(change_ok);

  // Attach session (simulate re-attaching)
  bool attach_ok = client.LspAttach(*sid);
  assert(attach_ok);

  // Close session
  bool close_ok = client.LspClose(*sid);
  assert(close_ok);
  assert(client.active_lsp_sessions.count("main.cpp") == 0);

  // 2. Terminal session lifecycle
  auto tsid = client.TermStart(120, 40);
  assert(tsid.has_value());
  assert(!tsid->empty());
  assert(client.active_term_sessions.count(*tsid) == 1);

  bool resize_ok = client.TermResize(*tsid, 80, 24);
  assert(resize_ok);

  bool write_ok = client.TermWrite(*tsid, "echo remote\n");
  assert(write_ok);

  bool t_attach_ok = client.TermAttach(*tsid);
  assert(t_attach_ok);

  bool t_stop_ok = client.TermStop(*tsid);
  assert(t_stop_ok);
  assert(client.active_term_sessions.count(*tsid) == 0);

  client.Disconnect();
  fs::remove_all(root);
}
REGISTER_TEST(test_remote_client_direct_lsp_and_term);

#if !defined(REDACTOR_WEB)
void test_remote_client_websocket_e2e()
{
  namespace fs = std::filesystem;
  fs::path root = fs::temp_directory_path() / "test_remote_client_websocket_e2e";
  fs::remove_all(root);
  fs::create_directories(root);
  std::ofstream(root / "live.txt") << "socket communication verified\n";

  RedactorServer server;
  bool srv_started = server.Start(fs::weakly_canonical(root).string(), 0);
  assert(srv_started);
  assert(server.port > 0);
  assert(!server.token.empty());

  RemoteClient client;

  std::atomic<bool> got_term_output{false};
  std::string captured_output;
  client.on_term_output = [&](const std::string &sid, const std::string &data) {
    (void)sid;
    captured_output += data;
    if (captured_output.find("MARKER_789") != std::string::npos) {
      got_term_output.store(true);
    }
  };

  bool connect_started = client.Connect("127.0.0.1", server.port, server.token);
  assert(connect_started);

  // Wait for connection to establish
  for (int i = 0; i < 50 && !client.IsConnected(); i++) {
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
  }
  assert(client.IsConnected());

  // 1. Remote FS read over WebSocket
  auto live_content = client.FsReadFileString("live.txt");
  assert(live_content.has_value());
  assert(*live_content == "socket communication verified\n");

  // 2. Remote FS write over WebSocket
  bool write_res = client.FsWriteFile("remote_created.txt", "written across live websocket\n");
  assert(write_res);

  auto verify_read = client.FsReadFileString("remote_created.txt");
  assert(verify_read.has_value());
  assert(*verify_read == "written across live websocket\n");

  // 3. Terminal session with server push notification over WebSocket
  auto term_id = client.TermStart(80, 24);
  assert(term_id.has_value());

  client.TermWrite(*term_id, "echo MARKER_789\n");

  // Pump server sessions so server pushes terminal output to client socket
  for (int i = 0; i < 50 && !got_term_output.load(); i++) {
    server.PumpSessions();
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
  }
  assert(got_term_output.load());

  // Cleanup
  client.TermStop(*term_id);
  client.Disconnect();
  server.Stop();
  fs::remove_all(root);
}
REGISTER_TEST(test_remote_client_websocket_e2e);

// Reconnecting re-attaches the tracked sessions from the socket's Open
// callback. That thread also reads the answers, so the attaches must not wait
// for them: a blocking one stalled every other call (5 s per session) until
// it timed out.
void test_remote_client_recovery_does_not_block_socket()
{
  namespace fs = std::filesystem;
  fs::path root = fs::temp_directory_path() / "test_remote_client_recovery";
  fs::remove_all(root);
  fs::create_directories(root);
  std::ofstream(root / "live.txt") << "still answering\n";

  RedactorServer server;
  assert(server.Start(fs::weakly_canonical(root).string(), 0));

  RemoteClient client;
  // Sessions from before the (re)connect; the server knows neither.
  client.active_lsp_sessions["main.cpp"] = RemoteClient::TrackedLspSession{.session_id = "lsp-gone", .path = "main.cpp"};
  client.active_term_sessions["term-gone"] = RemoteClient::TrackedTermSession{.session_id = "term-gone"};

  assert(client.Connect("127.0.0.1", server.port, server.token));
  for (int i = 0; i < 100 && !client.IsConnected(); i++) {
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
  }
  assert(client.IsConnected());

  auto start = std::chrono::steady_clock::now();
  auto content = client.FsReadFileString("live.txt");
  auto elapsed = std::chrono::steady_clock::now() - start;
  assert(content.has_value() && *content == "still answering\n");
  assert(elapsed < std::chrono::milliseconds(2000));

  client.Disconnect();
  server.Stop();
  fs::remove_all(root);
}
REGISTER_TEST(test_remote_client_recovery_does_not_block_socket);
#endif

// Disconnect (or a reconnect, which starts with one) while another thread's
// Call is inside the direct dispatcher: the one running stays alive until it
// returns. Disconnect used to reset the dispatcher in place, freeing the
// lambda (and what it captured) under the call.
void test_remote_client_disconnect_keeps_running_dispatcher()
{
  struct Shared
  {
    std::atomic<bool> entered{false}, release{false}, returned{false}, body_done{false};
    std::atomic<bool> gone{false}, gone_while_running{false};
  };
  struct Probe
  {
    Shared *shared;
    explicit Probe(Shared *s) : shared(s) {}
    Probe(const Probe &) = delete;
    ~Probe()
    {
      this->shared->gone_while_running = this->shared->entered.load() && !this->shared->body_done.load();
      this->shared->gone = true;
    }
  };
  Shared shared;
  Shared *sh = &shared;

  RemoteClient client;
  {
    RefCnt<Probe> probe = RefCnt<Probe>::Make(sh);
    client.SetDirectDispatcher([probe, sh](const std::string &, const std::string &) -> std::string {
      Shared *s = sh;
      s->entered = true;
      for (int i = 0; i < 400 && !s->release; i++) std::this_thread::sleep_for(std::chrono::milliseconds(5));
      s->body_done = true;
      return "{\"jsonrpc\":\"2.0\",\"id\":1,\"result\":{}}";
    });
  }
  std::thread caller([&client, sh] {
    RefCnt<JsonDocument> doc = client.Call("fs.stat");
    sh->returned = true;
    assert(doc && doc->root);
  });
  for (int i = 0; i < 400 && !shared.entered; i++) std::this_thread::sleep_for(std::chrono::milliseconds(5));
  assert(shared.entered);

  client.Disconnect();
  assert(!client.IsConnected() && !client.IsDirect());
  assert(!shared.gone);
  shared.release = true;
  caller.join();
  assert(shared.gone);
  assert(!shared.gone_while_running);
}
REGISTER_TEST(test_remote_client_disconnect_keeps_running_dispatcher);

#if !defined(REDACTOR_WEB)
// Calls and Sends from another thread while the main thread reconnects over
// and over (what resuming the app does): Connect replaced the socket while
// they were sending through it. Best effort: the race is timing-dependent;
// it crashed (or tripped a sanitizer) only some of the time before.
void test_remote_client_reconnect_while_calling()
{
  namespace fs = std::filesystem;
  fs::path root = fs::temp_directory_path() / "test_remote_client_reconnect_calling";
  fs::remove_all(root);
  fs::create_directories(root);
  std::ofstream(root / "live.txt") << "here\n";

  RedactorServer server;
  assert(server.Start(fs::weakly_canonical(root).string(), 0));

  RemoteClient client;
  assert(client.Connect("127.0.0.1", server.port, server.token));
  for (int i = 0; i < 100 && !client.IsConnected(); i++) std::this_thread::sleep_for(std::chrono::milliseconds(20));
  assert(client.IsConnected());

  std::atomic<bool> stop{false};
  std::atomic<int> answered{0};
  std::thread caller([&] {
    while (!stop) {
      if (client.FsReadFileString("live.txt") == std::optional<std::string>("here\n")) answered++;
      client.Send("fs.stat", [] {
        cJSON *params = cJSON_CreateObject();
        cJSON_AddStringToObject(params, "path", "live.txt");
        return params;
      }());
      (void)client.IsDirect();
    }
  });

  for (int round = 0; round < 8; round++) {
    assert(client.Connect("127.0.0.1", server.port, server.token));
    for (int i = 0; i < 100 && !client.IsConnected(); i++) std::this_thread::sleep_for(std::chrono::milliseconds(5));
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
  }
  // A Call waiting on the old connection gave up when it went, rather than
  // waiting out its timeout across the reconnects.
  auto start = std::chrono::steady_clock::now();
  stop = true;
  caller.join();
  assert(std::chrono::steady_clock::now() - start < std::chrono::milliseconds(3000));
  assert(answered > 0);

  client.Disconnect();
  server.Stop();
  fs::remove_all(root);
}
REGISTER_TEST(test_remote_client_reconnect_while_calling);
#endif

// What CallAsync's callbacks saw. Declared before the client in each test:
// the client's destructor fails what's still pending, into this.
struct RemoteAsyncReplies
{
  std::atomic<int> calls{0}, failures{0}, results{0};
  RemoteClient::ReplyFn Fn()
  {
    return [this](RefCnt<JsonDocument> reply) {
      if (reply && reply->root && cJSON_GetObjectItem(reply->root, "result")) this->results++;
      else this->failures++;
      this->calls++;
    };
  }
};

// With a direct dispatcher the answer is there at once, so the callback has
// run by the time CallAsync returns.
void test_remote_client_call_async_direct()
{
  RedactorServer server;
  server.workspace_dir = std::filesystem::temp_directory_path().string();
  RemoteAsyncReplies replies;
  RemoteClient client;
  client.SetDirectDispatcher([&server](const std::string &raw, const std::string &cid) {
    return server.HandleJsonRpc(raw, cid);
  }, "test-async-direct");

  cJSON *params = cJSON_CreateObject();
  cJSON_AddStringToObject(params, "path", ".");
  assert(client.CallAsync("fs.stat", params, replies.Fn()));
  assert(replies.calls == 1 && replies.results == 1);

  client.Disconnect();
  // Not connected: fails at once, and only once.
  assert(!client.CallAsync("fs.stat", nullptr, replies.Fn()));
  assert(replies.calls == 2 && replies.failures == 1);
}
REGISTER_TEST(test_remote_client_call_async_direct);

#if !defined(REDACTOR_WEB)
// Accepts connections and never answers: a slow server, or one about to go.
struct RemoteAsyncSilentServer
{
  int port = ix::getFreePort();
  ix::WebSocketServer server{port, "127.0.0.1"};
  RemoteAsyncSilentServer()
  {
    server.setOnClientMessageCallback([](std::shared_ptr<ix::ConnectionState>, ix::WebSocket &, const ix::WebSocketMessagePtr &) {});
    assert(server.listenAndStart());
  }
};

static void RemoteAsyncConnect(RemoteClient &client, int port, const std::string &token)
{
  assert(client.Connect("127.0.0.1", port, token));
  for (int i = 0; i < 100 && !client.IsConnected(); i++) std::this_thread::sleep_for(std::chrono::milliseconds(20));
  assert(client.IsConnected());
}

void test_remote_client_call_async_reply()
{
  namespace fs = std::filesystem;
  fs::path root = fs::temp_directory_path() / "test_remote_client_call_async_reply";
  fs::remove_all(root);
  fs::create_directories(root);
  std::ofstream(root / "live.txt") << "here\n";

  RedactorServer server;
  assert(server.Start(fs::weakly_canonical(root).string(), 0));
  RemoteAsyncReplies replies;
  RemoteClient client;
  RemoteAsyncConnect(client, server.port, server.token);

  cJSON *params = cJSON_CreateObject();
  cJSON_AddStringToObject(params, "path", "live.txt");
  assert(client.CallAsync("fs.stat", params, replies.Fn()));
  for (int i = 0; i < 200 && replies.calls == 0; i++) std::this_thread::sleep_for(std::chrono::milliseconds(10));
  assert(replies.calls == 1 && replies.results == 1);

  // Answered, so nothing is left for Disconnect to fail.
  client.Disconnect();
  assert(replies.calls == 1 && replies.failures == 0);
  server.Stop();
  fs::remove_all(root);
}
REGISTER_TEST(test_remote_client_call_async_reply);

// Pending CallAsyncs fail, once each, when the connection goes: from the
// server's side (the socket closes, and would reconnect) or the client's.
void test_remote_client_call_async_fails_on_drop()
{
  RemoteAsyncReplies dropped, disconnected;
  {
    RemoteClient client;
    {
      RemoteAsyncSilentServer silent;
      RemoteAsyncConnect(client, silent.port, "token");
      assert(client.CallAsync("fs.stat", nullptr, dropped.Fn()));
      assert(client.CallAsync("fs.stat", nullptr, dropped.Fn()));
      std::this_thread::sleep_for(std::chrono::milliseconds(50));
      assert(dropped.calls == 0);
    } // the server goes (not stop() as well: that closes its socket twice)
    for (int i = 0; i < 200 && dropped.calls < 2; i++) std::this_thread::sleep_for(std::chrono::milliseconds(10));
    assert(dropped.calls == 2 && dropped.failures == 2);

    RemoteAsyncSilentServer silent;
    RemoteAsyncConnect(client, silent.port, "token");
    assert(client.CallAsync("fs.stat", nullptr, disconnected.Fn()));
    client.Disconnect();
    assert(disconnected.calls == 1 && disconnected.failures == 1);
  }
  // Nothing ran twice, nor again from the destructor.
  assert(dropped.calls == 2 && disconnected.calls == 1);
}
REGISTER_TEST(test_remote_client_call_async_fails_on_drop);

// Past its timeout, a pending CallAsync fails the next time the client sends.
void test_remote_client_call_async_timeout()
{
  RemoteAsyncSilentServer silent;
  RemoteAsyncReplies first, second;
  RemoteClient client;
  RemoteAsyncConnect(client, silent.port, "token");
  assert(client.CallAsync("fs.stat", nullptr, first.Fn(), 20));
  std::this_thread::sleep_for(std::chrono::milliseconds(60));
  assert(client.CallAsync("fs.stat", nullptr, second.Fn()));
  assert(first.calls == 1 && first.failures == 1);
  assert(second.calls == 0);
  client.Disconnect();
  assert(second.calls == 1 && second.failures == 1);
}
REGISTER_TEST(test_remote_client_call_async_timeout);

// Typing into a remote terminal waited for each keystroke's answer on the UI
// thread; against a server that doesn't answer, 5 s each.
void test_remote_client_term_write_does_not_block()
{
  RemoteAsyncSilentServer silent;
  RemoteClient client;
  RemoteAsyncConnect(client, silent.port, "token");
  client.active_term_sessions["t1"] = RemoteClient::TrackedTermSession{.session_id = "t1"};

  auto start = std::chrono::steady_clock::now();
  for (int i = 0; i < 20; i++) assert(client.TermWrite("t1", "x"));
  assert(client.TermResize("t1", 100, 30));
  assert(std::chrono::steady_clock::now() - start < std::chrono::milliseconds(1000));
  assert(client.active_term_sessions["t1"].cols == 100 && client.active_term_sessions["t1"].rows == 30);

  client.Disconnect();
}
REGISTER_TEST(test_remote_client_term_write_does_not_block);
#endif
