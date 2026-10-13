#include "test_common.hpp"
#include "Terminal/TerminalUI.hpp"
#include "Redactor/RemoteClient.hpp"
#include "Redactor/RedactorServer.hpp"
#include <cassert>
#include <filesystem>

void test_remote_terminal_ui()
{
  namespace fs = std::filesystem;
  fs::path root = fs::temp_directory_path() / "test_remote_terminal_ui";
  fs::remove_all(root);
  fs::create_directories(root);

  RedactorServer server;
  server.workspace_dir = fs::weakly_canonical(root).string();

  RemoteClient client;
  client.SetDirectDispatcher([&server](const std::string &raw, const std::string &cid) {
    return server.HandleJsonRpc(raw, cid);
  }, "test-client-term");

  assert(client.IsConnected());

  auto sid = client.TermStart(80, 24);
  assert(sid.has_value());

  TermColorscheme scheme = {};
  TerminalUI term(&client, *sid, scheme, 80, 24);

  assert(term.remote_client == &client);
  assert(term.remote_session_id == *sid);

  // Send input through TerminalUI::Write
  std::string cmd = "echo HELLO_REMOTE_TERM\n";
  term.Write({(U8*)cmd.data(), cmd.size()});

  // Verify feeding remote output directly into term
  term.OnRemoteOutput("HELLO_REMOTE_TERM\n");
  assert(term.m_vt.screen_size.x == 80);
  assert(term.m_vt.screen_size.y == 24);

  // Test resize through TerminalUI
  bool resize_ok = client.TermResize(*sid, 100, 30);
  assert(resize_ok);

  // Test process exit callback
  assert(!term.is_process_exited);
  term.OnRemoteExit(0);
  assert(term.is_process_exited);
  assert(term.exit_code == 0);

  client.TermStop(*sid);
  fs::remove_all(root);
}
REGISTER_TEST(test_remote_terminal_ui);
