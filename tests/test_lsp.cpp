#include "test_common.hpp"
#include "LSP/LspClient.hpp"
#include "LSP/JsonWriter.hpp"
#include "LSP/JsonReader.hpp"
#include "TextEngine/Buffer.hpp"
#include "TextEngine/TextEngine.hpp"
#include "Redactor/ClaudeBridge.hpp"
#include "cJSON.h"
#include <cassert>
#include <string>
#include <vector>
#include <algorithm>
#include <optional>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <thread>
#include <unordered_set>

void test_lsp_json_rpc_formatting()
{
  // Test building an LSP initialize request
  JsonWriter writer;
  writer.BeginObject();
    writer.Key("processId").Number(1234);
    writer.Key("rootUri").String("file:///test/project");
    writer.Key("capabilities").BeginObject();
      writer.Key("textDocument").BeginObject();
        writer.Key("hover").BeginObject();
          writer.Key("dynamicRegistration").Bool(false);
        writer.EndObject();
        writer.Key("completion").BeginObject();
          writer.Key("dynamicRegistration").Bool(false);
        writer.EndObject();
      writer.EndObject();
    writer.EndObject();
  writer.EndObject();

  std::string body = writer.ToString();
  std::string header = "Content-Length: " + std::to_string(body.size()) + "\r\n\r\n";
  std::string full_packet = header + body;

  assert(full_packet.rfind("Content-Length: ", 0) == 0);
  assert(full_packet.find("\r\n\r\n") != std::string::npos);

  // Parse simulated diagnostics notification payload
  std::string diag_payload = R"({
    "jsonrpc": "2.0",
    "method": "textDocument/publishDiagnostics",
    "params": {
      "uri": "file:///src/main.cpp",
      "diagnostics": [
        {
          "range": {
            "start": {"line": 10, "character": 4},
            "end": {"line": 10, "character": 12}
          },
          "severity": 1,
          "message": "undefined variable 'foo'"
        }
      ]
    }
  })";

  cJSON *diag_json = cJSON_Parse(diag_payload.c_str());
  assert(diag_json != nullptr);

  std::vector<std::string> errors;
  JsonReader reader(diag_json, errors);

  std::string method;
  reader.Key("method").GetString(method);
  assert(method == "textDocument/publishDiagnostics");

  std::string doc_uri;
  reader.Key("params").Key("uri").GetString(doc_uri);
  assert(doc_uri == "file:///src/main.cpp");

  int diag_count = 0;
  std::string diag_msg;
  double severity = 0;
  reader.Key("params").Key("diagnostics").GetArray([&](JsonReader d) {
    diag_count++;
    d.Key("message").GetString(diag_msg);
    d.Key("severity").GetNumber(severity);
    return false;
  });

  assert(diag_count == 1);
  assert(diag_msg == "undefined variable 'foo'");
  assert(severity == 1);

  cJSON_Delete(diag_json);
}
REGISTER_TEST(test_lsp_json_rpc_formatting);

// JsonPrint gives cJSON's text as a std::string, compact unless asked otherwise.
void test_json_print()
{
  cJSON *root = cJSON_CreateObject();
  cJSON_AddNumberToObject(root, "a", 1);
  cJSON_AddStringToObject(root, "b", "x");
  assert(JsonPrint(root) == std::optional<std::string>(R"({"a":1,"b":"x"})"));
  std::optional<std::string> formatted = JsonPrint(root, true);
  assert(formatted && formatted->find('\n') != std::string::npos);
  cJSON *parsed = cJSON_Parse(formatted->c_str());
  assert(cJSON_Compare(parsed, root, true));
  cJSON_Delete(parsed);
  cJSON_Delete(root);
}
REGISTER_TEST(test_json_print);

// The JsonRpc and its I/O thread share their state (RefCnt) and whichever lets go last
// frees it: here the JsonRpc goes first, both when the program couldn't be started
// (the thread returns early) and when it's running (the thread stops and kills it).
static void _WaitForLastOwner(const RefCnt<JsonRpcShared> &kept)
{
  for (int i = 0; i < 500 && kept.cb->count.load() > 1; i++) {
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
  assert(kept.cb->count.load() == 1);
}

void test_json_rpc_thread_releases_shared_state()
{
  RefCnt<JsonRpcShared> kept;
  {
    JsonRpc rpc({"/no/such/program-for-redactor-tests"});
    kept = rpc.shared;
    for (int i = 0; i < 500 && !kept->has_exited; i++) {
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    assert(kept->has_exited);
  }
  _WaitForLastOwner(kept);

  {
    JsonRpc rpc({"sleep", "30"});
    kept = rpc.shared;
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    assert(!kept->has_exited);
  }
  _WaitForLastOwner(kept);
}
REGISTER_TEST(test_json_rpc_thread_releases_shared_state);

// Stopping a server waits for it to exit, so it doesn't linger as a zombie until
// Redactor quits.
void test_json_rpc_reaps_its_process()
{
#ifdef __linux__
  int before = TestZombieChildren("sleep");
  RefCnt<JsonRpcShared> kept;
  {
    JsonRpc rpc({"sleep", "30"});
    kept = rpc.shared;
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
  }
  _WaitForLastOwner(kept);
  assert(TestZombieChildren("sleep") == before);
#endif
}
REGISTER_TEST(test_json_rpc_reaps_its_process);

// Once a JsonRpc is gone its process is too: killed and reaped by then, not
// whenever the I/O thread next looks (which may be never, if the app quits
// first: the agent would be left running, and the process objects leaked).
void test_json_rpc_ends_its_process_when_destroyed()
{
#ifdef __linux__
  int before = TestChildren("sleep");
  RefCnt<JsonRpcShared> kept;
  {
    JsonRpc rpc({"sleep", "30"});
    kept = rpc.shared;
    for (int i = 0; i < 500 && TestChildren("sleep") == before; i++) {
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    assert(TestChildren("sleep") == before + 1);
  }
  // No waiting: the I/O thread has ended (it let go of the shared state) and
  // taken the process with it.
  assert(kept.cb->count.load() == 1);
  assert(TestChildren("sleep") == before);
#endif
}
REGISTER_TEST(test_json_rpc_ends_its_process_when_destroyed);

// A server that stops reading its stdin can't keep the I/O thread writing to it
// forever: once the JsonRpc is gone, the thread gives up and ends.
void test_json_rpc_stops_writing_to_a_stuck_server()
{
  RefCnt<JsonRpcShared> kept;
  {
    JsonRpc rpc({"sleep", "30"});  // never reads stdin, so the pipe fills up
    kept = rpc.shared;
    std::string big(1 << 20, 'x');
    kept->msg_in.Send({(U8 *)big.data(), big.size()});
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
  }
  _WaitForLastOwner(kept);
}
REGISTER_TEST(test_json_rpc_stops_writing_to_a_stuck_server);

void test_lsp_navigation_and_hover()
{
  // 1. Test URI to path conversion
  auto uri_to_path = [](std::string_view uri) -> std::string {
    if (uri.rfind("file://", 0) == 0) {
      std::string path(uri.substr(7));
#ifdef _WIN32
      if (path.size() >= 3 && path[0] == '/' && isalpha(path[1]) && path[2] == ':') {
        path = path.substr(1);
      }
#endif
      return path;
    }
    return std::string(uri);
  };

  assert(uri_to_path("file:///Users/dev/test.cpp") == "/Users/dev/test.cpp");
  assert(uri_to_path("/raw/path/file.h") == "/raw/path/file.h");

  // 2. Test textDocument/definition single Location parsing
  const char *single_loc_json = "{\"uri\":\"file:///Users/dev/test.cpp\",\"range\":{\"start\":{\"line\":42,\"character\":10},\"end\":{\"line\":42,\"character\":18}}}";
  cJSON *parsed_loc = cJSON_Parse(single_loc_json);
  assert(parsed_loc != nullptr);

  cJSON *uri_item = cJSON_GetObjectItem(parsed_loc, "uri");
  cJSON *range_item = cJSON_GetObjectItem(parsed_loc, "range");
  assert(uri_item && range_item);
  cJSON *start_item = cJSON_GetObjectItem(range_item, "start");
  assert(start_item);
  int def_line = cJSON_GetObjectItem(start_item, "line")->valueint;
  int def_col = cJSON_GetObjectItem(start_item, "character")->valueint;
  assert(def_line == 42);
  assert(def_col == 10);
  assert(uri_to_path(cJSON_GetStringValue(uri_item)) == "/Users/dev/test.cpp");
  cJSON_Delete(parsed_loc);

  // 3. Test textDocument/definition LocationLink array parsing
  const char *loc_link_json = "[{\"targetUri\":\"file:///Users/dev/header.hpp\",\"targetRange\":{\"start\":{\"line\":15,\"character\":4},\"end\":{\"line\":15,\"character\":12}}}]";
  cJSON *parsed_array = cJSON_Parse(loc_link_json);
  assert(parsed_array && cJSON_IsArray(parsed_array));
  cJSON *first_link = cJSON_GetArrayItem(parsed_array, 0);
  cJSON *target_uri = cJSON_GetObjectItem(first_link, "targetUri");
  cJSON *target_range = cJSON_GetObjectItem(first_link, "targetRange");
  assert(target_uri && target_range);
  cJSON *target_start = cJSON_GetObjectItem(target_range, "start");
  assert(target_start);
  assert(cJSON_GetObjectItem(target_start, "line")->valueint == 15);
  assert(cJSON_GetObjectItem(target_start, "character")->valueint == 4);
  assert(uri_to_path(cJSON_GetStringValue(target_uri)) == "/Users/dev/header.hpp");
  cJSON_Delete(parsed_array);

  // 4. Test textDocument/hover MarkupContent parsing
  const char *hover_json = "{\"contents\":{\"kind\":\"markdown\",\"value\":\"```cpp\\nvoid calculateTotal(int x);\\n```\"}}";
  cJSON *parsed_hover = cJSON_Parse(hover_json);
  assert(parsed_hover && cJSON_IsObject(parsed_hover));
  cJSON *contents = cJSON_GetObjectItem(parsed_hover, "contents");
  assert(contents && cJSON_IsObject(contents));
  cJSON *val = cJSON_GetObjectItem(contents, "value");
  assert(val && cJSON_IsString(val));
  std::string hover_str = cJSON_GetStringValue(val);
  assert(hover_str.find("calculateTotal") != std::string::npos);
  cJSON_Delete(parsed_hover);

  // 5. Test textDocument/hover array of strings & objects
  const char *hover_array_json = "{\"contents\":[\"Signature: int foo()\", {\"language\":\"cpp\",\"value\":\"int foo(int x, int y);\"}, \"Documentation for foo\"],\"range\":{\"start\":{\"line\":10,\"character\":4},\"end\":{\"line\":10,\"character\":7}}}";
  cJSON *parsed_hover_arr = cJSON_Parse(hover_array_json);
  assert(parsed_hover_arr && cJSON_IsObject(parsed_hover_arr));
  cJSON *arr_contents = cJSON_GetObjectItem(parsed_hover_arr, "contents");
  assert(arr_contents && cJSON_IsArray(arr_contents));
  std::string combined;
  for (cJSON *it = arr_contents->child; it; it = it->next) {
    if (cJSON_IsString(it)) {
      if (!combined.empty()) combined += "\n";
      combined += cJSON_GetStringValue(it);
    } else if (cJSON_IsObject(it)) {
      cJSON *v = cJSON_GetObjectItem(it, "value");
      if (v && cJSON_IsString(v)) {
        if (!combined.empty()) combined += "\n";
        combined += cJSON_GetStringValue(v);
      }
    }
  }
  assert(combined == "Signature: int foo()\nint foo(int x, int y);\nDocumentation for foo");

  cJSON *range_obj = cJSON_GetObjectItem(parsed_hover_arr, "range");
  assert(range_obj && cJSON_IsObject(range_obj));
  cJSON *range_start = cJSON_GetObjectItem(range_obj, "start");
  assert(range_start && cJSON_IsObject(range_start));
  assert(cJSON_GetObjectItem(range_start, "line")->valueint == 10);
  assert(cJSON_GetObjectItem(range_start, "character")->valueint == 4);
  cJSON_Delete(parsed_hover_arr);

  // 6. Test textDocument/hover null response (empty/null result)
  const char *null_hover_json = "null";
  cJSON *parsed_null_hover = cJSON_Parse(null_hover_json);
  assert(parsed_null_hover == nullptr || cJSON_IsNull(parsed_null_hover));
  if (parsed_null_hover) cJSON_Delete(parsed_null_hover);

  // 7. Test Completion Replacement Logic
  Buffer test_buf;
  test_buf.Insert({0, 0}, "std::vec");
  // Simulating user at cursor (0, 8), selecting completion "vector"
  std::string completion_label = "vector";
  int word_start = 5; // after "std::"
  BufferCurs from = {0, word_start};
  BufferCurs to = {0, 8};
  test_buf.Remove({from, to});
  test_buf.Insert(from, completion_label);
  assert(test_buf.GetRange(test_buf.GetWholeRange()) == "std::vector");

  // 8. Test textDocument/references parsing
  const char *refs_json = "[{\"uri\":\"file:///src/main.cpp\",\"range\":{\"start\":{\"line\":5,\"character\":2},\"end\":{\"line\":5,\"character\":10}}},{\"uri\":\"file:///src/utils.cpp\",\"range\":{\"start\":{\"line\":12,\"character\":8},\"end\":{\"line\":12,\"character\":16}}}]";
  cJSON *parsed_refs = cJSON_Parse(refs_json);
  assert(parsed_refs && cJSON_IsArray(parsed_refs));
  assert(cJSON_GetArraySize(parsed_refs) == 2);
  cJSON *first_ref = cJSON_GetArrayItem(parsed_refs, 0);
  assert(std::string(cJSON_GetObjectItem(first_ref, "uri")->valuestring).find("main.cpp") != std::string::npos);
  cJSON_Delete(parsed_refs);

  // 9. Test textDocument/codeAction parsing
  const char *code_actions_json = "[{\"title\":\"Add missing include <vector>\",\"kind\":\"quickfix\",\"edit\":{\"changes\":{\"file:///src/main.cpp\":[{\"range\":{\"start\":{\"line\":0,\"character\":0},\"end\":{\"line\":0,\"character\":0}},\"newText\":\"#include <vector>\\n\"}]}}}]";
  cJSON *parsed_actions = cJSON_Parse(code_actions_json);
  assert(parsed_actions && cJSON_IsArray(parsed_actions));
  cJSON *first_act = cJSON_GetArrayItem(parsed_actions, 0);
  assert(std::string(cJSON_GetObjectItem(first_act, "title")->valuestring) == "Add missing include <vector>");
  assert(std::string(cJSON_GetObjectItem(first_act, "kind")->valuestring) == "quickfix");
  cJSON *act_edit = cJSON_GetObjectItem(first_act, "edit");
  assert(act_edit && cJSON_IsObject(act_edit));
  cJSON_Delete(parsed_actions);

  // 10. Test textDocument/rename and WorkspaceEdit changes & documentChanges parsing
  const char *ws_edit_json = "{\"changes\":{\"file:///src/a.cpp\":[{\"range\":{\"start\":{\"line\":1,\"character\":4},\"end\":{\"line\":1,\"character\":7}},\"newText\":\"bar\"},{\"range\":{\"start\":{\"line\":3,\"character\":4},\"end\":{\"line\":3,\"character\":7}},\"newText\":\"bar\"}]}}";
  cJSON *parsed_ws = cJSON_Parse(ws_edit_json);
  assert(parsed_ws && cJSON_IsObject(parsed_ws));
  cJSON *changes_node = cJSON_GetObjectItem(parsed_ws, "changes");
  assert(changes_node && cJSON_IsObject(changes_node));
  cJSON_Delete(parsed_ws);

  const char *ws_doc_changes_json = "{\"documentChanges\":[{\"textDocument\":{\"uri\":\"file:///src/b.cpp\",\"version\":1},\"edits\":[{\"range\":{\"start\":{\"line\":0,\"character\":0},\"end\":{\"line\":0,\"character\":3}},\"newText\":\"xyz\"}]}]}";
  cJSON *parsed_doc_ws = cJSON_Parse(ws_doc_changes_json);
  assert(parsed_doc_ws && cJSON_IsObject(parsed_doc_ws));
  cJSON *doc_changes = cJSON_GetObjectItem(parsed_doc_ws, "documentChanges");
  assert(doc_changes && cJSON_IsArray(doc_changes));
  cJSON_Delete(parsed_doc_ws);

  // 11. Multi-edit buffer application with descending sort
  Buffer edit_buf;
  edit_buf.Insert({0, 0}, "int foo = 1;\nint bar = foo + 1;\nreturn foo;\n");
  std::vector<LspTextEdit> edits = {
    { .start_line = 0, .start_col = 4, .end_line = 0, .end_col = 7, .new_text = "my_var" },
    { .start_line = 1, .start_col = 10, .end_line = 1, .end_col = 13, .new_text = "my_var" },
    { .start_line = 2, .start_col = 7, .end_line = 2, .end_col = 10, .new_text = "my_var" }
  };
  std::sort(edits.begin(), edits.end(), [](const LspTextEdit &a, const LspTextEdit &b) {
    if (a.start_line != b.start_line) return a.start_line > b.start_line;
    return a.start_col > b.start_col;
  });
  for (const auto &ed : edits) {
    BufferCurs f = {(int)ed.start_line, (int)ed.start_col};
    BufferCurs t = {(int)ed.end_line, (int)ed.end_col};
    if (!edit_buf.CursorsEqual(f, t)) edit_buf.Remove({f, t});
    if (!ed.new_text.empty()) edit_buf.Insert(f, ed.new_text);
  }
  std::string result_text = edit_buf.GetRange(edit_buf.GetWholeRange());
  assert(result_text == "int my_var = 1;\nint bar = my_var + 1;\nreturn my_var;\n");

  // 12. ClaudeBridge MCP tools dispatch for new LSP capabilities
  ClaudeBridge bridge;
  bool called_refs = false, called_actions = false, called_format = false, called_rename = false;
  bridge.delegates.findReferences = [&](const std::string &path, int line, int col) -> std::string {
    called_refs = true;
    return "{\"references\":[{\"file\":\"" + path + "\",\"line\":" + std::to_string(line) + ",\"column\":" + std::to_string(col) + "}]}";
  };
  bridge.delegates.getCodeActions = [&](const std::string &/*path*/, int /*sl*/, int /*sc*/, int /*el*/, int /*ec*/) -> std::string {
    called_actions = true;
    return "{\"codeActions\":[{\"title\":\"QuickFix\"}]}";
  };
  bridge.delegates.formatDocument = [&](const std::string &path) -> std::string {
    called_format = true;
    return "{\"success\":true,\"formatted\":\"" + path + "\"}";
  };
  bridge.delegates.renameSymbol = [&](const std::string &/*path*/, int /*line*/, int /*col*/, const std::string &new_name) -> std::string {
    called_rename = true;
    return "{\"success\":true,\"renamedTo\":\"" + new_name + "\"}";
  };

  std::string tools_resp = bridge.HandleJsonRpc("{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"tools/list\",\"params\":{}}");
  assert(tools_resp.find("findReferences") != std::string::npos);
  assert(tools_resp.find("getCodeActions") != std::string::npos);
  assert(tools_resp.find("formatDocument") != std::string::npos);
  assert(tools_resp.find("renameSymbol") != std::string::npos);

  std::string call_refs_resp = bridge.HandleJsonRpc("{\"jsonrpc\":\"2.0\",\"id\":2,\"method\":\"tools/call\",\"params\":{\"name\":\"findReferences\",\"arguments\":{\"path\":\"main.cpp\",\"line\":10,\"column\":5}}}");
  assert(called_refs);
  assert(call_refs_resp.find("references") != std::string::npos);

  std::string call_actions_resp = bridge.HandleJsonRpc("{\"jsonrpc\":\"2.0\",\"id\":3,\"method\":\"tools/call\",\"params\":{\"name\":\"getCodeActions\",\"arguments\":{\"path\":\"main.cpp\",\"startLine\":1,\"startColumn\":0,\"endLine\":2,\"endColumn\":0}}}");
  assert(called_actions);
  assert(call_actions_resp.find("QuickFix") != std::string::npos);

  std::string call_format_resp = bridge.HandleJsonRpc("{\"jsonrpc\":\"2.0\",\"id\":4,\"method\":\"tools/call\",\"params\":{\"name\":\"formatDocument\",\"arguments\":{\"path\":\"main.cpp\"}}}");
  assert(called_format);
  assert(call_format_resp.find("formatted") != std::string::npos);

  // 13. ClaudeBridge MCP getSignatureHelp tool
  bool called_sig = false;
  bridge.delegates.getSignatureHelp = [&](const std::string &/*path*/, int /*line*/, int /*col*/) -> std::string {
    called_sig = true;
    return "{\"activeSignature\":0,\"activeParameter\":1,\"signatures\":[{\"label\":\"void foo(int a, int b)\"}]}";
  };

  std::string tools_resp2 = bridge.HandleJsonRpc("{\"jsonrpc\":\"2.0\",\"id\":6,\"method\":\"tools/list\",\"params\":{}}");
  assert(tools_resp2.find("getSignatureHelp") != std::string::npos);

  std::string call_sig_resp = bridge.HandleJsonRpc("{\"jsonrpc\":\"2.0\",\"id\":7,\"method\":\"tools/call\",\"params\":{\"name\":\"getSignatureHelp\",\"arguments\":{\"path\":\"main.cpp\",\"line\":10,\"column\":5}}}");
  assert(called_sig);
  assert(call_sig_resp.find("activeParameter") != std::string::npos);
}
REGISTER_TEST(test_lsp_navigation_and_hover);

void test_lsp_signature_help()
{
  // 1. Test signature help request payload generation
  JsonWriter writer;
  writer.BeginObject();
    writer.Key("textDocument").BeginObject();
      writer.Key("uri").String("file:///src/main.cpp");
    writer.EndObject();
    writer.Key("position").BeginObject();
      writer.Key("line").Number(10);
      writer.Key("character").Number(15);
    writer.EndObject();
    writer.Key("context").BeginObject();
      writer.Key("triggerKind").Number(2);
      writer.Key("triggerCharacter").String("(");
      writer.Key("isRetrigger").Bool(false);
    writer.EndObject();
  writer.EndObject();

  std::string req_json = writer.ToString();
  assert(req_json.find("textDocument") != std::string::npos);
  assert(req_json.find("triggerCharacter") != std::string::npos);
  assert(req_json.find("\"(\"") != std::string::npos);

  // 2. Test parsing response with string-labeled parameters
  const char *sig_resp_str = "{"
    "\"activeSignature\": 0,"
    "\"activeParameter\": 1,"
    "\"signatures\": ["
      "{"
        "\"label\": \"void drawRect(int x, int y, int width, int height)\","
        "\"documentation\": \"Draws a rectangle on the screen.\","
        "\"parameters\": ["
          "{\"label\": \"int x\", \"documentation\": \"X coordinate\"},"
          "{\"label\": \"int y\", \"documentation\": \"Y coordinate\"},"
          "{\"label\": \"int width\", \"documentation\": \"Width in pixels\"},"
          "{\"label\": \"int height\", \"documentation\": \"Height in pixels\"}"
        "]"
      "}"
    "]"
  "}";

  cJSON *root1 = cJSON_Parse(sig_resp_str);
  assert(root1 != nullptr);

  LspSignatureHelp sig_help1;
  sig_help1.available = true;
  sig_help1.active_signature = cJSON_GetObjectItem(root1, "activeSignature")->valueint;
  sig_help1.active_parameter = cJSON_GetObjectItem(root1, "activeParameter")->valueint;

  cJSON *sigs_arr1 = cJSON_GetObjectItem(root1, "signatures");
  assert(sigs_arr1 && cJSON_IsArray(sigs_arr1));
  for (cJSON *s = sigs_arr1->child; s; s = s->next) {
    LspSignatureInformation sig_info;
    sig_info.label = cJSON_GetStringValue(cJSON_GetObjectItem(s, "label"));
    sig_info.documentation = cJSON_GetStringValue(cJSON_GetObjectItem(s, "documentation"));
    cJSON *params = cJSON_GetObjectItem(s, "parameters");
    if (params && cJSON_IsArray(params)) {
      for (cJSON *p = params->child; p; p = p->next) {
        LspParameterInformation param_info;
        param_info.label = cJSON_GetStringValue(cJSON_GetObjectItem(p, "label"));
        param_info.documentation = cJSON_GetStringValue(cJSON_GetObjectItem(p, "documentation"));
        sig_info.parameters.push_back(param_info);
      }
    }
    sig_help1.signatures.push_back(sig_info);
  }
  cJSON_Delete(root1);

  assert(sig_help1.active_signature == 0);
  assert(sig_help1.active_parameter == 1);
  assert(sig_help1.signatures.size() == 1);
  assert(sig_help1.signatures[0].parameters.size() == 4);
  assert(sig_help1.signatures[0].parameters[1].label == "int y");
  assert(sig_help1.signatures[0].parameters[1].documentation == "Y coordinate");

  // 3. Test parsing response with range offset parameters & markdown documentation
  const char *sig_resp_offsets = "{"
    "\"activeSignature\": 1,"
    "\"activeParameter\": 0,"
    "\"signatures\": ["
      "{\"label\": \"int calculate(int val)\", \"parameters\": [{\"label\": [14, 21]}]},"
      "{"
        "\"label\": \"int calculate(int val, float factor)\","
        "\"documentation\": {\"kind\": \"markdown\", \"value\": \"Calculates scaled value.\"},"
        "\"parameters\": ["
          "{\"label\": [14, 21], \"documentation\": {\"kind\": \"markdown\", \"value\": \"Base **integer** value\"}},"
          "{\"label\": [23, 35], \"documentation\": \"Scaling factor\"}"
        "]"
      "}"
    "]"
  "}";

  cJSON *root2 = cJSON_Parse(sig_resp_offsets);
  assert(root2 != nullptr);

  LspSignatureHelp sig_help2;
  sig_help2.available = true;
  sig_help2.active_signature = cJSON_GetObjectItem(root2, "activeSignature")->valueint;
  sig_help2.active_parameter = cJSON_GetObjectItem(root2, "activeParameter")->valueint;

  cJSON *sigs_arr2 = cJSON_GetObjectItem(root2, "signatures");
  for (cJSON *s = sigs_arr2->child; s; s = s->next) {
    LspSignatureInformation sig_info;
    sig_info.label = cJSON_GetStringValue(cJSON_GetObjectItem(s, "label"));
    cJSON *doc = cJSON_GetObjectItem(s, "documentation");
    if (doc) {
      if (cJSON_IsString(doc)) sig_info.documentation = cJSON_GetStringValue(doc);
      else if (cJSON_IsObject(doc)) sig_info.documentation = cJSON_GetStringValue(cJSON_GetObjectItem(doc, "value"));
    }
    cJSON *params = cJSON_GetObjectItem(s, "parameters");
    if (params && cJSON_IsArray(params)) {
      for (cJSON *p = params->child; p; p = p->next) {
        LspParameterInformation param_info;
        cJSON *plabel = cJSON_GetObjectItem(p, "label");
        if (cJSON_IsArray(plabel) && cJSON_GetArraySize(plabel) >= 2) {
          param_info.label_start = cJSON_GetArrayItem(plabel, 0)->valueint;
          param_info.label_end = cJSON_GetArrayItem(plabel, 1)->valueint;
          param_info.is_range_offset = true;
          if (param_info.label_end <= sig_info.label.size()) {
            param_info.label = sig_info.label.substr(param_info.label_start, param_info.label_end - param_info.label_start);
          }
        }
        cJSON *pdoc = cJSON_GetObjectItem(p, "documentation");
        if (pdoc) {
          if (cJSON_IsString(pdoc)) param_info.documentation = cJSON_GetStringValue(pdoc);
          else if (cJSON_IsObject(pdoc)) param_info.documentation = cJSON_GetStringValue(cJSON_GetObjectItem(pdoc, "value"));
        }
        sig_info.parameters.push_back(param_info);
      }
    }
    sig_help2.signatures.push_back(sig_info);
  }
  cJSON_Delete(root2);

  assert(sig_help2.signatures.size() == 2);
  assert(sig_help2.active_signature == 1);
  const auto &active_sig2 = sig_help2.signatures[sig_help2.active_signature];
  assert(active_sig2.documentation == "Calculates scaled value.");
  assert(active_sig2.parameters.size() == 2);
  assert(active_sig2.parameters[0].label == "int val");
  assert(active_sig2.parameters[0].documentation == "Base **integer** value");
  assert(active_sig2.parameters[1].label == "float factor");
}
REGISTER_TEST(test_lsp_signature_help);

void test_lsp_robust_header_parsing()
{
  auto parse_header_len = [](std::string_view hdr_view) -> std::optional<size_t> {
    size_t pos = 0;
    while (pos < hdr_view.size()) {
      size_t line_end = hdr_view.find("\r\n", pos);
      size_t next_pos = (line_end == std::string_view::npos) ? hdr_view.size() : line_end + 2;
      if (line_end == std::string_view::npos) {
        line_end = hdr_view.find('\n', pos);
        next_pos = (line_end == std::string_view::npos) ? hdr_view.size() : line_end + 1;
      }
      if (line_end == std::string_view::npos) {
        line_end = hdr_view.size();
      }

      std::string_view line = hdr_view.substr(pos, line_end - pos);
      pos = next_pos;

      size_t colon = line.find(':');
      if (colon != std::string_view::npos) {
        std::string_view key = line.substr(0, colon);
        std::string_view val = line.substr(colon + 1);

        while (!key.empty() && (key.front() == ' ' || key.front() == '\t')) key.remove_prefix(1);
        while (!key.empty() && (key.back() == ' ' || key.back() == '\t')) key.remove_suffix(1);

        if (key.size() == 14) {
          auto to_lower = [](char c) { return (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c; };
          bool match = true;
          const char *target = "content-length";
          for (size_t i = 0; i < 14; i++) {
            if (to_lower(key[i]) != target[i]) {
              match = false;
              break;
            }
          }
          if (match) {
            while (!val.empty() && (val.front() == ' ' || val.front() == '\t')) val.remove_prefix(1);
            while (!val.empty() && (val.back() == ' ' || val.back() == '\t')) val.remove_suffix(1);

            char *endptr = nullptr;
            std::string val_str(val);
            unsigned long long len = strtoull(val_str.c_str(), &endptr, 10);
            if (endptr != val_str.c_str()) {
              return (size_t)len;
            }
          }
        }
      }
    }
    return std::nullopt;
  };

  // 1. Standard header
  assert(parse_header_len("Content-Length: 128\r\n\r\n") == 128);

  // 2. Content-Type before Content-Length
  assert(parse_header_len("Content-Type: application/vscode-jsonrpc; charset=utf-8\r\nContent-Length: 256\r\n\r\n") == 256);

  // 3. Lowercase content-length with extra spaces
  assert(parse_header_len("content-length:   1024  \r\n\r\n") == 1024);

  // 4. Multiple custom headers
  assert(parse_header_len("X-Custom: header\r\nContent-Length: 42\r\nContent-Type: text/plain\r\n\r\n") == 42);

  // 5. Invalid / missing length
  assert(!parse_header_len("Content-Type: text/plain\r\n\r\n").has_value());
  assert(!parse_header_len("InvalidHeaderWithoutColon\r\n\r\n").has_value());
}
REGISTER_TEST(test_lsp_robust_header_parsing);

void test_lsp_diagnostics_overlay_and_counts()
{
  // 1. Simulate publishDiagnostics JSON parsing with full severity and range
  const char *diag_json = "{"
    "\"uri\":\"file:///project/src/main.cpp\","
    "\"diagnostics\":["
      "{\"range\":{\"start\":{\"line\":10,\"character\":4},\"end\":{\"line\":10,\"character\":12}},\"severity\":1,\"message\":\"undefined variable 'foo'\"},"
      "{\"range\":{\"start\":{\"line\":25,\"character\":0},\"end\":{\"line\":25,\"character\":8}},\"severity\":2,\"message\":\"unused variable 'bar'\"},"
      "{\"range\":{\"start\":{\"line\":40,\"character\":0},\"end\":{\"line\":40,\"character\":5}},\"severity\":3,\"message\":\"consider using const\"}"
    "]"
  "}";

  cJSON *root = cJSON_Parse(diag_json);
  assert(root != nullptr);
  cJSON *diag_arr = cJSON_GetObjectItem(root, "diagnostics");
  assert(diag_arr && cJSON_IsArray(diag_arr));

  std::vector<LspDiagnostic> diags;
  for (cJSON *item = diag_arr->child; item; item = item->next) {
    LspDiagnostic d;
    d.msg = cJSON_GetStringValue(cJSON_GetObjectItem(item, "message"));
    d.severity = cJSON_GetObjectItem(item, "severity")->valueint;
    cJSON *range = cJSON_GetObjectItem(item, "range");
    cJSON *start = cJSON_GetObjectItem(range, "start");
    cJSON *end = cJSON_GetObjectItem(range, "end");
    d.line_start = cJSON_GetObjectItem(start, "line")->valueint;
    d.col_start = cJSON_GetObjectItem(start, "character")->valueint;
    d.line_end = cJSON_GetObjectItem(end, "line")->valueint;
    d.col_end = cJSON_GetObjectItem(end, "character")->valueint;
    d.uri = cJSON_GetStringValue(cJSON_GetObjectItem(root, "uri"));
    diags.push_back(d);
  }
  cJSON_Delete(root);

  assert(diags.size() == 3);
  assert(diags[0].severity == 1 && diags[0].line_start == 10 && diags[0].col_start == 4);
  assert(diags[1].severity == 2 && diags[1].line_start == 25);
  assert(diags[2].severity == 3 && diags[2].line_start == 40);

  // 2. Count errors and warnings
  int errors = 0, warnings = 0;
  for (const auto &d : diags) {
    if (d.severity == 1) errors++;
    else if (d.severity == 2) warnings++;
  }
  assert(errors == 1);
  assert(warnings == 1);

  // 3. Test diagnostic query at cursor line for hover tooltip
  auto get_hover_diag = [&](int cursor_line) -> std::string {
    std::string hover;
    for (const auto &d : diags) {
      if (cursor_line >= (int)d.line_start && cursor_line <= (int)d.line_end) {
        std::string prefix = (d.severity == 1) ? "[Error] " : (d.severity == 2 ? "[Warning] " : "[Info] ");
        if (!hover.empty()) hover += "\n";
        hover += prefix + d.msg;
      }
    }
    return hover;
  };

  assert(get_hover_diag(10) == "[Error] undefined variable 'foo'");
  assert(get_hover_diag(25) == "[Warning] unused variable 'bar'");
  assert(get_hover_diag(40) == "[Info] consider using const");
  assert(get_hover_diag(99).empty());
}
REGISTER_TEST(test_lsp_diagnostics_overlay_and_counts);

// NormalizePath used to emit path characters needing escaping (spaces,
// etc.) literally, so its own output never matched what a real language
// server echoes back in publishDiagnostics URIs (those come properly
// percent-encoded) — found via RedactorServer's exact-string URI
// filtering, which was the first thing to actually compare the two.
// UriToPath already decoded percent-encoding (unrelated bug, so this
// wasn't caught by anything exercising just that direction); the fix
// adds encoding to NormalizePath so the pair round-trips.
//
// NormalizePath canonicalizes via std::filesystem::canonical (through
// FS::ResolveVirtualPath), which requires the path to exist — these are
// real temp files, not just string literals.
void test_lsp_normalize_path_percent_encoding()
{
  namespace fs = std::filesystem;

  // 1. A space, the character that exposed the bug
  {
    fs::path dir = fs::temp_directory_path() / "redactor lsp normalize test";
    fs::remove_all(dir);
    fs::create_directories(dir);
    fs::path file = dir / "main.cpp";
    std::ofstream(file) << "int main() {}\n";

    std::string uri = NormalizePath(file.string());
    assert(uri.find(' ') == std::string::npos); // must not appear literally
    assert(uri.find("%20") != std::string::npos);
    assert(UriToPath(uri) == fs::canonical(file).string());
  }

  // 2. Round-trips a plain path unchanged (no spurious encoding)
  {
    fs::path dir = fs::temp_directory_path() / "redactor_lsp_normalize_test_plain";
    fs::remove_all(dir);
    fs::create_directories(dir);
    fs::path file = dir / "main.cpp";
    std::ofstream(file) << "int main() {}\n";

    std::string uri = NormalizePath(file.string());
    assert(uri.find('%') == std::string::npos);
    assert(UriToPath(uri) == fs::canonical(file).string());
  }
}
REGISTER_TEST(test_lsp_normalize_path_percent_encoding);

void test_lsp_document_symbols()
{
  // 1. Hierarchical DocumentSymbol[]: flattened pre-order, selectionRange
  //    wins over range, the parent's name becomes the container.
  const char *hier_json = "["
    "{\"name\":\"Foo\",\"kind\":5,\"detail\":\"class Foo\","
     "\"range\":{\"start\":{\"line\":1,\"character\":0},\"end\":{\"line\":9,\"character\":1}},"
     "\"selectionRange\":{\"start\":{\"line\":2,\"character\":6},\"end\":{\"line\":2,\"character\":9}},"
     "\"children\":["
       "{\"name\":\"bar\",\"kind\":6,"
        "\"range\":{\"start\":{\"line\":4,\"character\":2},\"end\":{\"line\":4,\"character\":20}},"
        "\"selectionRange\":{\"start\":{\"line\":4,\"character\":7},\"end\":{\"line\":4,\"character\":10}}}"
     "]},"
    "{\"name\":\"main\",\"kind\":12,"
     "\"range\":{\"start\":{\"line\":11,\"character\":0},\"end\":{\"line\":13,\"character\":1}},"
     "\"selectionRange\":{\"start\":{\"line\":11,\"character\":4},\"end\":{\"line\":11,\"character\":8}}}"
  "]";
  cJSON *hier = cJSON_Parse(hier_json);
  assert(hier);
  auto syms = LspParseDocumentSymbols(hier, "/proj/a.cpp");
  cJSON_Delete(hier);
  assert(syms.size() == 3);
  assert(syms[0].name == "Foo" && syms[0].kind == 5 && syms[0].detail == "class Foo");
  assert(syms[0].line == 2 && syms[0].column == 6 && syms[0].depth == 0);
  assert(syms[0].container.empty() && syms[0].path == "/proj/a.cpp");
  assert(syms[1].name == "bar" && syms[1].container == "Foo" && syms[1].depth == 1);
  assert(syms[1].line == 4 && syms[1].column == 7);
  assert(syms[2].name == "main" && syms[2].depth == 0 && syms[2].container.empty());
  assert(std::string(LspSymbolKindName(syms[2].kind)) == "Function");

  // 2. Flat SymbolInformation[]: location.uri / range.start, containerName.
  const char *flat_json = "["
    "{\"name\":\"helper\",\"kind\":12,\"containerName\":\"util\","
     "\"location\":{\"uri\":\"file:///proj/b.cpp\",\"range\":{\"start\":{\"line\":7,\"character\":3},\"end\":{\"line\":7,\"character\":9}}}},"
    "{\"name\":\"\",\"kind\":13,\"location\":{\"uri\":\"file:///proj/b.cpp\"}}"
  "]";
  cJSON *flat = cJSON_Parse(flat_json);
  auto flat_syms = LspParseDocumentSymbols(flat, "/proj/b.cpp");
  cJSON_Delete(flat);
  assert(flat_syms.size() == 1); // nameless entry skipped
  assert(flat_syms[0].name == "helper" && flat_syms[0].container == "util");
  assert(flat_syms[0].path == "/proj/b.cpp" && flat_syms[0].line == 7 && flat_syms[0].column == 3);

  // 3. null / non-array results (e.g. an error response) give no symbols.
  assert(LspParseDocumentSymbols(nullptr, "/proj/a.cpp").empty());
  cJSON *null_item = cJSON_CreateNull();
  assert(LspParseDocumentSymbols(null_item, "/proj/a.cpp").empty());
  cJSON_Delete(null_item);

  // 4. Kind names: 1-based, out of range is "".
  assert(std::string(LspSymbolKindName(1)) == "File");
  assert(std::string(LspSymbolKindName(26)) == "TypeParameter");
  assert(std::string(LspSymbolKindName(0)).empty());
  assert(std::string(LspSymbolKindName(27)).empty());
}
REGISTER_TEST(test_lsp_document_symbols);

void test_lsp_workspace_symbols()
{
  const char *json = "["
    "{\"name\":\"Editor\",\"kind\":23,\"containerName\":\"\","
     "\"location\":{\"uri\":\"file:///proj/src/Editor%20Core.hpp\",\"range\":{\"start\":{\"line\":20,\"character\":7},\"end\":{\"line\":20,\"character\":13}}}},"
    // WorkspaceSymbol (LSP 3.17) whose location has no range: line 0.
    "{\"name\":\"Run\",\"kind\":12,\"location\":{\"uri\":\"file:///proj/main.cpp\"}},"
    // No location at all: unusable, dropped.
    "{\"name\":\"Ghost\",\"kind\":12}"
  "]";
  cJSON *parsed = cJSON_Parse(json);
  auto syms = LspParseWorkspaceSymbols(parsed);
  cJSON_Delete(parsed);
  assert(syms.size() == 2);
  assert(syms[0].name == "Editor" && syms[0].kind == 23);
  assert(syms[0].path == "/proj/src/Editor Core.hpp"); // percent-decoded
  assert(syms[0].line == 20 && syms[0].column == 7);
  assert(syms[1].name == "Run" && syms[1].path == "/proj/main.cpp" && syms[1].line == 0);

  assert(LspParseWorkspaceSymbols(nullptr).empty());
}
REGISTER_TEST(test_lsp_workspace_symbols);

void test_lsp_outline_and_picker_scroll()
{
  // 1. Symbol picker scroll calculation logic
  const float row_h = 38.0f;
  const float viewport = 200.0f; // fits ~5 rows

  auto calc_scroll = [row_h, viewport](int row, float current_scroll_y) -> float {
    float scroll_y = current_scroll_y;
    float target_y = (row == 0) ? 0.0f : (row + 1) * row_h;
    float row_bottom = (row + 2) * row_h;
    if (-scroll_y > target_y) {
      scroll_y = -target_y;
    } else if (-scroll_y + viewport < row_bottom) {
      scroll_y = -(row_bottom - viewport);
    }
    return scroll_y;
  };

  // Initially scrolled to top (scroll_y = 0). Row 0 is visible.
  assert(calc_scroll(0, 0.0f) == 0.0f);
  // Row 1 starts at 76, ends at 114. Still within viewport [0, 200].
  assert(calc_scroll(1, 0.0f) == 0.0f);
  // Row 2 ends at 152. Within viewport [0, 200].
  assert(calc_scroll(2, 0.0f) == 0.0f);
  // Row 3 ends at 190. Within viewport [0, 200].
  assert(calc_scroll(3, 0.0f) == 0.0f);
  // Row 4 ends at 228 > 200. Must scroll down so row 4 bottom touches 200.
  // -scroll_y + 200 < 228 -> scroll_y = -(228 - 200) = -28.
  assert(calc_scroll(4, 0.0f) == -28.0f);

  // Scrolled down at -28. Row 4 stays visible.
  assert(calc_scroll(4, -28.0f) == -28.0f);

  // Moving down to row 10: target_y = 11*38 = 418, bottom = 12*38 = 456.
  // -(456 - 200) = -256.
  float s10 = calc_scroll(10, -28.0f);
  assert(s10 == -256.0f);

  // Moving up from row 10 to row 5 while at -256:
  // target_y for row 5 is 6*38 = 228. Since -(-256) = 256 > 228,
  // it scrolls up to -228.
  float s5 = calc_scroll(5, s10);
  assert(s5 == -228.0f);

  // Selecting row 0 resets to 0 (top of picker with search input visible)
  assert(calc_scroll(0, s5) == 0.0f);

  // 2. Outline collapsing logic
  const char *hier_json = "["
    "{\"name\":\"ClassA\",\"kind\":5,"
     "\"range\":{\"start\":{\"line\":1,\"character\":0},\"end\":{\"line\":10,\"character\":1}},"
     "\"selectionRange\":{\"start\":{\"line\":1,\"character\":6},\"end\":{\"line\":1,\"character\":12}},"
     "\"children\":["
       "{\"name\":\"method1\",\"kind\":6,"
        "\"range\":{\"start\":{\"line\":2,\"character\":2},\"end\":{\"line\":4,\"character\":3}},"
        "\"selectionRange\":{\"start\":{\"line\":2,\"character\":7},\"end\":{\"line\":2,\"character\":14}}},"
       "{\"name\":\"method2\",\"kind\":6,"
        "\"range\":{\"start\":{\"line\":5,\"character\":2},\"end\":{\"line\":7,\"character\":3}},"
        "\"selectionRange\":{\"start\":{\"line\":5,\"character\":7},\"end\":{\"line\":5,\"character\":14}}}"
     "]},"
    "{\"name\":\"funcGlobal\",\"kind\":12,"
     "\"range\":{\"start\":{\"line\":12,\"character\":0},\"end\":{\"line\":15,\"character\":1}},"
     "\"selectionRange\":{\"start\":{\"line\":12,\"character\":4},\"end\":{\"line\":12,\"character\":14}}}"
  "]";

  cJSON *hier = cJSON_Parse(hier_json);
  assert(hier);
  auto symbols = LspParseDocumentSymbols(hier, "/test/file.cpp");
  cJSON_Delete(hier);

  assert(symbols.size() == 4);
  assert(symbols[0].name == "ClassA" && symbols[0].depth == 0);
  assert(symbols[1].name == "method1" && symbols[1].depth == 1);
  assert(symbols[2].name == "method2" && symbols[2].depth == 1);
  assert(symbols[3].name == "funcGlobal" && symbols[3].depth == 0);

  // Simulate rendering with ClassA collapsed
  std::unordered_set<std::string> collapsed;
  std::string key = symbols[0].container + "::" + symbols[0].name + ":" + std::to_string(symbols[0].line);
  collapsed.insert(key);

  std::vector<std::string> visible;
  for (size_t i = 0; i < symbols.size(); i++) {
    visible.push_back(symbols[i].name);
    std::string k = symbols[i].container + "::" + symbols[i].name + ":" + std::to_string(symbols[i].line);
    if (collapsed.count(k)) {
      int parent_depth = symbols[i].depth;
      while (i + 1 < symbols.size() && symbols[i + 1].depth > parent_depth) {
        i++;
      }
    }
  }

  // Children method1 and method2 should be skipped
  assert(visible.size() == 2);
  assert(visible[0] == "ClassA");
  assert(visible[1] == "funcGlobal");

  // Expanding ClassA shows all 4 symbols
  collapsed.erase(key);
  visible.clear();
  for (size_t i = 0; i < symbols.size(); i++) {
    visible.push_back(symbols[i].name);
    std::string k = symbols[i].container + "::" + symbols[i].name + ":" + std::to_string(symbols[i].line);
    if (collapsed.count(k)) {
      int parent_depth = symbols[i].depth;
      while (i + 1 < symbols.size() && symbols[i + 1].depth > parent_depth) {
        i++;
      }
    }
  }
  assert(visible.size() == 4);
}
REGISTER_TEST(test_lsp_outline_and_picker_scroll);

// Every form a hover's contents come in, as markdown.
void test_lsp_hover_markdown()
{
  auto convert = [](const char *json) {
    cJSON *parsed = cJSON_Parse(json);
    std::string md = LspHoverMarkdown(parsed);
    cJSON_Delete(parsed);
    return md;
  };
  // MarkupContent: markdown as is; plain text fenced, so it isn't read as markdown.
  assert(convert(R"({"kind":"markdown","value":"**x**: int"})") == "**x**: int");
  assert(convert(R"({"kind":"plaintext","value":"a *b*\nc"})") == "```\na *b*\nc\n```");
  // MarkedString: a string is markdown, {language, value} is code.
  assert(convert(R"("Docs here")") == "Docs here");
  assert(convert(R"({"language":"cpp","value":"int foo();"})") == "```cpp\nint foo();\n```");
  // A fence longer than any backticks inside.
  assert(convert(R"({"language":"md","value":"a ``` b"})") == "````md\na ``` b\n````");
  // Arrays: each part, a blank line between.
  assert(convert(R"(["Sig", {"language":"cpp","value":"int f();"}, ""])") == "Sig\n\n```cpp\nint f();\n```");
  assert(convert("null").empty());
  assert(LspHoverMarkdown(nullptr).empty());
}
REGISTER_TEST(test_lsp_hover_markdown);

// ---- Answers matched to requests by id (#147). The client's JsonRpc has no
// process (empty args): what it sends piles up in msg_in, and what the
// "server" answers is pushed into msg_out.

static std::vector<cJSON *> _LspDrainSent(LspClient &client)
{
  std::vector<cJSON *> sent;
  MsgQue::Packet packet;
  while (client.json_rpc.shared->msg_in.Peek(packet)) {
    std::string framed(packet.begin(), packet.end());
    size_t body = framed.find("\r\n\r\n");
    assert(body != std::string::npos);
    cJSON *json = cJSON_Parse(framed.c_str() + body + 4);
    assert(json != nullptr);
    sent.push_back(json);
  }
  return sent;
}

static void _LspFree(std::vector<cJSON *> &sent)
{
  for (cJSON *json : sent) cJSON_Delete(json);
  sent.clear();
}

static void _LspAnswer(LspClient &client, UZ id, const std::string &result)
{
  std::string json = "{\"jsonrpc\":\"2.0\",\"id\":" + std::to_string(id) + ",\"result\":" + result + "}";
  client.json_rpc.shared->msg_out.Send({(U8 *)json.data(), json.size()});
  client.Update();
}

static std::string _LspLocation(const char *path, int line)
{
  return std::string("{\"uri\":\"file://") + path + "\",\"range\":{\"start\":{\"line\":" + std::to_string(line) +
         ",\"character\":0},\"end\":{\"line\":" + std::to_string(line) + ",\"character\":1}}}";
}

void test_lsp_answers_matched_by_id()
{
  LspClient client({});
  {
    auto sent = _LspDrainSent(client);
    assert(sent.size() == 1);
    assert(std::string(cJSON_GetStringValue(cJSON_GetObjectItem(sent[0], "method"))) == "initialize");
    _LspFree(sent);
  }
  _LspAnswer(client, 1, "{}");
  assert(client.state == LspState::INIT_DONE);
  {
    auto sent = _LspDrainSent(client); // "initialized"
    _LspFree(sent);
  }

  // Real files: NormalizePath resolves them.
  namespace fs = std::filesystem;
  fs::path dir = fs::temp_directory_path() / "redactor lsp answers";
  fs::create_directories(dir);
  std::string a_path = (dir / "a.cpp").string(), b_path = (dir / "b.cpp").string();
  std::ofstream(a_path) << "int a;";
  std::ofstream(b_path) << "int b;";
  const char *a = a_path.c_str();
  const char *b = b_path.c_str();
  client.SendOpenFile({.path = a, .file = "int a;"});
  client.SendOpenFile({.path = b, .file = "int b;"});
  assert(client.Version(a) == 1 && client.Version(b) == 1);

  int editor_a = 0, editor_b = 0; // owners
  auto at = [](const char *path, int line) {
    return LspClientMsgReqDefinition{.text_document_uri = path, .cursor_line = line, .cursor_column = 0};
  };

  // 1. A slow answer to a superseded request is dropped, not applied over
  // the newer one: the older is cancelled ($/cancelRequest).
  std::vector<int> gone_to;
  auto record = [&gone_to](std::optional<LspDefinitionResult> target) {
    gone_to.push_back(target ? (int)target->line : -1);
  };
  UZ old_id = client.SendReqDefinition(at(a, 1), &editor_a, record);
  UZ new_id = client.SendReqDefinition(at(a, 2), &editor_a, record);
  assert(old_id != new_id);
  assert(client.Pending(&editor_a, "textDocument/definition") == new_id);
  {
    auto sent = _LspDrainSent(client);
    bool cancelled = false;
    for (cJSON *msg : sent) {
      if (std::string(cJSON_GetStringValue(cJSON_GetObjectItem(msg, "method"))) == "$/cancelRequest") {
        cancelled = (UZ)cJSON_GetObjectItem(cJSON_GetObjectItem(msg, "params"), "id")->valuedouble == old_id;
      }
    }
    assert(cancelled);
    _LspFree(sent);
  }
  _LspAnswer(client, new_id, _LspLocation(a, 20));
  _LspAnswer(client, old_id, _LspLocation(a, 10)); // arrives late
  assert(gone_to == std::vector<int>{20});

  // 2. Different owners don't supersede each other, and each answer goes to
  // the request it answers, whatever order they come in.
  std::optional<LspHoverInfo> hover_a, hover_b;
  UZ hover_a_id = client.SendReqHover({.text_document_uri = a, .cursor_line = 0, .cursor_column = 0}, &editor_a,
    [&hover_a](std::optional<LspHoverInfo> h) { hover_a = h; });
  UZ hover_b_id = client.SendReqHover({.text_document_uri = b, .cursor_line = 0, .cursor_column = 0}, &editor_b,
    [&hover_b](std::optional<LspHoverInfo> h) { hover_b = h; });
  _LspAnswer(client, hover_b_id, "{\"contents\":\"from b\"}");
  _LspAnswer(client, hover_a_id, "{\"contents\":\"from a\"}");
  assert(hover_a && hover_a->text == "from a");
  assert(hover_b && hover_b->text == "from b");

  // 3. An answer for a document that changed since it was asked is stale:
  // the callback gets the empty value. Versions are per document, so an
  // edit to b doesn't make a request about a stale.
  gone_to.clear();
  UZ stale_id = client.SendReqDefinition(at(a, 0), &editor_a, record);
  client.SendChangeFile({.path = a, .file = "int a2;"});
  assert(client.Version(a) == 2 && client.Version(b) == 1);
  _LspAnswer(client, stale_id, _LspLocation(a, 30));
  UZ fresh_id = client.SendReqDefinition(at(a, 0), &editor_a, record);
  client.SendEditFile({.path = b, .edit = "x", .from_line = 0, .from_column = 0, .to_line = 0, .to_column = 0});
  _LspAnswer(client, fresh_id, _LspLocation(a, 40));
  assert((gone_to == std::vector<int>{-1, 40}));

  // 4. An owner going away cancels its requests: their answers go nowhere.
  bool called = false;
  UZ orphan_id = client.SendReqReferences({.text_document_uri = a, .cursor_line = 0, .cursor_column = 0}, &editor_b,
    [&called](std::vector<LspLocation>) { called = true; });
  client.CancelRequests(&editor_b);
  assert(client.Pending(&editor_b, "textDocument/references") == 0);
  _LspAnswer(client, orphan_id, "[" + _LspLocation(a, 1) + "]");
  assert(!called);

  // 5. An error answer still ends the request, with the empty value.
  std::optional<std::vector<LspSymbol>> symbols;
  UZ symbols_id = client.SendReqWorkspaceSymbol({.query = "x"}, nullptr,
    [&symbols](std::vector<LspSymbol> s) { symbols = std::move(s); });
  std::string error = "{\"jsonrpc\":\"2.0\",\"id\":" + std::to_string(symbols_id) +
                      ",\"error\":{\"code\":-32601,\"message\":\"no\"}}";
  client.json_rpc.shared->msg_out.Send({(U8 *)error.data(), error.size()});
  client.Update();
  assert(symbols && symbols->empty());

  // 6. No owner: never superseded; both answers arrive.
  int answered = 0;
  UZ first = client.SendReqHover({.text_document_uri = a, .cursor_line = 0, .cursor_column = 0}, nullptr,
    [&answered](std::optional<LspHoverInfo>) { answered++; });
  UZ second = client.SendReqHover({.text_document_uri = a, .cursor_line = 0, .cursor_column = 0}, nullptr,
    [&answered](std::optional<LspHoverInfo>) { answered++; });
  _LspAnswer(client, second, "null");
  _LspAnswer(client, first, "null");
  assert(answered == 2);

  // 7. Closing forgets the document's version; reopening starts again at 1.
  client.SendCloseFile({.path = a});
  assert(client.Version(a) == 0);
  client.SendOpenFile({.path = a, .file = "int a;"});
  assert(client.Version(a) == 1);
  assert(client.requests.empty());

  auto sent = _LspDrainSent(client);
  _LspFree(sent);
  fs::remove_all(dir);
}
REGISTER_TEST(test_lsp_answers_matched_by_id);

// ---- Request timeouts. The clock is the test's, so nothing depends on how
// fast the machine runs.

static void _RpcFeed(JsonRpc &rpc, const std::string &json)
{
  rpc.shared->msg_out.Send({(U8 *)json.data(), json.size()});
}

static std::string _RpcAnswer(UZ id)
{
  return "{\"jsonrpc\":\"2.0\",\"id\":" + std::to_string(id) + ",\"result\":{}}";
}

void test_jsonrpc_request_timeouts()
{
  JsonRpc rpc({});
  U64 now = 1000;
  rpc.clock = [&now] { return now; };
  rpc.timeout_for = [](std::string_view method) -> U64 { return method == "slow" ? 100 : 0; };
  JsonRpcMsg msg;
  JsonWriter none;

  UZ slow = rpc.Send(JsonRpcMsg::Kind::REQUEST, "slow", none);
  UZ fast = rpc.Send(JsonRpcMsg::Kind::REQUEST, "fast", none); // no timeout
  assert(!rpc.Recv(msg));
  now += 99;
  assert(!rpc.Recv(msg));

  // At its deadline it comes back once, as an error reply.
  now += 1;
  assert(rpc.Recv(msg));
  assert(msg.kind == JsonRpcMsg::Kind::RESPONSE && msg.timed_out);
  assert(msg.request_id == slow && msg.method == "slow");
  assert(msg.params == nullptr && msg.error != nullptr);
  assert(cJSON_GetNumberValue(cJSON_GetObjectItem(msg.error, "code")) == JSONRPC_REQUEST_TIMED_OUT);
  assert(std::string(cJSON_GetStringValue(cJSON_GetObjectItem(msg.error, "message"))) ==
         "No answer to slow within 100 ms");
  assert(rpc.ids.size() == 1 && rpc.ids[0].id == fast);
  now += 100'000;
  assert(!rpc.Recv(msg)); // once; "fast" waits as long as it takes

  // Its late answer (a result, or an error) is dropped without stopping
  // what comes after it.
  _RpcFeed(rpc, _RpcAnswer(slow));
  _RpcFeed(rpc, "{\"jsonrpc\":\"2.0\",\"method\":\"note\"}");
  assert(rpc.Recv(msg));
  assert(msg.kind == JsonRpcMsg::Kind::NOTIFICATION && msg.method == "note" && !msg.timed_out);
  assert(!rpc.Recv(msg));
  _RpcFeed(rpc, _RpcAnswer(fast));
  assert(rpc.Recv(msg));
  assert(msg.kind == JsonRpcMsg::Kind::RESPONSE && msg.request_id == fast && !msg.timed_out);
  assert(rpc.ids.empty());

  // An answer already in by the time it's polled wins over the deadline.
  UZ answered = rpc.Send(JsonRpcMsg::Kind::REQUEST, "slow", none);
  now += 1000;
  _RpcFeed(rpc, _RpcAnswer(answered));
  assert(rpc.Recv(msg));
  assert(msg.request_id == answered && !msg.timed_out && msg.error == nullptr);
  assert(!rpc.Recv(msg));

  // The clock starts when a request goes out, not while Lock() holds it.
  rpc.Lock();
  UZ held = rpc.Send(JsonRpcMsg::Kind::REQUEST, "slow", none);
  now += 1000;
  assert(!rpc.Recv(msg));
  rpc.Unlock();
  now += 99;
  assert(!rpc.Recv(msg));
  now += 1;
  assert(rpc.Recv(msg) && msg.timed_out && msg.request_id == held);

  // An error answer to a request that timed out is late too.
  UZ refused = rpc.Send(JsonRpcMsg::Kind::REQUEST, "slow", none);
  now += 100;
  assert(rpc.Recv(msg) && msg.timed_out && msg.request_id == refused);
  _RpcFeed(rpc, "{\"jsonrpc\":\"2.0\",\"id\":" + std::to_string(refused) +
                ",\"error\":{\"code\":-32800,\"message\":\"cancelled\"}}");
  assert(!rpc.Recv(msg));
}
REGISTER_TEST(test_jsonrpc_request_timeouts);

void test_lsp_request_timeout_policy()
{
  assert(LspRequestTimeoutMs("initialize") == 0);
  assert(LspRequestTimeoutMs("textDocument/hover") == 30'000);
  assert(LspRequestTimeoutMs("workspace/executeCommand") > LspRequestTimeoutMs("textDocument/hover"));
  assert(LspRequestTimeoutMs("shutdown") > 0);

  LspClient client({});
  U64 now = 1000;
  client.json_rpc.clock = [&now] { return now; };
  {
    auto sent = _LspDrainSent(client);
    _LspFree(sent);
  }
  // initialize has no deadline: an indexing server may take its time.
  now += 3'600'000;
  client.Update();
  assert(client.state == LspState::INIT_SENT);
  _LspAnswer(client, 1, "{}");
  assert(client.state == LspState::INIT_DONE);
  {
    auto sent = _LspDrainSent(client);
    _LspFree(sent);
  }

  // A hover nobody answers: after 30 s its on_result runs once, empty, and
  // the server is told to drop it.
  int calls = 0;
  bool had_value = true;
  int owner = 0;
  UZ id = client.SendReqHover({.text_document_uri = "/nowhere/a.cpp", .cursor_line = 0, .cursor_column = 0}, &owner,
                              [&](std::optional<LspHoverInfo> info) { calls++; had_value = info.has_value(); });
  {
    auto sent = _LspDrainSent(client);
    _LspFree(sent);
  }
  now += 29'999;
  client.Update();
  assert(calls == 0 && client.Pending(&owner, "textDocument/hover") == id);
  now += 1;
  client.Update();
  assert(calls == 1 && !had_value);
  assert(client.Pending(&owner, "textDocument/hover") == 0);
  assert(client.requests.empty() && client.json_rpc.ids.empty());
  {
    auto sent = _LspDrainSent(client);
    assert(sent.size() == 1);
    assert(std::string(cJSON_GetStringValue(cJSON_GetObjectItem(sent[0], "method"))) == "$/cancelRequest");
    assert((UZ)cJSON_GetNumberValue(cJSON_GetObjectItem(cJSON_GetObjectItem(sent[0], "params"), "id")) == id);
    _LspFree(sent);
  }

  // The answer that comes after all is dropped: on_result doesn't run again.
  _LspAnswer(client, id, "{\"contents\":\"late\"}");
  assert(calls == 1);
}
REGISTER_TEST(test_lsp_request_timeout_policy);

// ---- Work the server reports ($/progress) and requests it sends us (#157).

static void _LspFeed(LspClient &client, const std::string &json)
{
  client.json_rpc.shared->msg_out.Send({(U8 *)json.data(), json.size()});
  client.Update();
}

// The answer the client sent to the server's request `id`; nullptr if none.
static cJSON *_LspReplyTo(std::vector<cJSON *> &sent, int id)
{
  for (cJSON *msg : sent) {
    cJSON *msg_id = cJSON_GetObjectItem(msg, "id");
    if (msg_id && cJSON_IsNumber(msg_id) && msg_id->valueint == id && !cJSON_HasObjectItem(msg, "method")) {
      return msg;
    }
  }
  return nullptr;
}

void test_lsp_progress_and_server_requests()
{
  namespace fs = std::filesystem;
  fs::path root = fs::temp_directory_path() / "redactor lsp progress";
  fs::create_directories(root);
  LspClient client({}, root.string());
  {
    // initialize says we take progress reports.
    auto sent = _LspDrainSent(client);
    cJSON *window = cJSON_GetObjectItem(cJSON_GetObjectItem(cJSON_GetObjectItem(sent[0], "params"), "capabilities"), "window");
    assert(cJSON_IsTrue(cJSON_GetObjectItem(window, "workDoneProgress")));
    _LspFree(sent);
  }
  _LspAnswer(client, 1, "{}");
  {
    auto sent = _LspDrainSent(client);
    _LspFree(sent);
  }

  // 1. Requests the server sends get answers.
  _LspFeed(client, "{\"jsonrpc\":\"2.0\",\"id\":7,\"method\":\"window/workDoneProgress/create\",\"params\":{\"token\":\"idx\"}}");
  _LspFeed(client, "{\"jsonrpc\":\"2.0\",\"id\":8,\"method\":\"workspace/configuration\","
                   "\"params\":{\"items\":[{\"section\":\"a\"},{\"section\":\"b\"}]}}");
  _LspFeed(client, "{\"jsonrpc\":\"2.0\",\"id\":\"w\",\"method\":\"workspace/workspaceFolders\"}");
  _LspFeed(client, "{\"jsonrpc\":\"2.0\",\"id\":9,\"method\":\"made/up\"}");
  {
    auto sent = _LspDrainSent(client);
    cJSON *create = _LspReplyTo(sent, 7);
    assert(create && cJSON_IsNull(cJSON_GetObjectItem(create, "result")));
    cJSON *config = _LspReplyTo(sent, 8);
    assert(config && cJSON_GetArraySize(cJSON_GetObjectItem(config, "result")) == 2);
    cJSON *folders = nullptr;
    for (cJSON *msg : sent) {
      if (cJSON_IsString(cJSON_GetObjectItem(msg, "id"))) folders = msg; // string ids echo back as is
    }
    assert(folders && cJSON_GetArraySize(cJSON_GetObjectItem(folders, "result")) == 1);
    cJSON *unknown = _LspReplyTo(sent, 9);
    assert(unknown && cJSON_GetObjectItem(cJSON_GetObjectItem(unknown, "error"), "code")->valueint == -32601);
    _LspFree(sent);
  }

  // 2. Progress: begin, report and end; number tokens work as well as strings.
  auto progress = [&](const std::string &token, const std::string &value) {
    _LspFeed(client, "{\"jsonrpc\":\"2.0\",\"method\":\"$/progress\",\"params\":{\"token\":" + token +
                     ",\"value\":" + value + "}}");
  };
  assert(client.progress.empty() && client.progress_ended == 0);
  progress("\"idx\"", "{\"kind\":\"begin\",\"title\":\"indexing\",\"percentage\":0}");
  progress("3", "{\"kind\":\"begin\",\"title\":\"Loading\",\"message\":\"crates\"}");
  assert(client.progress.size() == 2);
  assert(LspProgressText(client.progress[0]) == "indexing 0%");
  assert(LspProgressText(client.progress[1]) == "Loading: crates");

  progress("\"idx\"", "{\"kind\":\"report\",\"message\":\"40/80\",\"percentage\":50}");
  assert(LspProgressText(client.progress[0]) == "indexing 50%");
  assert(client.progress[0].message == "40/80");

  progress("\"idx\"", "{\"kind\":\"end\"}");
  assert(client.progress.size() == 1 && client.progress[0].token == "3");
  assert(client.progress_ended == 1);
  progress("\"never-began\"", "{\"kind\":\"end\"}"); // ignored
  progress("3", "{\"kind\":\"end\"}");
  assert(client.progress.empty() && client.progress_ended == 2);
  fs::remove_all(root);
}
REGISTER_TEST(test_lsp_progress_and_server_requests);

// ---- Positions in UTF-16 (the server's) and code points (the editor's).

void test_lsp_utf16_columns()
{
  // a: 1 byte, é: 2, 😀: 4 (a surrogate pair in UTF-16), b: 1.
  std::string_view line = "a\xC3\xA9\xF0\x9F\x98\x80" "b";
  const I64 utf16[] = {0, 1, 2, 4, 5};
  for (I64 column = 0; column <= 4; column++) {
    assert(LspUtf16Column(line, column) == utf16[column]);
    assert(LspCodepointColumn(line, utf16[column]) == column);
  }
  assert(LspUtf16Column(line, 6) == 7);     // past the end: the excess kept
  assert(LspCodepointColumn(line, 7) == 6);
  assert(LspCodepointColumn(line, 3) == 2); // inside the pair: before the emoji
  assert(LspUtf16Column("", 3) == 3 && LspCodepointColumn("", 3) == 3);
}
REGISTER_TEST(test_lsp_utf16_columns);

static cJSON *_LspSentMethod(std::vector<cJSON *> &sent, std::string_view method)
{
  for (cJSON *msg : sent) {
    const char *m = cJSON_GetStringValue(cJSON_GetObjectItem(msg, "method"));
    if (m && method == m) return msg;
  }
  return nullptr;
}

static int _LspCharacter(cJSON *position)
{
  return cJSON_GetObjectItem(position, "character")->valueint;
}

// Requests and edits go out in UTF-16, and positions in answers come back
// as the editor's columns, in the document they're about: an open one as
// the server has it, any other as it is on disk.
void test_lsp_utf16_positions()
{
  namespace fs = std::filesystem;
  fs::path dir = fs::temp_directory_path() / "redactor lsp utf16";
  fs::create_directories(dir);
  dir = fs::canonical(dir);  // as paths read from a server's answers are (macOS's /var is a link)
  std::string a_path = (dir / "a.cpp").string(), b_path = (dir / "b.cpp").string();
  const char *a_text = "\xC3\xA9\xF0\x9F\x98\x80x = 1;\nint y;"; // é😀x: x at column 2
  std::ofstream(b_path, std::ios::binary) << "\xF0\x9F\x98\x80" "bar();\n";
  std::ofstream(a_path, std::ios::binary) << a_text;
  const char *a = a_path.c_str();
  std::string a_uri = NormalizePath(a_path), b_uri = NormalizePath(b_path);

  LspClient client({});
  {
    auto sent = _LspDrainSent(client);
    cJSON *encodings = cJSON_GetObjectItem(cJSON_GetObjectItem(cJSON_GetObjectItem(
      cJSON_GetObjectItem(sent[0], "params"), "capabilities"), "general"), "positionEncodings");
    assert(cJSON_GetArraySize(encodings) == 1);
    assert(std::string(cJSON_GetStringValue(cJSON_GetArrayItem(encodings, 0))) == "utf-16");
    _LspFree(sent);
  }
  _LspAnswer(client, 1, "{\"capabilities\":{\"positionEncoding\":\"utf-16\"}}");
  {
    auto sent = _LspDrainSent(client);
    _LspFree(sent);
  }
  client.SendOpenFile({.path = a, .file = a_text});

  // 1. A request's position: x is column 2, UTF-16 3.
  UZ hover_id = client.SendReqHover({.text_document_uri = a, .cursor_line = 0, .cursor_column = 2}, nullptr,
                                    [](std::optional<LspHoverInfo>) {});
  {
    auto sent = _LspDrainSent(client);
    cJSON *hover = _LspSentMethod(sent, "textDocument/hover");
    assert(_LspCharacter(cJSON_GetObjectItem(cJSON_GetObjectItem(hover, "params"), "position")) == 3);
    _LspFree(sent);
  }
  _LspAnswer(client, hover_id, "null");

  // 2. An edit's range is converted with the text before it, and what the
  // client keeps of the document follows: z before x, then a request after z.
  client.SendEditFile({.path = a, .edit = "z", .from_line = 0, .from_column = 2, .to_line = 0, .to_column = 2});
  assert(client.texts[a_uri][0] == "\xC3\xA9\xF0\x9F\x98\x80zx = 1;");
  client.SendEditFile({.path = a, .edit = "", .from_line = 0, .from_column = 0, .to_line = 0, .to_column = 1}); // é
  assert(client.texts[a_uri][0] == "\xF0\x9F\x98\x80zx = 1;");
  client.SendEditFile({.path = a, .edit = "\xC3\xA9", .from_line = 0, .from_column = 0, .to_line = 0, .to_column = 0});
  client.SendReqDefinition({.text_document_uri = a, .cursor_line = 0, .cursor_column = 3}, nullptr,
                           [](std::optional<LspDefinitionResult>) {});
  {
    auto sent = _LspDrainSent(client);
    std::vector<int> starts;
    for (cJSON *msg : sent) {
      cJSON *changes = cJSON_GetObjectItem(cJSON_GetObjectItem(msg, "params"), "contentChanges");
      if (changes) {
        cJSON *range = cJSON_GetObjectItem(cJSON_GetArrayItem(changes, 0), "range");
        starts.push_back(_LspCharacter(cJSON_GetObjectItem(range, "start")));
        starts.push_back(_LspCharacter(cJSON_GetObjectItem(range, "end")));
      }
    }
    assert((starts == std::vector<int>{3, 3, 0, 1, 0, 0}));
    cJSON *definition = _LspSentMethod(sent, "textDocument/definition");
    assert(_LspCharacter(cJSON_GetObjectItem(cJSON_GetObjectItem(definition, "params"), "position")) == 4);
    _LspFree(sent);
  }

  // 3. Answers: in the open document, in a file that isn't open, and a
  // LocationLink's target rather than its origin.
  auto location = [](const std::string &uri, int line, int character) {
    return "{\"uri\":\"" + uri + "\",\"range\":{\"start\":{\"line\":" + std::to_string(line) + ",\"character\":" +
           std::to_string(character) + "},\"end\":{\"line\":" + std::to_string(line) + ",\"character\":" +
           std::to_string(character + 1) + "}}}";
  };
  std::vector<LspLocation> refs;
  UZ refs_id = client.SendReqReferences({.text_document_uri = a, .cursor_line = 0, .cursor_column = 0}, nullptr,
                                        [&refs](std::vector<LspLocation> r) { refs = std::move(r); });
  _LspAnswer(client, refs_id, "[" + location(a_uri, 0, 4) + "," + location(b_uri, 0, 2) + "," + location(a_uri, 1, 4) + "]");
  assert(refs.size() == 3);
  assert(refs[0].column == 3 && refs[0].end_column == 4); // x, after é😀z
  assert(refs[1].path == b_path && refs[1].column == 1);  // b, after 😀, read from disk
  assert(refs[2].column == 4);                            // an ASCII line: as it is

  std::optional<LspDefinitionResult> target;
  UZ link_id = client.SendReqDefinition({.text_document_uri = a, .cursor_line = 0, .cursor_column = 0}, nullptr,
                                        [&target](std::optional<LspDefinitionResult> t) { target = t; });
  _LspAnswer(client, link_id, "[{\"originSelectionRange\":{\"start\":{\"line\":0,\"character\":4},\"end\":{\"line\":0,\"character\":5}},"
                              "\"targetUri\":\"" + b_uri + "\","
                              "\"targetRange\":{\"start\":{\"line\":0,\"character\":0},\"end\":{\"line\":0,\"character\":8}},"
                              "\"targetSelectionRange\":{\"start\":{\"line\":0,\"character\":2},\"end\":{\"line\":0,\"character\":5}}}]");
  assert(target && target->path == b_path && target->column == 1);

  // 4. A workspace edit: each file's edits by that file's text.
  std::optional<LspWorkspaceEdit> rename;
  UZ rename_id = client.SendReqRename({.text_document_uri = a, .cursor_line = 0, .cursor_column = 3, .new_name = "w"},
                                      nullptr, [&rename](std::optional<LspWorkspaceEdit> r) { rename = std::move(r); });
  auto edit = [](int from, int to) {
    return "{\"range\":{\"start\":{\"line\":0,\"character\":" + std::to_string(from) + "},\"end\":{\"line\":0,\"character\":" +
           std::to_string(to) + "}},\"newText\":\"w\"}";
  };
  _LspAnswer(client, rename_id, "{\"changes\":{\"" + a_uri + "\":[" + edit(4, 5) + "]},"
                                "\"documentChanges\":[{\"textDocument\":{\"uri\":\"" + b_uri + "\",\"version\":null},"
                                "\"edits\":[" + edit(2, 5) + "]}]}");
  assert(rename && rename->changes.size() == 2);
  assert(rename->changes[0].second[0].start_col == 3 && rename->changes[0].second[0].end_col == 4);
  assert(rename->changes[1].second[0].start_col == 1 && rename->changes[1].second[0].end_col == 4);

  // 5. Diagnostics.
  _LspFeed(client, "{\"jsonrpc\":\"2.0\",\"method\":\"textDocument/publishDiagnostics\",\"params\":{\"uri\":\"" + a_uri +
                   "\",\"diagnostics\":[{\"range\":{\"start\":{\"line\":0,\"character\":1},\"end\":{\"line\":0,\"character\":4}},"
                   "\"severity\":1,\"message\":\"m\"}]}}");
  assert(client.diagnostics.size() == 1);
  assert(client.diagnostics[0].col_start == 1 && client.diagnostics[0].col_end == 3); // 😀z

  // 6. A signature's parameter, by UTF-16 offsets into its label.
  std::optional<LspSignatureHelp> help;
  UZ help_id = client.SendReqSignatureHelp({.text_document_uri = a, .cursor_line = 0, .cursor_column = 0}, nullptr,
                                           [&help](std::optional<LspSignatureHelp> h) { help = std::move(h); });
  _LspAnswer(client, help_id, "{\"signatures\":[{\"label\":\"f(\xC3\xA9, int x)\",\"parameters\":[{\"label\":[5,10]}]}]}");
  assert(help && help->signatures[0].parameters[0].label == "int x");

  // 7. Closing forgets the text.
  client.SendCloseFile({.path = a});
  assert(!client.texts.contains(a_uri));

  auto sent = _LspDrainSent(client);
  _LspFree(sent);
  fs::remove_all(dir);
}
REGISTER_TEST(test_lsp_utf16_positions);

// ---- Code actions: fixes for the diagnostics asked about, commands, and
// the edits a server applies with workspace/applyEdit.

void test_lsp_code_actions()
{
  namespace fs = std::filesystem;
  fs::path dir = fs::temp_directory_path() / "redactor lsp code actions";
  fs::create_directories(dir);
  dir = fs::canonical(dir);  // as paths read from a server's answers are (macOS's /var is a link)
  std::string a_path = (dir / "a.cpp").string();
  const char *a_text = "\xC3\xA9\xF0\x9F\x98\x80 x\nint y\nint z;\n"; // é😀 x
  std::ofstream(a_path, std::ios::binary) << a_text;
  const char *a = a_path.c_str();
  std::string a_uri = NormalizePath(a_path);

  LspClient client({});
  {
    auto sent = _LspDrainSent(client);
    cJSON *capabilities = cJSON_GetObjectItem(cJSON_GetObjectItem(sent[0], "params"), "capabilities");
    cJSON *code_action = cJSON_GetObjectItem(cJSON_GetObjectItem(capabilities, "textDocument"), "codeAction");
    assert(cJSON_IsObject(cJSON_GetObjectItem(code_action, "codeActionLiteralSupport")));
    cJSON *workspace = cJSON_GetObjectItem(capabilities, "workspace");
    assert(cJSON_IsTrue(cJSON_GetObjectItem(workspace, "applyEdit")));
    assert(cJSON_IsObject(cJSON_GetObjectItem(workspace, "executeCommand")));
    _LspFree(sent);
  }
  _LspAnswer(client, 1, "{}");
  client.SendOpenFile({.path = a, .file = a_text});
  {
    auto sent = _LspDrainSent(client);
    _LspFree(sent);
  }

  // 1. A request names the diagnostics on its lines, as the server sent
  // them: UTF-16 positions and fields the editor doesn't read (code).
  const std::string on_x = "{\"range\":{\"start\":{\"line\":0,\"character\":4},\"end\":{\"line\":0,\"character\":5}},"
                           "\"severity\":1,\"code\":\"undeclared\",\"message\":\"x?\"}";
  const std::string on_y = "{\"range\":{\"start\":{\"line\":1,\"character\":4},\"end\":{\"line\":1,\"character\":5}},"
                           "\"severity\":1,\"message\":\"';'?\"}";
  _LspFeed(client, "{\"jsonrpc\":\"2.0\",\"method\":\"textDocument/publishDiagnostics\",\"params\":{\"uri\":\"" + a_uri +
                   "\",\"diagnostics\":[" + on_x + "," + on_y + "]}}");
  assert(client.diagnostics.size() == 2 && client.diagnostics[0].col_start == 3);

  std::vector<LspCodeAction> actions;
  UZ actions_id = client.SendReqCodeAction({.text_document_uri = a, .start_line = 0, .start_column = 3,
                                            .end_line = 0, .end_column = 3}, nullptr,
                                           [&actions](std::vector<LspCodeAction> got) { actions = std::move(got); });
  {
    auto sent = _LspDrainSent(client);
    cJSON *request = _LspSentMethod(sent, "textDocument/codeAction");
    cJSON *context = cJSON_GetObjectItem(cJSON_GetObjectItem(request, "params"), "context");
    cJSON *diagnostics = cJSON_GetObjectItem(context, "diagnostics");
    assert(cJSON_GetArraySize(diagnostics) == 1);
    cJSON *expected = cJSON_Parse(on_x.c_str());
    assert(cJSON_Compare(cJSON_GetArrayItem(diagnostics, 0), expected, true));
    cJSON_Delete(expected);
    _LspFree(sent);
  }

  // 2. The answer: a fix with an edit, a refactoring that is a command,
  // a bare Command, and two that can't be used (no edit or command; disabled).
  _LspAnswer(client, actions_id,
    "[{\"title\":\"insert ';'\",\"kind\":\"quickfix\",\"isPreferred\":true,\"edit\":{\"changes\":{\"" + a_uri +
    "\":[{\"range\":{\"start\":{\"line\":1,\"character\":5},\"end\":{\"line\":1,\"character\":5}},\"newText\":\";\"}]}}},"
    "{\"title\":\"Extract to function\",\"kind\":\"refactor\",\"command\":{\"title\":\"Extract to function\","
    "\"command\":\"clangd.applyTweak\",\"arguments\":[{\"tweakID\":\"ExtractFunction\",\"file\":\"" + a_uri + "\"}]}},"
    "{\"title\":\"Apply fix\",\"command\":\"clangd.applyFix\",\"arguments\":[1,\"two\"]},"
    "{\"title\":\"Nothing\",\"kind\":\"quickfix\"},"
    "{\"title\":\"Disabled\",\"disabled\":{\"reason\":\"no\"},\"edit\":{\"changes\":{}}}]");
  assert(actions.size() == 3);
  assert(actions[0].title == "insert ';'" && actions[0].is_preferred && actions[0].edit && !actions[0].command);
  assert(actions[1].command && actions[1].command->command == "clangd.applyTweak" && !actions[1].edit);
  assert(actions[2].command && actions[2].command->command == "clangd.applyFix");
  assert(actions[2].command->arguments == "[1,\"two\"]");

  // 3. Running a command sends its arguments as they came.
  client.SendReqExecuteCommand(*actions[1].command);
  {
    auto sent = _LspDrainSent(client);
    cJSON *execute = _LspSentMethod(sent, "workspace/executeCommand");
    cJSON *params = cJSON_GetObjectItem(execute, "params");
    assert(std::string(cJSON_GetStringValue(cJSON_GetObjectItem(params, "command"))) == "clangd.applyTweak");
    cJSON *arguments = cJSON_GetObjectItem(params, "arguments");
    assert(cJSON_IsArray(arguments));
    assert(std::string(cJSON_GetStringValue(cJSON_GetObjectItem(cJSON_GetArrayItem(arguments, 0), "tweakID"))) == "ExtractFunction");
    _LspFree(sent);
  }

  // 4. The edit the command makes comes as workspace/applyEdit: applied
  // through apply_edit, in the editor's columns, and answered.
  std::vector<LspWorkspaceEdit> applied;
  client.apply_edit = [&applied](const LspWorkspaceEdit &edit) { applied.push_back(edit); return true; };
  const std::string apply = "{\"jsonrpc\":\"2.0\",\"id\":5,\"method\":\"workspace/applyEdit\",\"params\":{\"edit\":{\"changes\":{\"" +
                            a_uri + "\":[{\"range\":{\"start\":{\"line\":0,\"character\":4},\"end\":{\"line\":0,\"character\":5}},"
                            "\"newText\":\"f()\"}]}}}}";
  _LspFeed(client, apply);
  assert(applied.size() == 1);
  const LspTextEdit &text_edit = applied[0].changes[0].second[0];
  assert(applied[0].changes[0].first == a_path && text_edit.start_col == 3 && text_edit.end_col == 4);
  {
    auto sent = _LspDrainSent(client);
    cJSON *reply = _LspReplyTo(sent, 5);
    assert(reply && cJSON_IsTrue(cJSON_GetObjectItem(cJSON_GetObjectItem(reply, "result"), "applied")));
    _LspFree(sent);
  }
  // Nothing to apply it with: refused.
  client.apply_edit = nullptr;
  _LspFeed(client, apply);
  {
    auto sent = _LspDrainSent(client);
    cJSON *reply = _LspReplyTo(sent, 5);
    assert(reply && cJSON_IsFalse(cJSON_GetObjectItem(cJSON_GetObjectItem(reply, "result"), "applied")));
    _LspFree(sent);
  }

  fs::remove_all(dir);
}
REGISTER_TEST(test_lsp_code_actions);

// The same with clangd, if it's installed: a fix for a missing ';' comes as
// an edit, and a refactoring's command comes back as workspace/applyEdit.
void test_lsp_code_actions_with_clangd()
{
  if (std::system("clangd --version > /dev/null 2>&1") != 0) TestSkip("clangd not installed");
  namespace fs = std::filesystem;
  fs::path dir = fs::temp_directory_path() / "redactor lsp code actions clangd";
  fs::remove_all(dir);
  fs::create_directories(dir);
  fs::path file = dir / "main.cpp";
  const std::string text = "int main() {\n  int x = 1\n  return x;\n}\n";
  std::ofstream(file, std::ios::binary) << text;

  LspClient client({"clangd"}, dir.string());
  std::vector<LspWorkspaceEdit> applied;
  client.apply_edit = [&applied](const LspWorkspaceEdit &edit) { applied.push_back(edit); return true; };
  auto pump = [&client](auto done) {
    auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(15);
    while (!done() && std::chrono::steady_clock::now() < deadline) {
      client.Update();
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    return done();
  };
  assert(pump([&] { return client.state == LspState::INIT_DONE; }));
  client.SendOpenFile({.path = file.string(), .file = text});
  assert(pump([&] { return !client.diagnostics.empty(); }));

  // clangd reports the missing ';' where the next statement starts.
  auto code_actions = [&](I64 start_line, I64 start_column, I64 end_line, I64 end_column) {
    std::optional<std::vector<LspCodeAction>> actions;
    client.SendReqCodeAction({.text_document_uri = file.string(), .start_line = start_line, .start_column = start_column,
                              .end_line = end_line, .end_column = end_column}, nullptr,
                             [&actions](std::vector<LspCodeAction> got) { actions = std::move(got); });
    assert(pump([&] { return actions.has_value(); }));
    return *actions;
  };
  std::vector<LspCodeAction> at_return = code_actions(2, 2, 2, 2);
  auto fix = std::find_if(at_return.begin(), at_return.end(),
                          [](const LspCodeAction &action) { return action.kind == "quickfix" && action.edit; });
  assert(fix != at_return.end() && fix->edit->changes[0].second[0].new_text == ";");

  std::vector<LspCodeAction> on_declaration = code_actions(1, 2, 1, 11);
  auto extract = std::find_if(on_declaration.begin(), on_declaration.end(),
                              [](const LspCodeAction &action) { return action.command && action.title == "Extract to function"; });
  assert(extract != on_declaration.end());

  client.SendReqExecuteCommand(*extract->command);
  assert(pump([&] { return !applied.empty(); }));
  assert(applied[0].changes.size() == 1 && !applied[0].changes[0].second.empty());

  fs::remove_all(dir);
}
REGISTER_TEST(test_lsp_code_actions_with_clangd);

// ---- didSave: sent when the server's initialize answer asks for it, with
// the text if it asks for that too.

void test_lsp_did_save()
{
  namespace fs = std::filesystem;
  fs::path dir = fs::temp_directory_path() / "redactor lsp did save";
  fs::create_directories(dir);
  std::string path = (dir / "a.cpp").string();
  std::ofstream(path) << "int a;";

  // The didSave sent after a save, or nullptr; and the text it carried.
  auto saved = [&path](const std::string &initialize_answer, std::string *text) {
    LspClient client({});
    {
      auto initialize = _LspDrainSent(client);
      _LspFree(initialize);
    }
    client.SendSaveFile({.path = path, .file = "int a;"}); // initialize not answered: not yet
    _LspAnswer(client, 1, initialize_answer);
    client.SendSaveFile({.path = path, .file = "int a;"});
    auto sent = _LspDrainSent(client);
    int count = 0;
    bool has_text = false;
    for (cJSON *msg : sent) {
      const char *method = cJSON_GetStringValue(cJSON_GetObjectItem(msg, "method"));
      if (!method || std::string_view(method) != "textDocument/didSave") continue;
      count++;
      cJSON *params = cJSON_GetObjectItem(msg, "params");
      assert(std::string(cJSON_GetStringValue(cJSON_GetObjectItem(cJSON_GetObjectItem(params, "textDocument"), "uri"))) ==
             NormalizePath(path));
      if (const char *t = cJSON_GetStringValue(cJSON_GetObjectItem(params, "text"))) {
        has_text = true;
        if (text) *text = t;
      }
    }
    _LspFree(sent);
    assert(count <= 1);
    return count == 1 ? (has_text ? 2 : 1) : 0;
  };

  std::string text;
  assert(saved("{\"capabilities\":{}}", nullptr) == 0);
  assert(saved("{\"capabilities\":{\"textDocumentSync\":2}}", nullptr) == 0);              // a kind: no saves
  assert(saved("{\"capabilities\":{\"textDocumentSync\":{\"save\":false}}}", nullptr) == 0);
  assert(saved("{\"capabilities\":{\"textDocumentSync\":{\"save\":true}}}", nullptr) == 1); // clangd's
  assert(saved("{\"capabilities\":{\"textDocumentSync\":{\"save\":{}}}}", nullptr) == 1);
  assert(saved("{\"capabilities\":{\"textDocumentSync\":{\"save\":{\"includeText\":true}}}}", &text) == 2);
  assert(text == "int a;");

  // And the client says it sends them.
  LspClient client({});
  auto sent = _LspDrainSent(client);
  cJSON *sync = cJSON_GetObjectItem(cJSON_GetObjectItem(cJSON_GetObjectItem(
    cJSON_GetObjectItem(sent[0], "params"), "capabilities"), "textDocument"), "synchronization");
  assert(cJSON_IsTrue(cJSON_GetObjectItem(sync, "didSave")));
  _LspFree(sent);
  fs::remove_all(dir);
}
REGISTER_TEST(test_lsp_did_save);

// ---- documentHighlight: asked only of servers that answer it; ranges
// come back in the editor's columns, with their kind.

void test_lsp_document_highlight()
{
  namespace fs = std::filesystem;
  fs::path dir = fs::temp_directory_path() / "redactor lsp document highlight";
  fs::create_directories(dir);
  std::string path = (dir / "a.cpp").string();
  const char *text = "\xF0\x9F\x98\x80 foo = foo;"; // 😀 foo = foo;
  std::ofstream(path, std::ios::binary) << text;

  {
    LspClient client({});
    auto sent = _LspDrainSent(client);
    cJSON *capability = cJSON_GetObjectItem(cJSON_GetObjectItem(cJSON_GetObjectItem(
      cJSON_GetObjectItem(sent[0], "params"), "capabilities"), "textDocument"), "documentHighlight");
    assert(cJSON_IsObject(capability));
    _LspFree(sent);
    _LspAnswer(client, 1, "{\"capabilities\":{}}");
    assert(!client.can_highlight);
  }

  LspClient client({});
  {
    auto sent = _LspDrainSent(client);
    _LspFree(sent);
  }
  _LspAnswer(client, 1, "{\"capabilities\":{\"documentHighlightProvider\":true}}");
  assert(client.can_highlight);
  client.SendOpenFile({.path = path, .file = text});

  std::optional<std::vector<LspHighlight>> highlights;
  UZ id = client.SendReqDocumentHighlight({.text_document_uri = path, .cursor_line = 0, .cursor_column = 3}, nullptr,
    [&highlights](std::vector<LspHighlight> got) { highlights = std::move(got); });
  {
    auto sent = _LspDrainSent(client);
    cJSON *request = _LspSentMethod(sent, "textDocument/documentHighlight");
    assert(request);
    assert(_LspCharacter(cJSON_GetObjectItem(cJSON_GetObjectItem(request, "params"), "position")) == 4);
    _LspFree(sent);
  }
  _LspAnswer(client, id, "[{\"range\":{\"start\":{\"line\":0,\"character\":3},\"end\":{\"line\":0,\"character\":6}},\"kind\":3},"
                         "{\"range\":{\"start\":{\"line\":0,\"character\":9},\"end\":{\"line\":0,\"character\":12}},\"kind\":2},"
                         "{\"range\":{\"start\":{\"line\":0,\"character\":9},\"end\":{\"line\":0,\"character\":12}}},"
                         "{\"kind\":1}]");
  assert(highlights && highlights->size() == 3); // the one without a range dropped
  assert((*highlights)[0].start_col == 2 && (*highlights)[0].end_col == 5); // foo, after 😀
  assert((*highlights)[0].kind == LspHighlight::Kind::WRITE);
  assert((*highlights)[1].kind == LspHighlight::Kind::READ && (*highlights)[1].start_col == 8);
  assert((*highlights)[2].kind == LspHighlight::Kind::TEXT); // no kind: text

  highlights.reset();
  UZ none = client.SendReqDocumentHighlight({.text_document_uri = path, .cursor_line = 0, .cursor_column = 0}, nullptr,
    [&highlights](std::vector<LspHighlight> got) { highlights = std::move(got); });
  _LspAnswer(client, none, "null");
  assert(highlights && highlights->empty());

  auto sent = _LspDrainSent(client);
  _LspFree(sent);
  fs::remove_all(dir);
}
REGISTER_TEST(test_lsp_document_highlight);

// ---- semanticTokens: capabilities, legend parsing, and delta decoding

void test_lsp_semantic_tokens()
{
  namespace fs = std::filesystem;
  fs::path dir = fs::temp_directory_path() / "redactor lsp semantic tokens";
  fs::create_directories(dir);
  std::string path = (dir / "test.cpp").string();
  const char *text = "\xF0\x9F\x98\x80 foo = bar;\nint baz = 42;"; // 😀 foo = bar;\nint baz = 42;
  std::ofstream(path, std::ios::binary) << text;

  // 1. Capability advertisement in initialize
  {
    LspClient client({});
    auto sent = _LspDrainSent(client);
    cJSON *capability = cJSON_GetObjectItem(cJSON_GetObjectItem(cJSON_GetObjectItem(
      cJSON_GetObjectItem(sent[0], "params"), "capabilities"), "textDocument"), "semanticTokens");
    assert(cJSON_IsObject(capability));
    cJSON *requests = cJSON_GetObjectItem(capability, "requests");
    assert(requests && cJSON_IsObject(requests));
    cJSON *full = cJSON_GetObjectItem(requests, "full");
    assert(full && cJSON_IsObject(full));
    _LspFree(sent);
  }

  // 2. Server response with semanticTokensProvider and legend
  LspClient client({});
  {
    auto sent = _LspDrainSent(client);
    _LspFree(sent);
  }
  _LspAnswer(client, 1, "{\"capabilities\":{\"semanticTokensProvider\":{"
                        "\"legend\":{"
                          "\"tokenTypes\":[\"keyword\",\"variable\",\"function\",\"number\"],"
                          "\"tokenModifiers\":[\"declaration\",\"readonly\"]"
                        "},\"full\":true}}}");
  assert(client.can_semantic_tokens);
  assert(client.semantic_tokens_legend.token_types.size() == 4);
  assert(client.semantic_tokens_legend.token_types[0] == "keyword");
  assert(client.semantic_tokens_legend.token_types[1] == "variable");
  assert(client.semantic_tokens_legend.token_modifiers.size() == 2);
  assert(client.semantic_tokens_legend.token_modifiers[0] == "declaration");

  client.SendOpenFile({.path = path, .file = text});

  // 3. Request and parse semantic tokens
  std::optional<std::vector<LspSemanticToken>> tokens;
  UZ id = client.SendReqSemanticTokensFull(path, nullptr,
    [&tokens](std::vector<LspSemanticToken> got) { tokens = std::move(got); });

  {
    auto sent = _LspDrainSent(client);
    cJSON *request = _LspSentMethod(sent, "textDocument/semanticTokens/full");
    assert(request);
    _LspFree(sent);
  }

  // Line 0: "😀 foo = bar;"
  // emoji 😀 is at UTF-16 [0, 2), code point column 0.
  // "foo" starts at UTF-16 offset 3 (deltaStart 3), code point column 2, length 3.
  // "bar" starts at UTF-16 offset 9 (deltaStart 6), code point column 8, length 3.
  // Line 1: "int baz = 42;"
  // deltaLine: 1, deltaStart: 0, length: 3 ("int", keyword)
  // deltaLine: 0, deltaStart: 4, length: 3 ("baz", variable, declaration: mod 1)
  // deltaLine: 0, deltaStart: 6, length: 2 ("42", number, readonly: mod 2)
  _LspAnswer(client, id, "{\"data\":["
                         "0, 3, 3, 1, 0,"
                         "0, 6, 3, 1, 0,"
                         "1, 0, 3, 0, 0,"
                         "0, 4, 3, 1, 1,"
                         "0, 6, 2, 3, 2"
                         "]}");

  assert(tokens && tokens->size() == 5);
  // Token 0: "foo"
  assert((*tokens)[0].line == 0);
  assert((*tokens)[0].start_col == 2);
  assert((*tokens)[0].end_col == 5);
  assert((*tokens)[0].token_type == "variable");
  assert((*tokens)[0].token_modifiers.empty());

  // Token 1: "bar"
  assert((*tokens)[1].line == 0);
  assert((*tokens)[1].start_col == 8);
  assert((*tokens)[1].end_col == 11);
  assert((*tokens)[1].token_type == "variable");

  // Token 2: "int"
  assert((*tokens)[2].line == 1);
  assert((*tokens)[2].start_col == 0);
  assert((*tokens)[2].end_col == 3);
  assert((*tokens)[2].token_type == "keyword");

  // Token 3: "baz" with modifier "declaration" (bit 0 = 1)
  assert((*tokens)[3].line == 1);
  assert((*tokens)[3].start_col == 4);
  assert((*tokens)[3].end_col == 7);
  assert((*tokens)[3].token_type == "variable");
  assert((*tokens)[3].token_modifiers.size() == 1 && (*tokens)[3].token_modifiers[0] == "declaration");

  // Token 4: "42" with modifier "readonly" (bit 1 = 2)
  assert((*tokens)[4].line == 1);
  assert((*tokens)[4].start_col == 10);
  assert((*tokens)[4].end_col == 12);
  assert((*tokens)[4].token_type == "number");
  assert((*tokens)[4].token_modifiers.size() == 1 && (*tokens)[4].token_modifiers[0] == "readonly");

  auto sent = _LspDrainSent(client);
  _LspFree(sent);
  fs::remove_all(dir);
}
REGISTER_TEST(test_lsp_semantic_tokens);

// ---- inlayHint: capabilities and parsing

void test_lsp_inlay_hints()
{
  namespace fs = std::filesystem;
  fs::path dir = fs::temp_directory_path() / "redactor lsp inlay hints";
  fs::create_directories(dir);
  std::string path = (dir / "test.cpp").string();
  const char *text = "int x = 42;\nfoo(10);";
  std::ofstream(path, std::ios::binary) << text;

  // 1. Client capability in initialize
  {
    LspClient client({});
    auto sent = _LspDrainSent(client);
    cJSON *capability = cJSON_GetObjectItem(cJSON_GetObjectItem(cJSON_GetObjectItem(
      cJSON_GetObjectItem(sent[0], "params"), "capabilities"), "textDocument"), "inlayHint");
    assert(cJSON_IsObject(capability));
    _LspFree(sent);
  }

  // 2. Server response
  LspClient client({});
  {
    auto sent = _LspDrainSent(client);
    _LspFree(sent);
  }
  _LspAnswer(client, 1, "{\"capabilities\":{\"inlayHintProvider\":true}}");
  assert(client.can_inlay_hints);

  client.SendOpenFile({.path = path, .file = text});

  // 3. Request and parse inlay hints
  std::optional<std::vector<LspInlayHint>> hints;
  UZ id = client.SendReqInlayHint({.text_document_uri = path, .start_line = 0, .start_column = 0, .end_line = 1, .end_column = 0},
    nullptr, [&hints](std::vector<LspInlayHint> got) { hints = std::move(got); });

  {
    auto sent = _LspDrainSent(client);
    cJSON *request = _LspSentMethod(sent, "textDocument/inlayHint");
    assert(request);
    _LspFree(sent);
  }

  _LspAnswer(client, id, "["
                         "{\"position\":{\"line\":0,\"character\":5},\"label\":\": int\",\"kind\":1,\"paddingLeft\":false,\"paddingRight\":true},"
                         "{\"position\":{\"line\":1,\"character\":4},\"label\":[{\"value\":\"arg:\"}],\"kind\":2,\"paddingLeft\":true,\"paddingRight\":false}"
                         "]");

  assert(hints && hints->size() == 2);
  assert((*hints)[0].line == 0 && (*hints)[0].column == 5);
  assert((*hints)[0].label == ": int");
  assert((*hints)[0].kind == LspInlayHint::Kind::TYPE);
  assert(!(*hints)[0].padding_left && (*hints)[0].padding_right);

  assert((*hints)[1].line == 1 && (*hints)[1].column == 4);
  assert((*hints)[1].label == "arg:");
  assert((*hints)[1].kind == LspInlayHint::Kind::PARAMETER);
  assert((*hints)[1].padding_left && !(*hints)[1].padding_right);

  auto sent = _LspDrainSent(client);
  _LspFree(sent);
  fs::remove_all(dir);
}
REGISTER_TEST(test_lsp_inlay_hints);

// ---- OverlaySegments: interval merging and slicing

void test_overlay_segments()
{
  Rgba col_base = 0x111111FF;
  Rgba col_overlay = 0x222222FF;
  Rgba col_third = 0x333333FF;

  // 1. Overlay strictly inside base segment
  {
    std::vector<TextSeg> base = {{{{0, 0}, {0, 20}}, col_base}};
    std::vector<TextSeg> ov   = {{{{0, 5}, {0, 10}}, col_overlay}};
    auto res = OverlaySegments(base, ov);
    assert(res.size() == 3);
    assert(res[0].range.from.column == 0 && res[0].range.to.column == 5 && res[0].color == col_base);
    assert(res[1].range.from.column == 5 && res[1].range.to.column == 10 && res[1].color == col_overlay);
    assert(res[2].range.from.column == 10 && res[2].range.to.column == 20 && res[2].color == col_base);
  }

  // 2. Overlay overlapping boundary of two base segments
  {
    std::vector<TextSeg> base = {{{{0, 0}, {0, 10}}, col_base}, {{{0, 10}, {0, 20}}, col_third}};
    std::vector<TextSeg> ov   = {{{{0, 5}, {0, 15}}, col_overlay}};
    auto res = OverlaySegments(base, ov);
    assert(res.size() == 3);
    assert(res[0].range.from.column == 0 && res[0].range.to.column == 5 && res[0].color == col_base);
    assert(res[1].range.from.column == 5 && res[1].range.to.column == 15 && res[1].color == col_overlay);
    assert(res[2].range.from.column == 15 && res[2].range.to.column == 20 && res[2].color == col_third);
  }

  // 3. Overlay completely covering multiple base segments
  {
    std::vector<TextSeg> base = {{{{0, 0}, {0, 4}}, col_base},
                                 {{{0, 4}, {0, 8}}, col_third},
                                 {{{0, 8}, {0, 12}}, col_base},
                                 {{{0, 12}, {0, 16}}, col_third}};
    std::vector<TextSeg> ov   = {{{{0, 2}, {0, 14}}, col_overlay}};
    auto res = OverlaySegments(base, ov);
    assert(res.size() == 3);
    assert(res[0].range.from.column == 0 && res[0].range.to.column == 2 && res[0].color == col_base);
    assert(res[1].range.from.column == 2 && res[1].range.to.column == 14 && res[1].color == col_overlay);
    assert(res[2].range.from.column == 14 && res[2].range.to.column == 16 && res[2].color == col_third);
  }

  // 4. Adjacent segments with matching colors merge
  {
    std::vector<TextSeg> base = {{{{0, 0}, {0, 5}}, col_base}};
    std::vector<TextSeg> ov   = {{{{0, 5}, {0, 10}}, col_base}};
    auto res = OverlaySegments(base, ov);
    assert(res.size() == 1);
    assert(res[0].range.from.column == 0 && res[0].range.to.column == 10 && res[0].color == col_base);
  }

  // 5. Empty base or empty overlays
  {
    std::vector<TextSeg> base = {{{{0, 0}, {0, 5}}, col_base}};
    std::vector<TextSeg> empty_ov;
    auto res1 = OverlaySegments(base, empty_ov);
    assert(res1.size() == 1 && res1[0].range.to.column == 5);

    auto res2 = OverlaySegments(empty_ov, base);
    assert(res2.size() == 1 && res2[0].range.to.column == 5);
  }
}
REGISTER_TEST(test_overlay_segments);

#if !defined(_WIN32)
// A server's Content-Length is its own to choose, so it's capped: one that
// names 10^11 bytes, a negative or non-numeric length, or a header that never
// ends is stopped and reported as exited, instead of the editor allocating
// what it named (a bad_alloc would end the editor) or waiting forever. A big
// but real message still comes through whole, and so do the ones before a
// bad one.
static void _ExpectServerStopped(const char *script)
{
  JsonRpc rpc(RefCnt<std::vector<std::string>>::Make(std::vector<std::string>{"sh", "-c", script}));
  for (int i = 0; i < 500 && !rpc.HasExited(); i++) std::this_thread::sleep_for(std::chrono::milliseconds(10));
  if (!rpc.HasExited()) fprintf(stderr, "still running: %s\n", script);
  assert(rpc.HasExited());
  assert(rpc.ExitCode() == -1);  // stopped by us, not its own exit (it sleeps)
}

void test_json_rpc_caps_content_length()
{
  _ExpectServerStopped("printf 'Content-Length: 99999999999\\r\\n\\r\\n'; sleep 30");
  _ExpectServerStopped("printf 'Content-Length: 268435457\\r\\n\\r\\n'; sleep 30");
  _ExpectServerStopped("printf 'Content-Length: -1\\r\\n\\r\\n'; sleep 30");
  _ExpectServerStopped("printf 'Content-Length: 12abc\\r\\n\\r\\n'; sleep 30");
  _ExpectServerStopped("printf 'Content-Type: x\\r\\n\\r\\n'; sleep 30");
  _ExpectServerStopped("head -c 70000 /dev/zero | tr '\\0' 'a'; sleep 30");

  // 3 MiB of JSON after a good message, then a bad one: both good ones arrive.
  const char *script =
    "a='{\"jsonrpc\":\"2.0\",\"method\":\"a\",\"params\":{}}';"
    "printf 'Content-Length: %d\\r\\n\\r\\n%s' ${#a} \"$a\";"
    "body=$(head -c 3145728 /dev/zero | tr '\\0' 'x');"
    "msg=\"{\\\"jsonrpc\\\":\\\"2.0\\\",\\\"method\\\":\\\"b\\\",\\\"params\\\":{\\\"s\\\":\\\"$body\\\"}}\";"
    "printf 'Content-Length: %d\\r\\n\\r\\n%s' ${#msg} \"$msg\";"
    "printf 'Content-Length: 99999999999\\r\\n\\r\\n'; sleep 30";
  JsonRpc rpc(RefCnt<std::vector<std::string>>::Make(std::vector<std::string>{"sh", "-c", script}));
  std::vector<std::string> methods;
  size_t big = 0;
  for (int i = 0; i < 1000 && methods.size() < 2; i++) {
    JsonRpcMsg msg;
    while (rpc.Recv(msg)) {
      methods.push_back(msg.method);
      if (msg.method == "b" && msg.params) {
        const char *text = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(msg.params, "s"));
        big = text ? strlen(text) : 0;
      }
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
  assert(methods.size() == 2 && methods[0] == "a" && methods[1] == "b");
  assert(big == 3145728);
  for (int i = 0; i < 500 && !rpc.HasExited(); i++) std::this_thread::sleep_for(std::chrono::milliseconds(10));
  assert(rpc.HasExited());
}
REGISTER_TEST(test_json_rpc_caps_content_length);
#endif
