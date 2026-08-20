#pragma once

#include <string>
#include <vector>
#include <memory>
#include <mutex>
#include <functional>
#include <optional>

#if !defined(REDACTOR_WEB)
namespace ix {
  class WebSocketServer;
}
#endif

struct ClaudeBridgeDelegates {
  std::function<std::string()> getCurrentSelection;
  std::function<std::string()> getOpenEditors;
  std::function<std::string()> getWorkspaceFolders;
  std::function<std::string(const std::string &uri)> getDiagnostics;
  std::function<std::string(const std::string &path, int line, int col)> openFile;
  std::function<std::string(const std::string &path, const std::string &new_content)> openDiff;
  std::function<std::string(const std::string &path)> saveDocument;
};

struct ClaudeBridge {
  int port = 0;
  std::string token;
  std::string lockfile_path;
  std::string workspace_dir;
  bool running = false;

  ClaudeBridgeDelegates delegates;

#if !defined(REDACTOR_WEB)
  std::unique_ptr<ix::WebSocketServer> server;
#endif
  mutable std::mutex mtx;

  ClaudeBridge();
  ~ClaudeBridge();

  bool Start(const std::string &workspace_dir = "", int explicit_port = 0);
  void Stop();

  // Core JSON-RPC 2.0 / MCP handling
  std::string HandleJsonRpc(const std::string &raw_json);

  // MCP Tools
  std::string ToolGetCurrentSelection();
  std::string ToolGetOpenEditors();
  std::string ToolGetWorkspaceFolders();
  std::string ToolGetDiagnostics(const std::string &uri_filter);
  std::string ToolOpenFile(const std::string &path, int line, int column);
  std::string ToolOpenDiff(const std::string &path, const std::string &new_content);
  std::string ToolSaveDocument(const std::string &path);
};
