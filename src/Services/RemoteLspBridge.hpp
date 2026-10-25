#pragma once

#include "Basics/Types.hpp"
#include "Basics/RefCnt.hpp"
#include <atomic>
#include <deque>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>

struct LspClient;
struct RemoteClient;

// Carries one file's process-less LspClient (see LspService::GetClient in
// remote mode) over a RemoteClient: what the client writes (initialize,
// didOpen, hover requests...) goes to the server's language server as raw
// LSP via lsp.send, and what comes back (answers, pushed as lsp.message or
// fetched with lsp.poll) is fed to the client as if a server process had
// written it. The editor never knows the language server is elsewhere.
//
// Its own thread does all the waiting, so the UI thread never blocks on the
// network. File URIs are translated each way: the client names the file as
// its own path (file:///<local folder>/main.cpp), the server's language
// server as the server's (file:///<workspace>/main.cpp).
//
// The initialize handshake is answered here, since the server's language
// server is already initialized, so it's never forwarded.
struct RemoteLspBridge
{
  RemoteLspBridge(LspClient *client_ptr, RemoteClient *remote_ptr, std::string path_in);
  // Forwards what the client has queued, then closes the server's session.
  // Must run while `remote` is still alive.
  ~RemoteLspBridge();

  RemoteLspBridge(const RemoteLspBridge &) = delete;
  RemoteLspBridge &operator=(const RemoteLspBridge &) = delete;

  // The URIs translation applied to a message: the client's names to the
  // server's (to_server) or back. Exposed for tests.
  auto TranslateUris(std::string message, bool to_server) const -> std::string;

  // Set once didOpen opened the server's session; "" before (or if it failed).
  auto SessionId() const -> std::string;

private:
  void Run();
  // Forwards everything the client has written since last time.
  void DrainOutgoing();
  void Handle(std::string_view body);
  void Inject(const std::string &body);
  void PollDiagnostics();

  LspClient *client;
  RemoteClient *remote;
  std::string path;

  mutable std::mutex mtx; // session fields
  std::string session_id;
  std::string local_uri, server_uri;
  std::string local_root, server_root; // each with a trailing '/', or empty if unknown
  bool open_failed = false;
  // Pushed answers, from the socket's thread. Shared with the push handler
  // so one arriving as the bridge goes away still has somewhere to land.
  struct Inbox
  {
    std::mutex mtx;
    std::deque<std::string> messages;
  };
  RefCnt<Inbox> inbox;

  std::string last_diagnostics; // JSON of what was last shown, to send only changes

  std::atomic<bool> stop{false};
  std::thread thread; // last: starts once the rest exists
};
