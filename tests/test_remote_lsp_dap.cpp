#include "test_common.hpp"
#include "Redactor/RemoteClient.hpp"
#include "Redactor/RedactorServer.hpp"
#include "DAP/DapService.hpp"
#include <cassert>
#include <filesystem>
#include <fstream>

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
