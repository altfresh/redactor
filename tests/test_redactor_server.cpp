#include "test_common.hpp"
#include "test_git_repo.hpp"
#include "Redactor/RedactorServer.hpp"
#include "Services/GitService.hpp"
#include "LSP/LspClient.hpp"
#include "Basics/Base64.hpp"
#include "Basics/FS.hpp"
#include "cJSON.h"
#include <ixwebsocket/IXHttpClient.h>
#include <ixwebsocket/IXWebSocket.h>
#include "Basics/QueryParam.hpp"
#include <atomic>
#include <cassert>
#include <cstdlib>
#include <string>
#include <fstream>
#include <iterator>
#include <regex>
#include <set>
#include <filesystem>
#include <thread>
#include <chrono>
#ifndef _WIN32
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

static std::string JsonRpcRequest(int id, const std::string &method, const std::string &params_json = "")
{
  std::string req = "{\"jsonrpc\":\"2.0\",\"id\":" + std::to_string(id) +
    ",\"method\":\"" + method + "\"";
  if (!params_json.empty()) req += ",\"params\":" + params_json;
  req += "}";
  return req;
}

// Returns the parsed "result" object on success (caller owns it via the
// returned root), or nullptr if the response carried an "error". Sets
// error_code when it did.
static cJSON *ParseResultOrError(const std::string &response, cJSON **root_out, int *error_code = nullptr)
{
  cJSON *root = cJSON_Parse(response.c_str());
  assert(root != nullptr);
  *root_out = root;
  cJSON *err = cJSON_GetObjectItem(root, "error");
  if (err) {
    if (error_code) *error_code = cJSON_GetObjectItem(err, "code")->valueint;
    return nullptr;
  }
  return cJSON_GetObjectItem(root, "result");
}

void test_base64()
{
  // 1. Round-trip every byte value, so no byte (including embedded NUL) is lost.
  std::vector<U8> all_bytes;
  for (int i = 0; i < 256; i++) all_bytes.push_back((U8)i);
  std::string encoded = Base64::Encode(all_bytes);
  auto decoded = Base64::Decode(encoded);
  assert(decoded.has_value());
  assert(*decoded == all_bytes);

  // 2. Empty input
  assert(Base64::Encode({}).empty());
  auto empty_decoded = Base64::Decode("");
  assert(empty_decoded.has_value() && empty_decoded->empty());

  // 3. Known vector
  std::string text = "hello world";
  std::vector<U8> text_bytes(text.begin(), text.end());
  assert(Base64::Encode(text_bytes) == "aGVsbG8gd29ybGQ=");
  auto text_decoded = Base64::Decode("aGVsbG8gd29ybGQ=");
  assert(text_decoded.has_value());
  assert(std::string(text_decoded->begin(), text_decoded->end()) == text);

  // 4. Invalid characters are rejected, not silently skipped
  assert(!Base64::Decode("not!!valid@@").has_value());
}
REGISTER_TEST(test_base64);

void test_redactor_server_fs()
{
  namespace fs = std::filesystem;
  fs::path root = fs::temp_directory_path() / "redactor server test fs";
  fs::remove_all(root);
  fs::create_directories(root / "subdir");
  std::ofstream(root / "top.txt", std::ios::binary) << "top level\n";
  std::ofstream(root / "subdir" / "nested.txt", std::ios::binary) << "nested\n";

  RedactorServer srv;
  srv.workspace_dir = fs::weakly_canonical(root).string();

  // 1. ResolveWorkspacePath: inside root (relative and absolute) is accepted...
  assert(srv.ResolveWorkspacePath("top.txt").has_value());
  assert(srv.ResolveWorkspacePath((root / "subdir" / "nested.txt").string()).has_value());
  assert(srv.ResolveWorkspacePath(".").has_value());
  // ...escapes are rejected, including ones that only escape via ".." segments
  // or an absolute path pointing outside the root entirely.
  assert(!srv.ResolveWorkspacePath("../outside.txt").has_value());
  assert(!srv.ResolveWorkspacePath("subdir/../../outside.txt").has_value());
  assert(!srv.ResolveWorkspacePath("/etc/passwd").has_value());

  // 2. fs.listDir on the root
  {
    cJSON *root_json = nullptr;
    std::string resp = srv.HandleJsonRpc(JsonRpcRequest(1, "fs.listDir", "{\"path\":\".\"}"));
    cJSON *result = ParseResultOrError(resp, &root_json);
    assert(result != nullptr);
    cJSON *entries = cJSON_GetObjectItem(result, "entries");
    assert(entries != nullptr && cJSON_GetArraySize(entries) == 2);
    bool saw_top = false, saw_subdir = false;
    for (int i = 0; i < cJSON_GetArraySize(entries); i++) {
      cJSON *e = cJSON_GetArrayItem(entries, i);
      std::string p = cJSON_GetObjectItem(e, "path")->valuestring;
      bool is_dir = cJSON_IsTrue(cJSON_GetObjectItem(e, "isDir"));
      if (p == "top.txt") { saw_top = true; assert(!is_dir); }
      if (p == "subdir") { saw_subdir = true; assert(is_dir); }
    }
    assert(saw_top && saw_subdir);
    cJSON_Delete(root_json);
  }

  // 3. fs.readFile on a tracked file
  {
    cJSON *root_json = nullptr;
    std::string resp = srv.HandleJsonRpc(JsonRpcRequest(2, "fs.readFile", "{\"path\":\"top.txt\"}"));
    cJSON *result = ParseResultOrError(resp, &root_json);
    assert(result != nullptr);
    std::string b64 = cJSON_GetObjectItem(result, "content")->valuestring;
    auto decoded = Base64::Decode(b64);
    assert(decoded.has_value());
    assert(std::string(decoded->begin(), decoded->end()) == "top level\n");
    cJSON_Delete(root_json);
  }

  // 4. fs.writeFile with binary content (embedded NUL), then read it back —
  // proves the base64 round-trip is binary-safe, not just for text.
  {
    std::vector<U8> binary_content = {'a', 'b', 0x00, 'c', 0xFF, 0x01};
    std::string b64_in = Base64::Encode(binary_content);
    std::string write_params = "{\"path\":\"subdir/binary.dat\",\"content\":\"" + b64_in + "\"}";

    cJSON *root_json = nullptr;
    std::string write_resp = srv.HandleJsonRpc(JsonRpcRequest(3, "fs.writeFile", write_params));
    cJSON *write_result = ParseResultOrError(write_resp, &root_json);
    assert(write_result != nullptr);
    assert(cJSON_IsTrue(cJSON_GetObjectItem(write_result, "success")));
    cJSON_Delete(root_json);

    root_json = nullptr;
    std::string read_resp = srv.HandleJsonRpc(JsonRpcRequest(4, "fs.readFile", "{\"path\":\"subdir/binary.dat\"}"));
    cJSON *read_result = ParseResultOrError(read_resp, &root_json);
    assert(read_result != nullptr);
    std::string b64_out = cJSON_GetObjectItem(read_result, "content")->valuestring;
    auto decoded = Base64::Decode(b64_out);
    assert(decoded.has_value());
    assert(*decoded == binary_content);
    cJSON_Delete(root_json);
  }

  // 5. fs.writeFile rejects a path that escapes the workspace root
  {
    cJSON *root_json = nullptr;
    int code = 0;
    std::string resp = srv.HandleJsonRpc(JsonRpcRequest(5, "fs.writeFile",
      "{\"path\":\"../escaped.txt\",\"content\":\"AAAA\"}"));
    cJSON *result = ParseResultOrError(resp, &root_json, &code);
    assert(result == nullptr);
    assert(code == -32001);
    cJSON_Delete(root_json);
    assert(!fs::exists(root.parent_path() / "escaped.txt"));
  }

  // 6. fs.stat: existing file vs missing file
  {
    cJSON *root_json = nullptr;
    std::string resp = srv.HandleJsonRpc(JsonRpcRequest(6, "fs.stat", "{\"path\":\"top.txt\"}"));
    cJSON *result = ParseResultOrError(resp, &root_json);
    assert(result != nullptr);
    assert(cJSON_IsTrue(cJSON_GetObjectItem(result, "exists")));
    assert(!cJSON_IsTrue(cJSON_GetObjectItem(result, "isDir")));
    assert(cJSON_IsNumber(cJSON_GetObjectItem(result, "mtimeMs")));
    cJSON_Delete(root_json);

    root_json = nullptr;
    resp = srv.HandleJsonRpc(JsonRpcRequest(7, "fs.stat", "{\"path\":\"does-not-exist.txt\"}"));
    result = ParseResultOrError(resp, &root_json);
    assert(result != nullptr);
    assert(!cJSON_IsTrue(cJSON_GetObjectItem(result, "exists")));
    cJSON_Delete(root_json);
  }

  // 7. Protocol edge cases: unknown method, parse error, notification (no id)
  {
    cJSON *root_json = nullptr;
    int code = 0;
    std::string resp = srv.HandleJsonRpc(JsonRpcRequest(8, "fs.bogusMethod"));
    cJSON *result = ParseResultOrError(resp, &root_json, &code);
    assert(result == nullptr);
    assert(code == -32601);
    cJSON_Delete(root_json);

    root_json = nullptr;
    resp = srv.HandleJsonRpc("not json at all");
    result = ParseResultOrError(resp, &root_json, &code);
    assert(result == nullptr);
    assert(code == -32700);
    cJSON_Delete(root_json);

    assert(srv.HandleJsonRpc("{\"jsonrpc\":\"2.0\",\"method\":\"fs.stat\",\"params\":{\"path\":\".\"}}").empty());
  }
}
REGISTER_TEST(test_redactor_server_fs);

void test_redactor_server_git()
{
  namespace fs = std::filesystem;
  fs::path repo = TestGitInit("redactor server test git");

  RedactorServer srv;
  srv.workspace_dir = fs::weakly_canonical(repo).string();

  std::ofstream(repo / "tracked.txt", std::ios::binary) << "one\n";

  // 1. git.status shows the new file as untracked
  {
    cJSON *root_json = nullptr;
    std::string resp = srv.HandleJsonRpc(JsonRpcRequest(1, "git.status"));
    cJSON *result = ParseResultOrError(resp, &root_json);
    assert(result != nullptr);
    cJSON *files = cJSON_GetObjectItem(result, "files");
    assert(files != nullptr && cJSON_GetArraySize(files) == 1);
    cJSON *f = cJSON_GetArrayItem(files, 0);
    assert(std::string(cJSON_GetObjectItem(f, "path")->valuestring) == "tracked.txt");
    assert(std::string(cJSON_GetObjectItem(f, "state")->valuestring) == "untracked");
    cJSON_Delete(root_json);
  }

  // 2. git.stage, then commit
  {
    cJSON *root_json = nullptr;
    std::string resp = srv.HandleJsonRpc(JsonRpcRequest(2, "git.stage", "{\"path\":\"tracked.txt\"}"));
    cJSON *result = ParseResultOrError(resp, &root_json);
    assert(result != nullptr && cJSON_IsTrue(cJSON_GetObjectItem(result, "success")));
    cJSON_Delete(root_json);

    root_json = nullptr;
    resp = srv.HandleJsonRpc(JsonRpcRequest(3, "git.commit", "{\"message\":\"first commit\"}"));
    result = ParseResultOrError(resp, &root_json);
    assert(result != nullptr && cJSON_IsTrue(cJSON_GetObjectItem(result, "success")));
    cJSON_Delete(root_json);
  }

  // 3. git.commits reflects the commit just made
  {
    cJSON *root_json = nullptr;
    std::string resp = srv.HandleJsonRpc(JsonRpcRequest(4, "git.commits", "{\"maxCount\":5}"));
    cJSON *result = ParseResultOrError(resp, &root_json);
    assert(result != nullptr);
    cJSON *commits = cJSON_GetObjectItem(result, "commits");
    assert(commits != nullptr && cJSON_GetArraySize(commits) == 1);
    assert(std::string(cJSON_GetObjectItem(cJSON_GetArrayItem(commits, 0), "summary")->valuestring) == "first commit");
    cJSON_Delete(root_json);
  }

  // 4. Modify the file and check git.diff picks it up unstaged
  std::ofstream(repo / "tracked.txt", std::ios::binary) << "one\ntwo\n";
  {
    cJSON *root_json = nullptr;
    std::string resp = srv.HandleJsonRpc(JsonRpcRequest(5, "git.diff", "{\"path\":\"tracked.txt\"}"));
    cJSON *result = ParseResultOrError(resp, &root_json);
    assert(result != nullptr);
    std::string diff = cJSON_GetObjectItem(result, "diff")->valuestring;
    assert(diff.find("+two") != std::string::npos);
    cJSON_Delete(root_json);
  }

  // 5. git.stage then git.unstage round-trips cleanly
  {
    cJSON *root_json = nullptr;
    std::string resp = srv.HandleJsonRpc(JsonRpcRequest(6, "git.stage", "{\"path\":\"tracked.txt\"}"));
    cJSON *result = ParseResultOrError(resp, &root_json);
    assert(result != nullptr && cJSON_IsTrue(cJSON_GetObjectItem(result, "success")));
    cJSON_Delete(root_json);

    root_json = nullptr;
    resp = srv.HandleJsonRpc(JsonRpcRequest(7, "git.unstage", "{\"path\":\"tracked.txt\"}"));
    result = ParseResultOrError(resp, &root_json);
    assert(result != nullptr && cJSON_IsTrue(cJSON_GetObjectItem(result, "success")));
    cJSON_Delete(root_json);
  }

  // 6. git.status on a non-repo workspace reports the expected error
  {
    fs::path plain = fs::temp_directory_path() / "redactor server test git no repo";
    fs::remove_all(plain);
    fs::create_directories(plain);
    RedactorServer plain_srv;
    plain_srv.workspace_dir = fs::weakly_canonical(plain).string();

    cJSON *root_json = nullptr;
    int code = 0;
    std::string resp = plain_srv.HandleJsonRpc(JsonRpcRequest(8, "git.status"));
    cJSON *result = ParseResultOrError(resp, &root_json, &code);
    assert(result == nullptr);
    assert(code == -32003);
    cJSON_Delete(root_json);
  }
}
REGISTER_TEST(test_redactor_server_git);

// No real language server involved: exercises every lsp.* error path that
// doesn't need a working subprocess (missing params, unmapped extension,
// unknown session id) — deterministic, no external dependency.
void test_redactor_server_lsp_errors()
{
  namespace fs = std::filesystem;
  fs::path root = fs::temp_directory_path() / "redactor server test lsp errors";
  fs::remove_all(root);
  fs::create_directories(root);
  std::ofstream(root / "notes.zzz", std::ios::binary) << "no language server maps this extension\n";

  RedactorServer srv;
  srv.workspace_dir = fs::weakly_canonical(root).string();

  // 1. lsp.open on an extension nothing in DefaultLspLaunches() covers
  {
    cJSON *root_json = nullptr;
    int code = 0;
    std::string resp = srv.HandleJsonRpc(JsonRpcRequest(1, "lsp.open", "{\"path\":\"notes.zzz\",\"content\":\"x\"}"));
    cJSON *result = ParseResultOrError(resp, &root_json, &code);
    assert(result == nullptr);
    assert(code == -32005);
    cJSON_Delete(root_json);
    assert(srv.lsp_sessions.empty()); // nothing left behind on failure
  }

  // 2. lsp.open path escape is rejected the same way fs.* rejects it
  {
    cJSON *root_json = nullptr;
    int code = 0;
    std::string resp = srv.HandleJsonRpc(JsonRpcRequest(2, "lsp.open", "{\"path\":\"../escaped.cpp\",\"content\":\"x\"}"));
    cJSON *result = ParseResultOrError(resp, &root_json, &code);
    assert(result == nullptr);
    assert(code == -32001);
    cJSON_Delete(root_json);
  }

  // 3. lsp.change/close/diagnostics/attach/complete/hover/definition/rename
  // on a session id that was never issued
  for (const char *method : {"lsp.change", "lsp.close", "lsp.diagnostics", "lsp.attach",
                             "lsp.complete", "lsp.hover", "lsp.definition", "lsp.rename"}) {
    cJSON *root_json = nullptr;
    int code = 0;
    std::string resp = srv.HandleJsonRpc(JsonRpcRequest(3, method,
      "{\"sessionId\":\"does-not-exist\",\"line\":0,\"column\":0,\"newName\":\"x\"}"));
    cJSON *result = ParseResultOrError(resp, &root_json, &code);
    assert(result == nullptr);
    assert(code == -32006);
    cJSON_Delete(root_json);
  }

  // 4. Missing required params
  {
    cJSON *root_json = nullptr;
    int code = 0;
    std::string resp = srv.HandleJsonRpc(JsonRpcRequest(4, "lsp.open", "{}"));
    cJSON *result = ParseResultOrError(resp, &root_json, &code);
    assert(result == nullptr);
    assert(code == -32602);
    cJSON_Delete(root_json);
  }
}
REGISTER_TEST(test_redactor_server_lsp_errors);

// Session bookkeeping (grace-period orphan/reclaim/sweep) without a real
// language server: LspClient's constructor spawns whatever process `args`
// names, but nothing here depends on that process actually speaking LSP —
// `cat` just needs to exist and be safely destructible, so this is
// deterministic and has no dependency on clangd/vtsls being installed.
void test_redactor_server_lsp_session_lifecycle()
{
  namespace fs = std::filesystem;
  fs::path root = fs::temp_directory_path() / "redactor server test lsp lifecycle";
  fs::remove_all(root);
  fs::create_directories(root);
  fs::path file = root / "main.cpp";
  std::ofstream(file, std::ios::binary) << "int main() { return 0; }\n";

  RedactorServer srv;
  srv.workspace_dir = fs::weakly_canonical(root).string();

#ifdef _WIN32
  LspClient fake_client({"cmd", "/C", "more"});
#else
  LspClient fake_client({"cat"});
#endif

  std::string session_id = "test-session-1";
  Box<LspSession> session = Box<LspSession>::Make();
  session->connection_id = "conn-A";
  session->service_connection_id = "conn-A";
  session->path = fs::weakly_canonical(file).string();
  session->uri = NormalizePath(session->path);
  session->client = &fake_client;
  srv.lsp_sessions.emplace(session_id, std::move(session));

  // A fake (never-GetClient()'d, so nothing spawned) LspService bucket,
  // as if lsp.open had created it for "conn-A" — needed to check
  // PumpSessions' service-sweep (see LspSession's comment on why an
  // LspService can outlive the connection that created it).
  srv.lsp_services.emplace("conn-A", Box<LspService>::Make(std::vector<LspLaunch>{}));

  // 1. A different connection closing doesn't touch this session
  srv.OnConnectionClosed("conn-unrelated");
  assert(!srv.lsp_sessions.at(session_id)->orphaned);
  assert(srv.lsp_sessions.at(session_id)->connection_id == "conn-A");

  // 2. Its owning connection closing orphans it (kept, not dropped)
  srv.OnConnectionClosed("conn-A");
  assert(srv.lsp_sessions.count(session_id) == 1);
  assert(srv.lsp_sessions.at(session_id)->orphaned);
  assert(srv.lsp_sessions.at(session_id)->connection_id.empty());

  // 3. A reconnecting client can reclaim it via lsp.attach before the grace
  // period elapses
  {
    cJSON *root_json = nullptr;
    std::string resp = srv.HandleJsonRpc(
      JsonRpcRequest(1, "lsp.attach", "{\"sessionId\":\"" + session_id + "\"}"), "conn-B");
    cJSON *result = ParseResultOrError(resp, &root_json);
    assert(result != nullptr);
    assert(cJSON_IsTrue(cJSON_GetObjectItem(result, "success")));
    cJSON_Delete(root_json);
  }
  assert(!srv.lsp_sessions.at(session_id)->orphaned);
  assert(srv.lsp_sessions.at(session_id)->connection_id == "conn-B");

  // 4. A second session sharing the same service_connection_id ("conn-A",
  // the service's stable creation-time key — session_id here is now
  // reattached to conn-B, but its *service* is still the "conn-A" bucket,
  // exactly the drift LspSession's comment describes) keeps the service
  // bucket alive even after the first session expires.
  std::string session_id_2 = "test-session-2";
  Box<LspSession> session2 = Box<LspSession>::Make();
  session2->connection_id = "conn-A";
  session2->service_connection_id = "conn-A";
  session2->path = fs::weakly_canonical(file).string();
  session2->uri = NormalizePath(session2->path);
  session2->client = &fake_client;
  srv.lsp_sessions.emplace(session_id_2, std::move(session2));

  srv.OnConnectionClosed("conn-B"); // orphans session_id (still on conn-B from step 3)
  srv.lsp_sessions.at(session_id)->orphaned_at =
    std::chrono::steady_clock::now() - std::chrono::seconds(RedactorServer::kLspSessionGraceSeconds + 1);
  srv.PumpSessions();
  assert(srv.lsp_sessions.count(session_id) == 0);       // expired and swept
  assert(srv.lsp_sessions.count(session_id_2) == 1);     // untouched, different session
  assert(srv.lsp_services.count("conn-A") == 1);         // bucket survives: session_id_2 still references it

  // 5. Once the last referencing session is also gone, the bucket follows
  srv.OnConnectionClosed("conn-A");
  srv.lsp_sessions.at(session_id_2)->orphaned_at =
    std::chrono::steady_clock::now() - std::chrono::seconds(RedactorServer::kLspSessionGraceSeconds + 1);
  srv.PumpSessions();
  assert(srv.lsp_sessions.count(session_id_2) == 0);
  assert(srv.lsp_services.count("conn-A") == 0);
}
REGISTER_TEST(test_redactor_server_lsp_session_lifecycle);

// Real end-to-end pass with clangd, if it's installed. Unlike git (assumed
// present for a dev repo), a language server is an optional dependency, so
// this guards itself instead of failing the suite when clangd is absent.
void test_redactor_server_lsp_with_clangd()
{
  if (std::system("clangd --version > /dev/null 2>&1") != 0) TestSkip("clangd not installed");

  // Deliberately has a space: clangd percent-encodes diagnostic URIs
  // (%20) and, since NormalizePath now does too (see LspClient.cpp's
  // _EncodePercent), the session's uri and the diagnostic's uri should
  // match byte-for-byte on RedactorServer::LspDiagnostics's exact-string
  // comparison. This is the exact path shape that exposed the bug before
  // the fix — kept this way on purpose so a regression here fails loudly.
  namespace fs = std::filesystem;
  fs::path root = fs::temp_directory_path() / "redactor server test lsp clangd";
  fs::remove_all(root);
  fs::create_directories(root);
  fs::path file = root / "main.cpp";
  // A syntax error clangd flags without needing a compile_commands.json.
  const std::string broken_source = "int main() { retrun 0 }\n";
  std::ofstream(file, std::ios::binary) << broken_source;

  RedactorServer srv;
  srv.workspace_dir = fs::weakly_canonical(root).string();

  std::string session_id;
  {
    cJSON *root_json = nullptr;
    std::string resp = srv.HandleJsonRpc(
      JsonRpcRequest(1, "lsp.open", "{\"path\":\"main.cpp\",\"content\":\"" + broken_source.substr(0, broken_source.size() - 1) + "\\n\"}"),
      "conn-clangd");
    cJSON *result = ParseResultOrError(resp, &root_json);
    assert(result != nullptr);
    assert(std::string(cJSON_GetObjectItem(result, "languageId")->valuestring) == "cpp");
    session_id = cJSON_GetObjectItem(result, "sessionId")->valuestring;
    cJSON_Delete(root_json);
  }

  // Pump until clangd publishes diagnostics or a generous timeout elapses —
  // this is a real subprocess handshake + parse, not instant.
  bool saw_diagnostic = false;
  auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(15);
  while (std::chrono::steady_clock::now() < deadline) {
    srv.PumpSessions();

    cJSON *root_json = nullptr;
    std::string resp = srv.HandleJsonRpc(JsonRpcRequest(2, "lsp.diagnostics", "{\"sessionId\":\"" + session_id + "\"}"));
    cJSON *result = ParseResultOrError(resp, &root_json);
    assert(result != nullptr);
    cJSON *diags = cJSON_GetObjectItem(result, "diagnostics");
    if (diags && cJSON_GetArraySize(diags) > 0) {
      saw_diagnostic = true;
      cJSON_Delete(root_json);
      break;
    }
    cJSON_Delete(root_json);
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
  }
  assert(saw_diagnostic);

  // lsp.hover / lsp.complete / lsp.definition: real round trips against
  // clangd. Not asserting on specific content (fragile across clangd
  // versions without a compile_commands.json) — just that each completes
  // and comes back in the expected shape, proving a real response reaches
  // its request's callback (matched by id, LspClient.hpp/.cpp) rather than
  // the wait hanging to the timeout.
  {
    cJSON *root_json = nullptr;
    std::string resp = srv.HandleJsonRpc(JsonRpcRequest(4, "lsp.hover", "{\"sessionId\":\"" + session_id + "\",\"line\":0,\"column\":0}"));
    cJSON *result = ParseResultOrError(resp, &root_json);
    assert(result != nullptr);
    assert(cJSON_HasObjectItem(result, "text"));
    cJSON_Delete(root_json);
  }
  {
    cJSON *root_json = nullptr;
    std::string resp = srv.HandleJsonRpc(JsonRpcRequest(5, "lsp.complete", "{\"sessionId\":\"" + session_id + "\",\"line\":0,\"column\":4}"));
    cJSON *result = ParseResultOrError(resp, &root_json);
    assert(result != nullptr);
    cJSON *items = cJSON_GetObjectItem(result, "items");
    assert(items != nullptr && cJSON_IsArray(items));
    cJSON_Delete(root_json);
  }
  {
    cJSON *root_json = nullptr;
    std::string resp = srv.HandleJsonRpc(JsonRpcRequest(6, "lsp.definition", "{\"sessionId\":\"" + session_id + "\",\"line\":0,\"column\":4}"));
    cJSON *result = ParseResultOrError(resp, &root_json);
    assert(result != nullptr); // available:false/null "path" is a fine outcome here; a timeout error is not
    cJSON_Delete(root_json);
  }

  // Per-connection isolation: a second connection opening the SAME file
  // gets its OWN LspService (and clangd process) — this is the fix for
  // the race M2 flagged as the reason completion/hover/definition/rename
  // weren't exposed. Not waiting for the second clangd to finish starting
  // (not needed — GetClient() constructs the LspClient object, and thus
  // assigns it a distinct address, synchronously; only the process spawn
  // itself is asynchronous).
  std::string session_id_2;
  {
    cJSON *root_json = nullptr;
    std::string resp = srv.HandleJsonRpc(
      JsonRpcRequest(7, "lsp.open", "{\"path\":\"main.cpp\",\"content\":\"" + broken_source.substr(0, broken_source.size() - 1) + "\\n\"}"),
      "conn-clangd-2");
    cJSON *result = ParseResultOrError(resp, &root_json);
    assert(result != nullptr);
    session_id_2 = cJSON_GetObjectItem(result, "sessionId")->valuestring;
    cJSON_Delete(root_json);
  }
  assert(srv.lsp_services.size() == 2);
  assert(srv.lsp_services.count("conn-clangd") == 1);
  assert(srv.lsp_services.count("conn-clangd-2") == 1);
  assert(srv.lsp_sessions.at(session_id)->client != srv.lsp_sessions.at(session_id_2)->client);

  {
    cJSON *root_json = nullptr;
    std::string resp = srv.HandleJsonRpc(JsonRpcRequest(8, "lsp.close", "{\"sessionId\":\"" + session_id_2 + "\"}"));
    cJSON *result = ParseResultOrError(resp, &root_json);
    assert(result != nullptr && cJSON_IsTrue(cJSON_GetObjectItem(result, "success")));
    cJSON_Delete(root_json);
  }

  cJSON *root_json = nullptr;
  std::string resp = srv.HandleJsonRpc(JsonRpcRequest(9, "lsp.close", "{\"sessionId\":\"" + session_id + "\"}"));
  cJSON *result = ParseResultOrError(resp, &root_json);
  assert(result != nullptr && cJSON_IsTrue(cJSON_GetObjectItem(result, "success")));
  cJSON_Delete(root_json);
  assert(srv.lsp_sessions.empty());

  // Both sessions closed explicitly (not expired), so PumpSessions' service
  // sweep needs one tick to notice neither lsp_services bucket is
  // referenced any more.
  srv.PumpSessions();
  assert(srv.lsp_services.empty());
}
REGISTER_TEST(test_redactor_server_lsp_with_clangd);

// Deterministic dap.* error paths — no adapter dependency for most of
// them. The "no adapter installed" case is only meaningful (and only
// asserted) when lldb-dap genuinely isn't on PATH, same guard style as
// the clangd test below: a debugger is an optional dependency, not
// something to assume present the way git is.
void test_redactor_server_dap_errors()
{
  namespace fs = std::filesystem;
  fs::path root = fs::temp_directory_path() / "redactor_server_test_dap_errors";
  fs::remove_all(root);
  fs::create_directories(root);
  std::ofstream(root / "main.cpp", std::ios::binary) << "int main() { return 0; }\n";

  RedactorServer srv;
  srv.workspace_dir = fs::weakly_canonical(root).string();

  // 1. Neither 'path' nor 'program' given
  {
    cJSON *root_json = nullptr;
    int code = 0;
    std::string resp = srv.HandleJsonRpc(JsonRpcRequest(1, "dap.start", "{}"));
    cJSON *result = ParseResultOrError(resp, &root_json, &code);
    assert(result == nullptr);
    assert(code == -32602);
    cJSON_Delete(root_json);
  }

  // 2. path escapes the workspace root
  {
    cJSON *root_json = nullptr;
    int code = 0;
    std::string resp = srv.HandleJsonRpc(JsonRpcRequest(2, "dap.start", "{\"path\":\"../escaped.cpp\"}"));
    cJSON *result = ParseResultOrError(resp, &root_json, &code);
    assert(result == nullptr);
    assert(code == -32001);
    cJSON_Delete(root_json);
  }

  // 3. dap.start succeeds even with no adapter installed at all: DapClient::
  // Start() only confirms its I/O thread spawned (see DapClient.cpp) — the
  // actual adapter process launch happens asynchronously on that thread,
  // so DapStart's -32007 path only fires for the narrow synchronous
  // precondition DapService::StartDebugging itself checks (empty adapter
  // args, which DetectAdapter's fallback never actually produces), not
  // "adapter binary doesn't exist". A real launch failure only surfaces
  // later, by polling dap.state. Confirmed by asserting success here
  // rather than assuming (wrongly, on an earlier version of this test)
  // that it fails synchronously.
  {
    cJSON *root_json = nullptr;
    std::string resp = srv.HandleJsonRpc(JsonRpcRequest(3, "dap.start", "{\"path\":\"main.cpp\",\"cppDebugTarget\":\"main.cpp\"}"));
    cJSON *result = ParseResultOrError(resp, &root_json);
    assert(result != nullptr);
    std::string session_id = cJSON_GetObjectItem(result, "sessionId")->valuestring;
    cJSON_Delete(root_json);

    root_json = nullptr;
    resp = srv.HandleJsonRpc(JsonRpcRequest(3, "dap.stop", "{\"sessionId\":\"" + session_id + "\"}"));
    result = ParseResultOrError(resp, &root_json);
    assert(result != nullptr && cJSON_IsTrue(cJSON_GetObjectItem(result, "success")));
    cJSON_Delete(root_json);
  }
  assert(srv.dap_sessions.empty());

  // 4. Every other dap.* call on a session id that was never issued
  for (const char *method : {"dap.toggleBreakpoint", "dap.continue", "dap.stepOver",
                             "dap.stepInto", "dap.stepOut", "dap.pause", "dap.evaluate",
                             "dap.state", "dap.stop", "dap.attach"}) {
    cJSON *root_json = nullptr;
    int code = 0;
    std::string params = std::string("{\"sessionId\":\"does-not-exist\",\"path\":\"main.cpp\",\"line\":1,")
      + "\"expression\":\"1\"}";
    std::string resp = srv.HandleJsonRpc(JsonRpcRequest(4, method, params));
    cJSON *result = ParseResultOrError(resp, &root_json, &code);
    assert(result == nullptr);
    assert(code == -32006);
    cJSON_Delete(root_json);
  }
}
REGISTER_TEST(test_redactor_server_dap_errors);

// Session bookkeeping (grace-period orphan/reclaim/sweep) with a never-
// started DapService — its destructor (StopDebugging) is a safe no-op
// when nothing was ever launched, so this needs no adapter at all.
void test_redactor_server_dap_session_lifecycle()
{
  RedactorServer srv;
  srv.workspace_dir = std::filesystem::temp_directory_path().string();

  std::string session_id = "test-dap-session-1";
  Box<DapSession> session = Box<DapSession>::Make();
  session->connection_id = "conn-A";
  session->service = Box<DapService>::Make();
  srv.dap_sessions.emplace(session_id, std::move(session));

  srv.OnConnectionClosed("conn-unrelated");
  assert(!srv.dap_sessions.at(session_id)->orphaned);

  srv.OnConnectionClosed("conn-A");
  assert(srv.dap_sessions.count(session_id) == 1);
  assert(srv.dap_sessions.at(session_id)->orphaned);

  {
    cJSON *root_json = nullptr;
    std::string resp = srv.HandleJsonRpc(
      JsonRpcRequest(1, "dap.attach", "{\"sessionId\":\"" + session_id + "\"}"), "conn-B");
    cJSON *result = ParseResultOrError(resp, &root_json);
    assert(result != nullptr);
    assert(cJSON_IsTrue(cJSON_GetObjectItem(result, "success")));
    assert(std::string(cJSON_GetObjectItem(result, "state")->valuestring) == "idle");
    cJSON_Delete(root_json);
  }
  assert(!srv.dap_sessions.at(session_id)->orphaned);
  assert(srv.dap_sessions.at(session_id)->connection_id == "conn-B");

  srv.OnConnectionClosed("conn-B");
  srv.dap_sessions.at(session_id)->orphaned_at =
    std::chrono::steady_clock::now() - std::chrono::seconds(RedactorServer::kDapSessionGraceSeconds + 1);
  srv.PumpSessions();
  assert(srv.dap_sessions.count(session_id) == 0);
}
REGISTER_TEST(test_redactor_server_dap_session_lifecycle);

// Real shell, no external dependency ($SHELL/sh is always present): a
// white-box check of term.start/write/resize/stop reading straight off
// the session's Teletype rather than through PushNotification, which
// needs a live WS connection (checked separately, over a real socket).
void test_redactor_server_term_dispatch()
{
  RedactorServer srv;
  srv.workspace_dir = std::filesystem::temp_directory_path().string();

  std::string session_id;
  {
    cJSON *root_json = nullptr;
    std::string resp = srv.HandleJsonRpc(JsonRpcRequest(1, "term.start", "{\"cols\":80,\"rows\":24}"), "conn-A");
    cJSON *result = ParseResultOrError(resp, &root_json);
    assert(result != nullptr);
    session_id = cJSON_GetObjectItem(result, "sessionId")->valuestring;
    cJSON_Delete(root_json);
  }
  assert(srv.term_sessions.count(session_id) == 1);

  // Send a command with a distinctive marker and read it back directly off
  // the pty (bypassing PushNotification's WS delivery, tested separately).
  const std::string marker = "REDACTOR_TERM_TEST_MARKER_42";
  std::string command = "echo " + marker + "\n";
  std::vector<U8> command_bytes(command.begin(), command.end());
  std::string b64 = Base64::Encode(command_bytes);
  {
    cJSON *root_json = nullptr;
    std::string resp = srv.HandleJsonRpc(
      JsonRpcRequest(2, "term.write", "{\"sessionId\":\"" + session_id + "\",\"dataBase64\":\"" + b64 + "\"}"));
    cJSON *result = ParseResultOrError(resp, &root_json);
    assert(result != nullptr && cJSON_IsTrue(cJSON_GetObjectItem(result, "success")));
    cJSON_Delete(root_json);
  }

  std::string collected;
  auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
  Teletype *tty = srv.term_sessions.at(session_id)->tty.get();
  U8 buf[4096];
  while (collected.find(marker) == std::string::npos && std::chrono::steady_clock::now() < deadline) {
    auto [ok, n] = tty->Read(sizeof(buf), buf);
    assert(ok);
    if (n > 0) collected.append((char*)buf, n);
    else std::this_thread::sleep_for(std::chrono::milliseconds(20));
  }
  assert(collected.find(marker) != std::string::npos);

  // Resize and unknown-session error paths
  {
    cJSON *root_json = nullptr;
    std::string resp = srv.HandleJsonRpc(
      JsonRpcRequest(3, "term.resize", "{\"sessionId\":\"" + session_id + "\",\"cols\":100,\"rows\":30}"));
    cJSON *result = ParseResultOrError(resp, &root_json);
    assert(result != nullptr && cJSON_IsTrue(cJSON_GetObjectItem(result, "success")));
    cJSON_Delete(root_json);
  }
  for (const char *method : {"term.write", "term.resize", "term.stop", "term.attach"}) {
    cJSON *root_json = nullptr;
    int code = 0;
    std::string resp = srv.HandleJsonRpc(
      JsonRpcRequest(4, method, "{\"sessionId\":\"does-not-exist\",\"cols\":10,\"rows\":10}"));
    cJSON *result = ParseResultOrError(resp, &root_json, &code);
    assert(result == nullptr);
    assert(code == -32006);
    cJSON_Delete(root_json);
  }

  {
    cJSON *root_json = nullptr;
    std::string resp = srv.HandleJsonRpc(JsonRpcRequest(5, "term.stop", "{\"sessionId\":\"" + session_id + "\"}"));
    cJSON *result = ParseResultOrError(resp, &root_json);
    assert(result != nullptr && cJSON_IsTrue(cJSON_GetObjectItem(result, "success")));
    cJSON_Delete(root_json);
  }
  assert(srv.term_sessions.empty());
}
REGISTER_TEST(test_redactor_server_term_dispatch);

void test_redactor_server_lifecycle()
{
  namespace fs = std::filesystem;
  fs::path root = fs::temp_directory_path() / "redactor server test lifecycle";
  fs::remove_all(root);
  fs::create_directories(root);

  RedactorServer srv;
  bool started = srv.Start(root.string());
  assert(started);
  assert(srv.running);
  assert(srv.port > 0);
  assert(!srv.token.empty());
  assert(srv.workspace_dir == fs::weakly_canonical(root).string());

  if (!srv.lockfile_path.empty()) {
    assert(fs::exists(srv.lockfile_path));
    auto content = FS::ReadRawFileString(srv.lockfile_path);
    assert(content.has_value());
    cJSON *lf = cJSON_Parse(content->c_str());
    assert(lf != nullptr);
    assert(cJSON_GetObjectItem(lf, "port")->valueint == srv.port);
    assert(std::string(cJSON_GetObjectItem(lf, "transport")->valuestring) == "ws");
    assert(cJSON_GetObjectItem(lf, "pid")->valueint > 0);
    assert(std::string(cJSON_GetObjectItem(lf, "authToken")->valuestring) == srv.token);
    assert(std::string(cJSON_GetObjectItem(lf, "workspaceDir")->valuestring) == srv.workspace_dir);
    cJSON_Delete(lf);
  }

  // Starting twice is a no-op success, not a rebind.
  int first_port = srv.port;
  assert(srv.Start(root.string()));
  assert(srv.port == first_port);

  std::string saved_lockfile = srv.lockfile_path;
  srv.Stop();
  assert(!srv.running);
  if (!saved_lockfile.empty()) {
    assert(!fs::exists(saved_lockfile));
  }
}
REGISTER_TEST(test_redactor_server_lifecycle);

static void SetTestEnv(const char *name, const char *value)
{
#ifdef _WIN32
  _putenv_s(name, value ? value : "");
#else
  if (value) setenv(name, value, 1);
  else unsetenv(name);
#endif
}

// What a deployment needs from the server (docs/internal/cloud-ide-plan.md,
// phase 2): a token it chose itself, and a health check that needs none.
void test_redactor_server_preset_token()
{
  namespace fs = std::filesystem;
  assert(!RedactorServer::IsUsableToken(""));
  assert(!RedactorServer::IsUsableToken("short"));
  assert(!RedactorServer::IsUsableToken("0123456789abcde"));       // one too few
  assert(RedactorServer::IsUsableToken("0123456789abcdef"));
  assert(RedactorServer::IsUsableToken("Aa0-._~Aa0-._~Aa0"));
  assert(!RedactorServer::IsUsableToken("0123456789abcdef&x=1"));  // would split the query
  assert(!RedactorServer::IsUsableToken("0123456789 abcdef"));

  fs::path dir = fs::temp_directory_path() / "redactor server test token";
  fs::remove_all(dir);
  fs::create_directories(dir);
  auto write = [&](const char *name, const std::string &text) {
    std::ofstream(dir / name, std::ios::binary) << text;
    return (dir / name).string();
  };

  const char *saved_env = getenv(RedactorServer::kTokenEnv);
  std::string saved = saved_env ? saved_env : "";
  SetTestEnv(RedactorServer::kTokenEnv, nullptr);

  std::string error;
  // Nothing given: no preset token, and no error.
  auto none = RedactorServer::PresetToken("", error);
  assert(none && none->empty() && error.empty());

  // A file: its first line, without the newline `echo` leaves.
  auto from_file = RedactorServer::PresetToken(write("good", "file-token-0123456789\n"), error);
  assert(from_file && *from_file == "file-token-0123456789");
  auto crlf = RedactorServer::PresetToken(write("crlf", "file-token-0123456789\r\nsecond line\r\n"), error);
  assert(crlf && *crlf == "file-token-0123456789");

  // Given but unusable: an error, never a silent fall back to a random token.
  assert(!RedactorServer::PresetToken(write("short", "short\n"), error));
  assert(error.find("at least 16") != std::string::npos);
  error.clear();
  assert(!RedactorServer::PresetToken(write("empty", ""), error) && !error.empty());
  error.clear();
  assert(!RedactorServer::PresetToken((dir / "missing").string(), error));
  assert(error.find("can't read") != std::string::npos);
  error.clear();

  // The environment, and the file winning over it.
  SetTestEnv(RedactorServer::kTokenEnv, "env-token-0123456789");
  auto from_env = RedactorServer::PresetToken("", error);
  assert(from_env && *from_env == "env-token-0123456789");
  auto file_wins = RedactorServer::PresetToken((dir / "good").string(), error);
  assert(file_wins && *file_wins == "file-token-0123456789");
  SetTestEnv(RedactorServer::kTokenEnv, "bad token");
  assert(!RedactorServer::PresetToken("", error) && !error.empty());
  SetTestEnv(RedactorServer::kTokenEnv, "");
  auto empty_env = RedactorServer::PresetToken("", error);
  assert(empty_env && empty_env->empty());

  SetTestEnv(RedactorServer::kTokenEnv, saved_env ? saved.c_str() : nullptr);

  // Start uses the preset token as it is, and refuses an unusable one.
  {
    RedactorServer srv;
    assert(srv.Start(dir.string(), 0, RedactorServer::kLoopbackHost, "preset-token-0123456789"));
    assert(srv.token == "preset-token-0123456789");
    assert(srv.host == RedactorServer::kLoopbackHost);
    srv.Stop();
  }
  {
    RedactorServer srv;
    assert(!srv.Start(dir.string(), 0, RedactorServer::kLoopbackHost, "short"));
    assert(!srv.running);
  }
  fs::remove_all(dir);
}
REGISTER_TEST(test_redactor_server_preset_token);

void test_query_param()
{
  assert(QueryParam("/?token=abc", "token") == "abc");
  assert(QueryParam("/?a=1&token=abc&b=2", "token") == "abc");
  assert(QueryParam("host:1/?token=abc#frag", "token") == "abc");
  assert(QueryParam("/?token=", "token") == "");
  assert(QueryParam("/?token", "token") == "");
  // A whole parameter name only, and only in the query.
  assert(!QueryParam("/?notatoken=abc", "token"));
  assert(!QueryParam("/?token_x=abc", "token"));
  assert(!QueryParam("/token=abc", "token"));
  assert(!QueryParam("/?a=token=abc", "token"));
  assert(!QueryParam("/?a=1#token=abc", "token"));
  assert(!QueryParam("/", "token"));
  // Twice is ambiguous, even with the same value.
  assert(!QueryParam("/?token=abc&token=def", "token"));
  assert(!QueryParam("/?token=abc&token=abc", "token"));
}
REGISTER_TEST(test_query_param);

// The socket takes the token only from a query parameter named exactly
// "token", once; anything else is closed with 4001.
void test_redactor_server_token_query()
{
  namespace fs = std::filesystem;
  fs::path root = fs::temp_directory_path() / "redactor server test token query";
  fs::remove_all(root);
  fs::create_directories(root);

  RedactorServer srv;
  assert(srv.Start(root.string()));

  // 0 once the connection opens and stays open, else the close code.
  auto try_path = [&](const std::string &path) -> int {
    ix::WebSocket client;
    std::atomic<int> result{-1};
    client.setUrl("ws://127.0.0.1:" + std::to_string(srv.port) + path);
    client.disableAutomaticReconnection();
    client.setOnMessageCallback([&](const ix::WebSocketMessagePtr &msg) {
      if (msg->type == ix::WebSocketMessageType::Close) result.store(msg->closeInfo.code);
    });
    client.start();
    // An accepted connection gets no close; give a rejection time to arrive.
    for (int i = 0; i < 50 && result.load() == -1; i++) {
      std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    // Read before stop(): stopping closes the client too (code 1000).
    bool open = client.getReadyState() == ix::ReadyState::Open;
    int code = result.load();
    client.stop();
    return code == -1 && open ? 0 : code;
  };

  const std::string &t = srv.token;
  assert(try_path("/?token=" + t) == 0);
  assert(try_path("/?a=1&token=" + t) == 0);
  assert(try_path("/?notatoken=" + t) == 4001);
  assert(try_path("/token=" + t) == 4001);
  assert(try_path("/?token=" + t + "&token=" + t) == 4001);
  assert(try_path("/?token=" + t + "x") == 4001);
  assert(try_path("/") == 4001);

  srv.Stop();
  fs::remove_all(root);
}
REGISTER_TEST(test_redactor_server_token_query);

void test_redactor_server_origin_rules()
{
  assert(RedactorServer::IsUsableOrigin("https://ide.example.com"));
  assert(RedactorServer::IsUsableOrigin("http://127.0.0.1:8000"));
  assert(RedactorServer::IsUsableOrigin("https://IDE.Example.com/"));
  assert(RedactorServer::IsUsableOrigin("http://[::1]:8000"));
  assert(!RedactorServer::IsUsableOrigin("ide.example.com"));
  assert(!RedactorServer::IsUsableOrigin("https://ide.example.com/app"));
  assert(!RedactorServer::IsUsableOrigin("ws://ide.example.com"));
  assert(!RedactorServer::IsUsableOrigin("https://ide.example.com:port"));
  assert(!RedactorServer::IsUsableOrigin("https://"));
  assert(!RedactorServer::IsUsableOrigin("null"));

  RedactorServer srv;
  // Not a browser: no header, or ixwebsocket's own ws:// origin.
  assert(srv.OriginAllowed(std::nullopt));
  assert(srv.OriginAllowed("ws://203.0.113.5:9000"));
  assert(srv.OriginAllowed("wss://ide.example.com"));
  // Default: pages served from this machine only.
  assert(srv.OriginAllowed("http://127.0.0.1:8000"));
  assert(srv.OriginAllowed("http://localhost:8000"));
  assert(srv.OriginAllowed("https://LOCALHOST"));
  assert(srv.OriginAllowed("http://[::1]:8000"));
  assert(!srv.OriginAllowed("https://evil.example"));
  assert(!srv.OriginAllowed("http://127.0.0.1.evil.example"));
  assert(!srv.OriginAllowed("http://localhost.evil.example:8000"));
  assert(!srv.OriginAllowed("null"));
  assert(!srv.OriginAllowed("file://"));
  assert(!srv.OriginAllowed("chrome-extension://abcdef"));
  assert(!srv.OriginAllowed(""));
  // A list replaces the default.
  srv.allowed_origins = {"https://ide.example.com"};
  assert(srv.OriginAllowed("https://ide.example.com"));
  assert(srv.OriginAllowed("https://IDE.example.com/"));
  assert(!srv.OriginAllowed("https://ide.example.com:8443"));
  assert(!srv.OriginAllowed("http://ide.example.com"));
  assert(!srv.OriginAllowed("http://127.0.0.1:8000"));
  assert(srv.OriginAllowed("ws://127.0.0.1:9000"));
}
REGISTER_TEST(test_redactor_server_origin_rules);

// Over a real socket: a page from another site is closed with 4003 before
// the token is looked at; a page from this machine and a native client get in.
void test_redactor_server_origin_socket()
{
  namespace fs = std::filesystem;
  fs::path root = fs::temp_directory_path() / "redactor server test origin";
  fs::remove_all(root);
  fs::create_directories(root);

  // 0 once the connection opens and stays open, else the close code.
  auto try_origin = [](RedactorServer &srv, const char *origin) -> int {
    ix::WebSocket client;
    std::atomic<int> result{-1};
    client.setUrl("ws://127.0.0.1:" + std::to_string(srv.port) + "/?token=" + srv.token);
    if (origin) client.setExtraHeaders({{"Origin", origin}});
    client.disableAutomaticReconnection();
    client.setOnMessageCallback([&](const ix::WebSocketMessagePtr &msg) {
      if (msg->type == ix::WebSocketMessageType::Close) result.store(msg->closeInfo.code);
    });
    client.start();
    for (int i = 0; i < 50 && result.load() == -1; i++) {
      std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    // Read before stop(): stopping closes the client too (code 1000).
    bool open = client.getReadyState() == ix::ReadyState::Open;
    int code = result.load();
    client.stop();
    return code == -1 && open ? 0 : code;
  };

  {
    RedactorServer srv;
    assert(srv.Start(root.string()));
    assert(try_origin(srv, nullptr) == 0);  // ixwebsocket's ws:// origin
    assert(try_origin(srv, "http://127.0.0.1:8000") == 0);
    assert(try_origin(srv, "https://evil.example") == 4003);
    assert(try_origin(srv, "null") == 4003);
    srv.Stop();
  }
  {
    RedactorServer srv;
    srv.allowed_origins = {"https://ide.example.com"};
    assert(srv.Start(root.string()));
    assert(try_origin(srv, "https://ide.example.com") == 0);
    assert(try_origin(srv, "http://127.0.0.1:8000") == 4003);
    srv.Stop();
  }
  fs::remove_all(root);
}
REGISTER_TEST(test_redactor_server_origin_socket);

#ifndef _WIN32
// A client frame for the raw socket below: FIN, the opcode, masked as RFC
// 6455 requires of a client.
static std::string ClientFrame(U8 opcode, const std::string &payload)
{
  std::string f;
  f += (char)(0x80 | opcode);
  if (payload.size() < 126) {
    f += (char)(0x80 | payload.size());
  } else {
    f += (char)(0x80 | 126);
    f += (char)((payload.size() >> 8) & 0xff);
    f += (char)(payload.size() & 0xff);
  }
  const U8 mask[4] = {0x12, 0x34, 0x56, 0x78};
  for (U8 m : mask) f += (char)m;
  for (UZ i = 0; i < payload.size(); i++) f += (char)(payload[i] ^ mask[i % 4]);
  return f;
}

// The handshake and frames in one write, as an attacker would pipeline them:
// the server answers the upgrade, then reads the frames before its close of
// a rejected connection takes effect. Returns what the server sent back.
static std::string SendPipelined(int port, const std::string &path, const std::string &origin,
                                 const std::string &frames)
{
  int fd = socket(AF_INET, SOCK_STREAM, 0);
  assert(fd >= 0);
  sockaddr_in addr{};
  addr.sin_family = AF_INET;
  addr.sin_port = htons((uint16_t)port);
  addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  assert(connect(fd, (sockaddr *)&addr, sizeof(addr)) == 0);
  std::string req = "GET " + path + " HTTP/1.1\r\nHost: 127.0.0.1:" + std::to_string(port) +
                    "\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
                    "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\nSec-WebSocket-Version: 13\r\n";
  if (!origin.empty()) req += "Origin: " + origin + "\r\n";
  req += "\r\n" + frames;
  assert(send(fd, req.data(), req.size(), 0) == (ssize_t)req.size());
  timeval tv{0, 200 * 1000};
  setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
  std::string got;
  char buf[4096];
  for (int i = 0; i < 10; i++) {
    ssize_t n = recv(fd, buf, sizeof(buf), 0);
    if (n <= 0) break;
    got.append(buf, (UZ)n);
  }
  close(fd);
  return got;
}

// Frames that arrive with a rejected handshake (wrong token, or a page from
// another site) must never reach a handler: no file is written, by JSON-RPC
// or by the binary write frame, and no answer is sent.
void test_redactor_server_preauth_frames_ignored()
{
  namespace fs = std::filesystem;
  fs::path root = fs::temp_directory_path() / "redactor server test preauth";
  fs::remove_all(root);
  fs::create_directories(root);

  RedactorServer srv;
  assert(srv.Start(root.string()));

  auto frames = [](const std::string &name) {
    std::string rpc = "{\"jsonrpc\":\"2.0\",\"id\":7,\"method\":\"fs.writeFile\",\"params\":{\"path\":\"" +
                      name + "-rpc.txt\",\"content\":\"aGk=\"}}";
    std::string bin_name = name + "-bin.txt";
    std::string bin;
    bin += (char)0x02;
    bin += (char)0; bin += (char)0; bin += (char)0; bin += (char)bin_name.size();
    bin += bin_name + "hi";
    return ClientFrame(0x1, rpc) + ClientFrame(0x2, bin);
  };

  std::string wrong = SendPipelined(srv.port, "/?token=" + srv.token + "x", "", frames("wrong"));
  std::string none = SendPipelined(srv.port, "/", "", frames("none"));
  std::string evil = SendPipelined(srv.port, "/?token=" + srv.token, "https://evil.example", frames("evil"));
  std::this_thread::sleep_for(std::chrono::milliseconds(300));

  for (const char *name : {"wrong", "none", "evil"}) {
    assert(!fs::exists(root / (std::string(name) + "-rpc.txt")));
    assert(!fs::exists(root / (std::string(name) + "-bin.txt")));
  }
  for (const std::string *got : {&wrong, &none, &evil}) {
    assert(got->find("\"id\":7") == std::string::npos);
  }

  // The same frames with the right token do run: the test can see a write.
  SendPipelined(srv.port, "/?token=" + srv.token, "", frames("ok"));
  bool written = false;
  for (int i = 0; i < 50 && !written; i++) {
    written = fs::exists(root / "ok-rpc.txt") && fs::exists(root / "ok-bin.txt");
    if (!written) std::this_thread::sleep_for(std::chrono::milliseconds(20));
  }
  assert(written);

  srv.Stop();
  fs::remove_all(root);
}
REGISTER_TEST(test_redactor_server_preauth_frames_ignored);
#endif

void test_redactor_server_health()
{
  namespace fs = std::filesystem;
  fs::path root = fs::temp_directory_path() / "redactor server test health";
  fs::remove_all(root);
  fs::create_directories(root);

  RedactorServer srv;
  std::string body;
  // Not started: nothing is healthy yet.
  assert(srv.HttpStatusFor("GET", "/health", body) == 404);

  assert(srv.Start(root.string()));
  assert(srv.HttpStatusFor("GET", "/health", body) == 200 && body == "ok\n");
  assert(srv.HttpStatusFor("HEAD", "/health", body) == 200);
  assert(srv.HttpStatusFor("GET", "/health?probe=1", body) == 200);
  assert(srv.HttpStatusFor("POST", "/health", body) == 404);
  assert(srv.HttpStatusFor("GET", "/", body) == 404);
  assert(srv.HttpStatusFor("GET", "/healthy", body) == 404);
  // Nothing about the workspace or the token leaks into an answer.
  assert(srv.HttpStatusFor("GET", "/?token=" + srv.token, body) == 404);
  assert(body.find(srv.token) == std::string::npos && body.find(root.filename().string()) == std::string::npos);

  // And over the wire: the port that takes WebSocket upgrades also answers
  // a plain GET.
  {
    ix::HttpClient http;
    auto args = http.createRequest();
    args->connectTimeout = 5;
    args->transferTimeout = 5;
    std::string base = "http://127.0.0.1:" + std::to_string(srv.port);
    auto health = http.get(base + "/health", args);
    assert(health->statusCode == 200);
    assert(health->body == "ok\n");
    auto other = http.get(base + "/", args);
    assert(other->statusCode == 404);
  }

  srv.Stop();
  assert(srv.HttpStatusFor("GET", "/health", body) == 404);
  fs::remove_all(root);
}
REGISTER_TEST(test_redactor_server_health);

// Every method the remote client calls has a route on the server. The client
// names each one as a literal in Call("..."), so this reads its source; the
// server-to-client notifications (term.output, lsp.message, ...) aren't calls.
void test_redactor_server_routes_cover_client_calls()
{
  std::filesystem::path client = std::filesystem::path(__FILE__).parent_path().parent_path() / "src" / "Services" / "RemoteClient.cpp";
  if (!std::filesystem::exists(client)) TestSkip("sources not found next to the test files");

  std::ifstream in(client);
  std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  const std::regex call(R"(Call\(\s*"([a-zA-Z]+\.[a-zA-Z]+)\")");
  std::set<std::string> called;
  for (auto it = std::sregex_iterator(text.begin(), text.end(), call); it != std::sregex_iterator(); ++it) {
    called.insert((*it)[1].str());
  }
  // Guards against the pattern going stale: the client makes far more calls than this.
  assert(called.size() >= 30 && "the client's Call(\"...\") sites weren't found");

  std::set<std::string> routed;
  for (const std::string &method : RedactorServer::MethodNames()) routed.insert(method);
  bool ok = true;
  for (const std::string &method : called) {
    if (!routed.contains(method)) {
      printf("the client calls %s, which RedactorServer doesn't route\n", method.c_str());
      ok = false;
    }
  }
  assert(ok && "see the methods printed above");
}
REGISTER_TEST(test_redactor_server_routes_cover_client_calls);
