#include "test_common.hpp"
#include "Redactor/ClaudeBridge.hpp"
#include "Basics/FS.hpp"
#include "cJSON.h"
#include <cassert>
#include <string>
#include <vector>
#include <filesystem>

void test_claude_bridge()
{
  ClaudeBridge bridge;
  bridge.workspace_dir = "/Users/test/project";

  // 1. Test initialize method
  std::string init_req = "{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"initialize\",\"params\":{}}";
  std::string init_resp = bridge.HandleJsonRpc(init_req);
  cJSON *init_json = cJSON_Parse(init_resp.c_str());
  assert(init_json != nullptr);
  cJSON *init_res = cJSON_GetObjectItem(init_json, "result");
  assert(init_res != nullptr);
  cJSON *sinfo = cJSON_GetObjectItem(init_res, "serverInfo");
  assert(sinfo != nullptr);
  assert(std::string(cJSON_GetObjectItem(sinfo, "name")->valuestring) == "Redactor");
  cJSON_Delete(init_json);

  // 2. Test tools/list method
  std::string list_req = "{\"jsonrpc\":\"2.0\",\"id\":2,\"method\":\"tools/list\"}";
  std::string list_resp = bridge.HandleJsonRpc(list_req);
  cJSON *list_json = cJSON_Parse(list_resp.c_str());
  assert(list_json != nullptr);
  cJSON *list_res = cJSON_GetObjectItem(list_json, "result");
  assert(list_res != nullptr);
  cJSON *tools_arr = cJSON_GetObjectItem(list_res, "tools");
  assert(tools_arr != nullptr && cJSON_IsArray(tools_arr));
  assert(cJSON_GetArraySize(tools_arr) == 13);
  cJSON_Delete(list_json);

  // 3. Test tools/call: getWorkspaceFolders
  std::string ws_req = "{\"jsonrpc\":\"2.0\",\"id\":3,\"method\":\"tools/call\",\"params\":{\"name\":\"getWorkspaceFolders\",\"arguments\":{}}}";
  std::string ws_resp = bridge.HandleJsonRpc(ws_req);
  cJSON *ws_json = cJSON_Parse(ws_resp.c_str());
  assert(ws_json != nullptr);
  cJSON *ws_res = cJSON_GetObjectItem(ws_json, "result");
  assert(ws_res != nullptr);
  cJSON *content_arr = cJSON_GetObjectItem(ws_res, "content");
  assert(content_arr != nullptr && cJSON_GetArraySize(content_arr) > 0);
  std::string ws_text = cJSON_GetObjectItem(cJSON_GetArrayItem(content_arr, 0), "text")->valuestring;
  cJSON *ws_payload = cJSON_Parse(ws_text.c_str());
  assert(ws_payload != nullptr);
  cJSON *folders = cJSON_GetObjectItem(ws_payload, "workspaceFolders");
  assert(folders != nullptr && cJSON_GetArraySize(folders) > 0);
  assert(std::string(cJSON_GetArrayItem(folders, 0)->valuestring) == "/Users/test/project");
  cJSON_Delete(ws_payload);
  cJSON_Delete(ws_json);

  // 4. Test tools/call: getCurrentSelection with no editor
  std::string sel_req = "{\"jsonrpc\":\"2.0\",\"id\":4,\"method\":\"tools/call\",\"params\":{\"name\":\"getCurrentSelection\",\"arguments\":{}}}";
  std::string sel_resp = bridge.HandleJsonRpc(sel_req);
  cJSON *sel_json = cJSON_Parse(sel_resp.c_str());
  assert(sel_json != nullptr);
  cJSON *sel_res = cJSON_GetObjectItem(sel_json, "result");
  assert(sel_res != nullptr);
  cJSON_Delete(sel_json);

  // 5. Test error handling on unknown method and bad JSON
  std::string unknown_req = "{\"jsonrpc\":\"2.0\",\"id\":5,\"method\":\"nonexistent/method\"}";
  std::string unknown_resp = bridge.HandleJsonRpc(unknown_req);
  cJSON *err_json = cJSON_Parse(unknown_resp.c_str());
  assert(err_json != nullptr);
  assert(cJSON_GetObjectItem(err_json, "error") != nullptr);
  assert(cJSON_GetObjectItem(cJSON_GetObjectItem(err_json, "error"), "code")->valueint == -32601);
  cJSON_Delete(err_json);

  std::string bad_json_resp = bridge.HandleJsonRpc("invalid json string");
  cJSON *bad_json = cJSON_Parse(bad_json_resp.c_str());
  assert(bad_json != nullptr);
  assert(cJSON_GetObjectItem(bad_json, "error") != nullptr);
  assert(cJSON_GetObjectItem(cJSON_GetObjectItem(bad_json, "error"), "code")->valueint == -32700);
  cJSON_Delete(bad_json);

  // 6. Test lifecycle and lockfile creation/cleanup
  bool start_ok = bridge.Start("/Users/test/project");
  assert(start_ok);
  assert(bridge.running);
  assert(bridge.port > 0);
  assert(!bridge.token.empty());

  if (!bridge.lockfile_path.empty()) {
    assert(std::filesystem::exists(bridge.lockfile_path));
    auto lock_content = FS::ReadRawFileString(bridge.lockfile_path);
    assert(lock_content.has_value());
    cJSON *lf_json = cJSON_Parse(lock_content->c_str());
    assert(lf_json != nullptr);
    assert(cJSON_GetObjectItem(lf_json, "port")->valueint == bridge.port);
    assert(std::string(cJSON_GetObjectItem(lf_json, "ideName")->valuestring) == "Redactor");
    assert(std::string(cJSON_GetObjectItem(lf_json, "transport")->valuestring) == "ws");
    assert(cJSON_GetObjectItem(lf_json, "pid")->valueint > 0);
    assert(std::string(cJSON_GetObjectItem(lf_json, "authToken")->valuestring) == bridge.token);
    cJSON_Delete(lf_json);
  }

  // 7. Test selection_changed push dedup bookkeeping. No client is attached in this
  // test, so the notification itself is a no-op, but the dedup state must still track
  // the last-sent selection so a redundant call (same cursor position) is skipped.
  assert(!bridge.has_last_selection);
  bridge.NotifySelectionChanged("/tmp/foo.cpp", 1, 0, 1, 0, "");
  assert(bridge.has_last_selection);
  assert(bridge.last_selection_file == "/tmp/foo.cpp");
  assert(bridge.last_selection_start_line == 1);

  bridge.NotifySelectionChanged("/tmp/foo.cpp", 1, 0, 1, 0, ""); // redundant, should be a no-op
  assert(bridge.last_selection_start_line == 1);

  bridge.NotifySelectionChanged("/tmp/foo.cpp", 2, 3, 2, 3, "x");
  assert(bridge.last_selection_start_line == 2);
  assert(bridge.last_selection_start_col == 3);

  std::string saved_lockfile = bridge.lockfile_path;
  bridge.Stop();
  assert(!bridge.running);
  assert(!bridge.has_last_selection);
  if (!saved_lockfile.empty()) {
    assert(!std::filesystem::exists(saved_lockfile));
  }
}
REGISTER_TEST(test_claude_bridge);
