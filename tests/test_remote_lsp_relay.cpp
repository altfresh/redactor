#include "test_common.hpp"
#include "Services/RemoteClient.hpp"
#include "Redactor/RedactorServer.hpp"
#include "Services/LspService.hpp"
#include <cassert>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <thread>

#ifndef _WIN32
// A language server in 20 lines: answers initialize, and hover with the URI
// the request named, so a test can see what the server's side was told.
static const char *kFakeLanguageServer = R"PY(
import sys, json
def read():
    line = sys.stdin.buffer.readline()
    if not line: return None
    n = int(line.split(b':')[1])
    sys.stdin.buffer.readline()
    return json.loads(sys.stdin.buffer.read(n))
def send(m):
    b = json.dumps(m).encode()
    sys.stdout.buffer.write(b"Content-Length: %d\r\n\r\n" % len(b) + b)
    sys.stdout.buffer.flush()
while True:
    m = read()
    if m is None: break
    method = m.get("method")
    if method == "initialize":
        send({"jsonrpc": "2.0", "id": m["id"], "result": {"capabilities": {"hoverProvider": True}}})
    elif method == "textDocument/hover":
        uri = m["params"]["textDocument"]["uri"]
        send({"jsonrpc": "2.0", "id": m["id"], "result": {"contents": {"kind": "plaintext", "value": "hover for " + uri}}})
)PY";

// Pumps both sides (the server's boot loop tick, and the editor's frame)
// until `done`, or gives up after `seconds`.
template <typename Done>
static bool _PumpUntil(RedactorServer &server, LspService &service, int seconds, Done done)
{
  auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(seconds);
  while (std::chrono::steady_clock::now() < deadline) {
    server.PumpSessions();
    service.Update();
    if (done()) return true;
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
  return false;
}
#endif

void test_remote_lsp_relay_hover()
{
#ifndef _WIN32
  if (std::system("python3 --version > /dev/null 2>&1") != 0) TestSkip("no python3 for the fake language server");

  namespace fs = std::filesystem;
  fs::path root = fs::temp_directory_path() / "test_remote_lsp_relay_hover";
  fs::remove_all(root);
  fs::create_directories(root);
  std::ofstream(root / "a.fake") << "hello\n";

  RedactorServer server;
  server.workspace_dir = fs::weakly_canonical(root).string();
  LspLaunch launch;
  launch.name = "fake";
  launch.lang_ids = {{".fake", "fake"}};
  launch.args = {"python3", "-c", kFakeLanguageServer};
  server.custom_lsp_launches = {launch};

  RemoteClient remote;
  remote.SetDirectDispatcher(
    [&server](const std::string &raw, const std::string &cid) { return server.HandleJsonRpc(raw, cid); }, "relay-cid");

  {
    LspService editor_side(std::vector<LspLaunch>{});
    editor_side.SetRemoteClient(&remote);

    // What the editor does: ask for the client, open the file, ask about it.
    LspClient *client = editor_side.GetClient("a.fake");
    assert(client);
    client->SendOpenFile({"a.fake", "hello\n"});

    bool answered = false;
    std::string text;
    client->SendReqHover({"a.fake", 0, 0}, nullptr, [&](std::optional<LspHoverInfo> hover) {
      answered = true;
      if (hover) text = hover->text;
    });

    assert(_PumpUntil(server, editor_side, 15, [&] { return answered; }));
    // The server's language server saw the file under the server's own name.
    assert(text.find((fs::weakly_canonical(root) / "a.fake").string()) != std::string::npos);
    assert(server.lsp_sessions.size() == 1);
  } // bridges stop here, closing the session

  assert(server.lsp_sessions.empty());
  remote.Disconnect();
  fs::remove_all(root);
#endif
}
REGISTER_TEST(test_remote_lsp_relay_hover);

void test_remote_lsp_relay_unknown_session()
{
  RedactorServer server;
  RemoteClient remote;
  remote.SetDirectDispatcher(
    [&server](const std::string &raw, const std::string &cid) { return server.HandleJsonRpc(raw, cid); }, "cid");
  // Sending to a session that was never opened (or isn't a relay one) is an error, not a crash.
  assert(!remote.LspSend("nope", R"({"jsonrpc":"2.0","method":"x"})"));
  assert(remote.LspPoll("nope").empty());
  remote.Disconnect();
}
REGISTER_TEST(test_remote_lsp_relay_unknown_session);
