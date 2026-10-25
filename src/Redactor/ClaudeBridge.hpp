#pragma once

#include <string>
#include <vector>
#include <memory>
#include "Basics/Box.hpp"
#include <mutex>
#include <functional>
#include <optional>

#if !defined(REDACTOR_WEB)
namespace ix {
  class WebSocketServer;
  class WebSocket;
}
#endif

struct cJSON;

// Delivers a tool call's result later (each string is one text content item),
// for tools that wait on the user, like openDiff.
using ClaudeToolReply = std::function<void(const std::vector<std::string> &texts)>;

struct ClaudeBridgeDelegates {
  std::function<std::string()> getCurrentSelection;
  std::function<std::string()> getOpenEditors;
  std::function<std::string()> getWorkspaceFolders;
  std::function<std::string(const std::string &uri)> getDiagnostics;
  std::function<std::string(const std::string &path, int line, int col)> openFile;
  // Shows the proposed contents for review; reply with {"FILE_SAVED", final
  // text}, {"DIFF_REJECTED"} or {"TAB_CLOSED"} once the user decides.
  std::function<void(const std::string &old_path, const std::string &new_path,
                     const std::string &new_contents, const std::string &tab_name,
                     ClaudeToolReply reply)> openDiff;
  std::function<std::string(const std::string &tab_name)> closeTab;
  std::function<std::string(const std::string &path)> saveDocument;
  std::function<std::string()> closeAllDiffTabs;
  std::function<std::string(const std::string &path, int line, int col)> findReferences;
  std::function<std::string(const std::string &path, int start_l, int start_c, int end_l, int end_c)> getCodeActions;
  std::function<std::string(const std::string &path)> formatDocument;
  std::function<std::string(const std::string &path, int line, int col, const std::string &new_name)> renameSymbol;
  std::function<std::string(const std::string &path, int line, int col)> getSignatureHelp;
  // Pull requests, read-only: gh runs on a worker thread and the reply carries
  // one text (JSON) when it has answered. There is deliberately no merge tool;
  // merging is the user's, from the Pull Requests sidebar.
  std::function<void(ClaudeToolReply reply)> getPullRequests;
  // The commands that would merge the stack up to PR number `upto`; runs none.
  std::function<void(int upto, ClaudeToolReply reply)> planPrMerge;
};

struct ClaudeBridge {
  int port = 0;
  std::string token;
  std::string lockfile_path;
  std::string workspace_dir;
  bool running = false;

  ClaudeBridgeDelegates delegates;

#if !defined(REDACTOR_WEB)
  Box<ix::WebSocketServer> server;
  std::weak_ptr<ix::WebSocket> active_client;
#endif
  mutable std::mutex mtx;

  // Messages arrive on ixwebsocket's thread but tools touch editor/LSP state,
  // so they are queued here and handled on the main thread by Update().
  struct InboxMessage {
#if !defined(REDACTOR_WEB)
    std::weak_ptr<ix::WebSocket> client;
#endif
    std::string raw;
  };
  std::vector<InboxMessage> inbox;
  std::mutex inbox_mtx;

  // Dedup state for selection_changed pushes, so we only notify on real change.
  bool has_last_selection = false;
  std::string last_selection_file;
  int last_selection_start_line = 0, last_selection_start_col = 0;
  int last_selection_end_line = 0, last_selection_end_col = 0;

  ClaudeBridge();
  ~ClaudeBridge();

  bool Start(const std::string &workspace_dir = "", int explicit_port = 0);
  void Stop();

  // Main thread, once per frame: handles queued JSON-RPC messages and replies.
  void Update();

  // Core JSON-RPC 2.0 / MCP handling
  // Returns the response to send now, or "" when there is none yet: a
  // notification, or a deferred tool (openDiff) that answers through
  // send_later. Without send_later, deferred tools answer immediately.
  std::string HandleJsonRpc(const std::string &raw_json,
                            std::function<void(const std::string &)> send_later = nullptr);

  // MCP Tools
  std::string ToolGetCurrentSelection();
  std::string ToolGetOpenEditors();
  std::string ToolGetWorkspaceFolders();
  std::string ToolGetDiagnostics(const std::string &uri_filter);
  std::string ToolOpenFile(const std::string &path, int line, int column);
  std::string ToolSaveDocument(const std::string &path);
  std::string ToolCloseTab(const std::string &tab_name);
  std::string ToolCloseAllDiffTabs();
  std::string ToolFindReferences(const std::string &path, int line, int column);
  std::string ToolGetCodeActions(const std::string &path, int start_l, int start_c, int end_l, int end_c);
  std::string ToolFormatDocument(const std::string &path);
  std::string ToolRenameSymbol(const std::string &path, int line, int column, const std::string &new_name);
  std::string ToolGetSignatureHelp(const std::string &path, int line, int column);

  // Whether a Claude Code client is connected to receive pushes.
  bool HasClient() const;
  // Server-initiated push notifications to the connected Claude Code client.
  // NotifySelectionChanged is deduped internally, so it is safe to call every frame.
  void NotifySelectionChanged(const std::string &file, int start_line, int start_col,
                               int end_line, int end_col, const std::string &selected_text);
  // Selection payload shared by the selection_changed push and the
  // getCurrentSelection tool. Lines/characters are 0-based.
  static cJSON *SelectionToJson(const std::string &file, int start_line, int start_col,
                                int end_line, int end_col, const std::string &selected_text);
  void NotifyAtMentioned(const std::string &file, int start_line, int end_line,
                          const std::string &selected_text);

private:
  // Takes ownership of params (may be nullptr).
  void SendNotification(const std::string &method, cJSON *params);
};
