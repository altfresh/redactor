#pragma once

#include "Basics/Box.hpp"
#include "Basics/RefCnt.hpp"
#include "Basics/Types.hpp"
#include "Basics/FS.hpp"
#include "Rpc/JsonRpc.hpp"
#include "LSP/LspClient.hpp"
#include "cJSON.h"

#include <string>
#include <string_view>
#include <vector>
#include <optional>
#include <unordered_map>
#include <mutex>
#include <condition_variable>
#include <functional>
#include <atomic>
#include <span>
#include <chrono>

#include "Services/WebSocketThread.hpp"

// The socket RemoteClient talks through: ixwebsocket's natively, a browser
// WebSocket on a thread of its own in the threaded web build, and none in the
// web build without threads (there only a direct dispatcher works).
#if !defined(REDACTOR_WEB)
namespace ix {
  class WebSocket;
}
using RemoteSocket = ix::WebSocket;
#define REDACTOR_REMOTE_SOCKET 1
#elif defined(REDACTOR_WEB_SOCKET)
using RemoteSocket = WebSocketThread;
#define REDACTOR_REMOTE_SOCKET 1
#endif

// `path` relative to `mount` ("." for `mount` itself) if it is under it. Both
// are absolute; `mount` is normalized, without a trailing separator. See
// RemoteClient::mount.
auto RemotePathUnderMount(std::string_view mount, std::string_view path) -> std::optional<std::string>;

enum class RemoteConnectionState {
  Disconnected,
  Connecting,
  Connected,
  Reconnecting,
  Failed
};

// Client for RedactorServer over WebSocket JSON-RPC 2.0.
// Handles fs.*, git.*, lsp.*, dap.*, and term.* RPC calls, server push
// notifications (term.output, term.exit, lsp.diagnostics), and automatic reconnection with
// session recovery.
struct RemoteClient
{
  using DirectDispatchFn = std::function<std::string(const std::string &raw_json, const std::string &connection_id)>;
  using DirectBinaryDispatchFn = std::function<std::string(const std::string &raw_binary)>;
  using TermOutputFn = std::function<void(const std::string &session_id, const std::string &data)>;
  using TermExitFn = std::function<void(const std::string &session_id, int exit_code)>;
  using StateChangeFn = std::function<void(RemoteConnectionState state)>;
  using LspDiagnosticsFn = std::function<void(const std::string &session_id, const std::vector<LspDiagnostic> &diags)>;

  std::string host = "127.0.0.1";
  int port = 0;
  std::string token;
  bool secure = false; // wss:// instead of ws://
  // Where the served folder appears among this machine's absolute paths, or
  // empty (see RemoteVfs::SetMount, which sets it). ServerPath takes a path
  // under it to the server's, relative to the served folder; any other path
  // is returned as it is.
  std::string mount;
  auto ServerPath(std::string_view path) const -> std::string;
  std::string connection_id;
  std::atomic<RemoteConnectionState> state{RemoteConnectionState::Disconnected};

  // Tracking active remote sessions for recovery upon reconnect
  struct TrackedLspSession {
    std::string session_id;
    std::string path;
  };
  struct TrackedTermSession {
    std::string session_id;
    int cols = 80;
    int rows = 24;
  };

  std::unordered_map<std::string, TrackedLspSession> active_lsp_sessions; // keyed by path
  std::unordered_map<std::string, TrackedTermSession> active_term_sessions; // keyed by session_id
  // Guards the two maps above: RecoverSessions reads them on the socket's thread.
  std::mutex sessions_mtx;

  TermOutputFn on_term_output;
  TermExitFn on_term_exit;
  StateChangeFn on_state_change;
  LspDiagnosticsFn on_lsp_diagnostics;

  // Direct dispatch function for in-process testing or direct loopback
  DirectDispatchFn direct_dispatch;
  DirectBinaryDispatchFn direct_binary_dispatch;

#if defined(REDACTOR_REMOTE_SOCKET)
  Box<RemoteSocket> ws;
#endif

  // Guards ws, direct_dispatch, direct_binary_dispatch and connection_id:
  // Connect, Disconnect and SetDirectDispatcher (main thread) replace them
  // while other threads (LSP bridges, job-pool tasks) Call and Send through
  // them. Held to copy a dispatcher or hand ws a message, never while one
  // runs or while waiting for an answer. Taken after mtx, never before.
  mutable std::mutex conn_mtx;

  mutable std::mutex mtx;
  // Bumped (under mtx) by each Disconnect and each close of the socket: a
  // Call still waiting for its answer gives up then, even when a Connect (or
  // the socket's own reconnect) follows at once.
  UZ conn_generation = 0;
  std::condition_variable cv_response;
  std::atomic<UZ> next_request_id{1};

  // Pending RPC response slots: id -> parsed doc
  std::unordered_map<UZ, RefCnt<JsonDocument>> pending_responses;
  std::unordered_map<UZ, bool> pending_done;

  // Gets a CallAsync's reply ({"result": ...} or {"error": ...}), or an empty
  // RefCnt when the call failed: not connected, timed out, or the connection
  // went before the answer came.
  using ReplyFn = std::function<void(RefCnt<JsonDocument> reply)>;
  struct PendingAsync
  {
    std::string method;
    ReplyFn on_reply;
    std::chrono::steady_clock::time_point deadline;
  };
  // CallAsyncs sent and not yet answered, under mtx. Whoever takes one out
  // runs its on_reply, so each runs exactly once.
  std::unordered_map<UZ, PendingAsync> pending_async;

  RemoteClient();
  ~RemoteClient();

  RemoteClient(const RemoteClient &) = delete;
  RemoteClient &operator=(const RemoteClient &) = delete;

  // Connect via real WebSocket to ws://<host>:<port>/?token=<token>, or to
  // wss:// when `secure`. Returns once the connection is started: the state
  // (and on_state_change) says when it is up.
  bool Connect(const std::string &host, int port, const std::string &token, bool secure = false);

  // Set direct in-memory dispatcher (bypasses socket, ideal for testing and embed)
  void SetDirectDispatcher(DirectDispatchFn fn, const std::string &cid = "direct-client", DirectBinaryDispatchFn bfn = nullptr);

  void Disconnect();
  bool IsConnected() const { return state.load() == RemoteConnectionState::Connected; }
  RemoteConnectionState GetState() const { return state.load(); }

  // Generic JSON-RPC 2.0 Call with timeout (in milliseconds).
  // Returns the parsed JsonDocument containing {"result": ...} or {"error": ...}
  RefCnt<JsonDocument> Call(const std::string &method, cJSON *params = nullptr, int timeout_ms = 5000);

  // Call without waiting: sends the request and returns. on_reply (may be
  // null) runs exactly once, on whichever thread settles the call: the
  // socket's for an answer or a closed socket; the caller's, before this
  // returns, for a direct dispatcher or a call that couldn't be sent;
  // Disconnect's (or the destructor's) for calls still pending then. So keep
  // it short, never Call from it (on the socket's thread nothing would
  // answer), and Post to the MainInbox from it to reach the main thread.
  // There's no timer: a call past its timeout fails the next time the client
  // sends or receives, or at the latest when the connection goes.
  // False if it couldn't be sent (on_reply has then run, failed).
  bool CallAsync(const std::string &method, cJSON *params, ReplyFn on_reply, int timeout_ms = 5000);

  // Incoming message handler (called from WebSocket thread or direct tests)
  void HandleIncomingMessage(const std::string &raw_json);

  // Session recovery after reconnect. Called on the socket's thread, so it
  // only sends the attaches (see Send) and never waits for their answers.
  void RecoverSessions();

  // A request whose answer nobody waits for: sent, and the response dropped.
  // Safe on the socket's thread, unlike Call. False if not connected.
  bool Send(const std::string &method, cJSON *params = nullptr);

  // --- Subsystem RPC Helpers ---

  // fs.*
  auto FsListDir(const std::string &path) -> std::optional<std::vector<FS::Entry>>;
  auto FsReadFile(const std::string &path) -> std::optional<std::vector<U8>>;
  auto FsReadFileString(const std::string &path) -> std::optional<std::string>;
  // Up to `length` bytes from `offset` of a file, and the file's whole size.
  // A server that doesn't know ranges sends the whole file: it's cut here.
  struct FsRange { std::vector<U8> bytes; U64 size = 0; };
  auto FsReadFileRange(const std::string &path, U64 offset, U64 length) -> std::optional<FsRange>;
  bool FsWriteFile(const std::string &path, std::span<const U8> bytes);
  bool FsWriteFile(const std::string &path, std::string_view content);
  bool FsWriteFileBinary(const std::string &path, std::span<const U8> bytes);
  auto FsStat(const std::string &path) -> std::optional<FS::Entry>;
  // Whether there is an entry at `path`, a symlink that leads nowhere included.
  bool FsExists(const std::string &path);
  // Each returns "", or why it failed (see FS::IVFS).
  auto FsCreateDir(const std::string &path) -> std::string;
  auto FsRename(const std::string &from, const std::string &to) -> std::string;
  auto FsCopy(const std::string &from, const std::string &to) -> std::string;
  auto FsRemove(const std::string &path) -> std::string;

  // git.*
  auto GitStatus() -> std::optional<std::string>;
  auto GitDiff(const std::string &path = "", bool staged = false) -> std::optional<std::string>;
  auto GitCommits(int max_count = 20) -> std::optional<std::vector<struct GitCommitInfo>>;
  auto GitBranches(std::string &current_branch) -> std::optional<std::vector<std::string>>;
  bool GitSwitchBranch(const std::string &branch);
  bool GitStage(const std::string &path);
  bool GitUnstage(const std::string &path);
  bool GitStageAll();
  bool GitCommit(const std::string &message);

  // lsp.*
  auto LspOpen(const std::string &path, const std::string &content, const std::string &lang = "") -> std::optional<std::string>;
  bool LspChange(const std::string &session_id, const std::string &content);
  bool LspClose(const std::string &session_id);
  bool LspAttach(const std::string &session_id);
  auto LspComplete(const std::string &session_id, int line, int column) -> RefCnt<JsonDocument>;

  // Relay mode (see RedactorServer::LspSend): the caller's own LspClient talks
  // raw LSP; this carries it. LspOpenRelay opens the session without
  // sending didOpen (the relayed one does that).
  struct LspRelaySession
  {
    std::string session_id;
    std::string uri;      // the file, as the server's language server names it
    std::string root_uri; // the workspace root, same form
  };
  auto LspOpenRelay(const std::string &path) -> std::optional<LspRelaySession>;
  bool LspSend(const std::string &session_id, const std::string &message);
  // Answers the server couldn't push (see RedactorServer::LspPoll).
  auto LspPoll(const std::string &session_id) -> std::vector<std::string>;
  // Answers pushed for a session (lsp.message), called on the socket's thread.
  using LspMessageFn = std::function<void(const std::string &message)>;
  void SetLspMessageHandler(const std::string &session_id, LspMessageFn fn);
  void ClearLspMessageHandler(const std::string &session_id);
  bool IsDirect() const
  {
    std::lock_guard<std::mutex> lock(conn_mtx);
    return (bool)direct_dispatch;
  }
  std::mutex lsp_handlers_mtx;
  std::unordered_map<std::string, LspMessageFn> lsp_message_handlers;
  auto LspHover(const std::string &session_id, int line, int column) -> RefCnt<JsonDocument>;
  auto LspDefinition(const std::string &session_id, int line, int column) -> RefCnt<JsonDocument>;
  auto LspRename(const std::string &session_id, int line, int column, const std::string &new_name) -> RefCnt<JsonDocument>;
  auto LspDiagnostics(const std::string &session_id) -> std::optional<std::vector<LspDiagnostic>>;

  // dap.*
  auto DapStart(const std::string &path, const std::string &program = "", const std::vector<std::string> &args = {}, const std::string &cwd = "", const std::string &cpp_target = "") -> std::optional<std::string>;
  auto DapToggleBreakpoint(const std::string &session_id, const std::string &path, int line) -> std::optional<bool>;
  auto DapBreakpoints(const std::string &session_id, const std::string &path) -> std::optional<std::vector<int>>;
  bool DapContinue(const std::string &session_id);
  bool DapStepOver(const std::string &session_id);
  bool DapStepInto(const std::string &session_id);
  bool DapStepOut(const std::string &session_id);
  bool DapPause(const std::string &session_id);
  auto DapEvaluate(const std::string &session_id, const std::string &expr) -> std::optional<std::string>;
  auto DapState(const std::string &session_id) -> RefCnt<JsonDocument>;
  bool DapStop(const std::string &session_id);
  bool DapAttach(const std::string &session_id);

  // term.*
  auto TermStart(int cols = 80, int rows = 24) -> std::optional<std::string>;
  // Typing and resizing don't wait for the server (see CallAsync): true once
  // sent, and a failure is only logged.
  bool TermWrite(const std::string &session_id, const std::string &data);
  bool TermResize(const std::string &session_id, int cols, int rows);
  bool TermStop(const std::string &session_id);
  bool TermAttach(const std::string &session_id);

private:
  auto CallForError(const std::string &method, cJSON *params) -> std::string;
  void SetState(RemoteConnectionState new_state);
  // The socket's events, on its thread, whichever kind of socket it is.
  void OnSocketOpen();
  void OnSocketClose(int code, std::string_view reason);
  void OnSocketError(std::string_view reason);
  std::string BuildRequestJson(UZ id, const std::string &method, cJSON *params);
  bool SendSessionRequest(const std::string &method, const std::string &session_id);
  // The connection went: wakes the waiting Calls and fails the CallAsyncs.
  void FailPendingCalls();
  // Fails the CallAsyncs past their deadline.
  void ExpireAsyncCalls();
};
