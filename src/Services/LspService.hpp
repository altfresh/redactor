#pragma once

#include "LSP/LspClient.hpp"
#include "RemoteLspBridge.hpp"
#include "Basics/Box.hpp"
#include <functional>
#include <optional>
#include <unordered_map>
#include <vector>

// A language server, and the files it serves.
struct LspLaunch
{
  std::string name;
  std::unordered_map<std::string, std::string> lang_ids; // extension (".py") -> LSP languageId
  RefCnt<std::vector<std::string>> args;                 // the command line
  std::string label; // for showing: the program ("pyright-langserver"); empty: name
  // Files or folders marking a project's root folder ("Cargo.toml", ".git"):
  // the nearest folder above a file holding one is the root its server gets.
  // None found: the server runs without a root.
  std::vector<std::string> root_markers;
  // [lsp.<name>] format_on_save; unset: [editor] format_on_save.
  std::optional<bool> format_on_save;
};

// A [lsp.<name>] table from redactor.toml: a server of its own, or changes to
// a built-in one of the same name. Fields left empty keep the built-in's.
struct LspServerConfig
{
  std::string name;
  std::vector<std::string> command;
  std::vector<std::string> extensions;
  std::vector<std::string> root_markers;
  std::string language_id; // for all its extensions; empty: the usual one for each
  bool enabled = true;
  std::optional<bool> format_on_save; // unset: [editor] format_on_save

  bool operator==(const LspServerConfig &other) const = default;
};

struct RemoteClient;

struct LspService
{
  std::vector<LspLaunch> _launch;
  // One server process per server and project root.
  std::unordered_map<std::string, Box<LspClient>> _clients;
  // Remote mode: carries each file's process-less client over the remote
  // connection. After _clients on purpose: destroyed first, since a bridge
  // still forwards what its client has queued.
  std::unordered_map<std::string, Box<RemoteLspBridge>> _bridges;
  // File path -> its key in _clients (empty for none) and languageId, so
  // GetClient doesn't walk the folders above a file every time it's asked
  // (every frame).
  struct ClientKey
  {
    std::string key;
    std::string language_id;
  };
  std::unordered_map<std::string, ClientKey> _client_keys;

  RemoteClient *remote_client = nullptr;
  void SetRemoteClient(RemoteClient *client);
  // Stops the bridges (joining their threads, which call through
  // remote_client), keeping the client: for one about to reconnect, which
  // must not be replaced under them. GetClient opens new ones once it's
  // connected again.
  void DropRemoteBridges() { this->_bridges.clear(); }

  // [editor] format_on_save: for files whose server doesn't set its own.
  bool format_on_save = false;
  // Every server's LspClient::apply_edit. Unset: their edits are refused.
  std::function<bool(const LspWorkspaceEdit &edit)> apply_edit;

  // A server that exits (or can't start) is started again, and the documents
  // open on it are opened on the new one: after a pause, RESTART_DELAY_MS and
  // doubling with each restart, at most RESTART_MAX times in
  // RESTART_WINDOW_MS. One that exits more often than that stays stopped, and
  // its files go without a server. Until it's restarted, GetClient hands out
  // the exited client: its requests fail at once, and it keeps track of the
  // documents opened and closed meanwhile, to open on the new one.
  static constexpr UZ RESTART_MAX = 3;
  static constexpr U64 RESTART_DELAY_MS = 1000;
  static constexpr U64 RESTART_WINDOW_MS = 3 * 60'000;
  struct Restarts
  {
    std::vector<U64> times; // when it was restarted, the last RESTART_WINDOW_MS
    U64 due = 0;            // when the exited one is started again; 0: none waiting
    bool gave_up = false;
  };
  std::unordered_map<std::string, Restarts> _restarts; // by _clients key
  // Milliseconds, for the restart pauses; unset: SDL_GetTicks. Tests set their own.
  std::function<U64()> clock;
  // Tells the user a server exited and is being restarted (`failed` false),
  // or exited too often and stays stopped (true); once each time it exits.
  // Unset: it's only logged.
  std::function<void(const std::string &text, bool failed)> on_notice;

  LspService(std::vector<LspLaunch> launch) : _launch(std::move(launch)) {}
  // Its clients call back into it (apply_edit), so it stays where it is.
  LspService(LspService &&) = delete;
  LspService &operator=(LspService &&) = delete;

  auto GetClient(const std::string &path) -> LspClient*;
  // The server for files like `path`, whether or not it's running yet.
  auto GetLaunch(const std::string &path) const -> const LspLaunch*;
  // Whether saving `path` formats it first: its server's format_on_save,
  // else the default. False for files no server serves.
  auto FormatOnSave(const std::string &path) const -> bool;
  // Pumps every client; returns whether any produced a UI-visible change this
  // tick (so render-on-demand can repaint).
  auto Update() -> bool;
  // See Restarts. `in_use`: someone asks for the client now (GetClient);
  // else (Update) it's only restarted if documents are open on it. False:
  // it stays stopped, there's no client to hand out.
  auto _Revive(const std::string &key, LspClient &client, bool in_use) -> bool;
  auto _Restart(LspClient &client) -> void;
  auto _Now() const -> U64;
  // Every server's pending requests for `owner` (see LspClient), for an
  // owner going away.
  auto CancelRequests(const void *owner) -> void
  {
    for (auto &pair : _clients) {
      pair.second->CancelRequests(owner);
    }
  }
};

// The LSP languageId usually given to files with this extension (".rs" ->
// "rust"); empty if unknown.
auto LspLanguageId(std::string_view extension) -> std::string;

// The project root for `path`: the nearest folder above it holding one of
// `markers`, or empty. `exists` checks a path (injectable for tests).
auto LspFindRoot(std::string_view path, const std::vector<std::string> &markers,
                 const std::function<bool(const std::string &)> &exists) -> std::string;

// Where `program` would be run from: a path containing a separator as is,
// else the first match on PATH (with PATHEXT on Windows). Empty if none.
auto LspFindExecutable(std::string_view program) -> std::string;

// The built-in servers, each the first of its alternatives that is installed
// (on PATH), with the config's changes and additions; user-defined servers
// come first, so they win an extension a built-in also serves. `find` locates
// an executable (injectable for tests).
auto LspLaunches(const std::vector<LspServerConfig> &config,
                 const std::function<std::string(std::string_view)> &find = LspFindExecutable)
    -> std::vector<LspLaunch>;

// The one language-server launch table the app knows about, shared by
// every LspService instance (the windowed app's and RedactorServer's
// --serve one) so they can't drift apart into two different sets of
// configured language servers. The built-ins only; see LspLaunches.
auto DefaultLspLaunches() -> std::vector<LspLaunch>;
