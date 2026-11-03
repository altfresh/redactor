#include "test_common.hpp"
#include "Services/LspService.hpp"
#include "Redactor/Config.hpp"
#include "TextEngine/Editor.hpp"
#include "Ext/ExtensionRegistry.hpp"
#include "Ext/HighlightScopes.hpp"
#include "Gfx/ResourcePack.hpp"
#include "cJSON.h"
#include <SDL3/SDL_timer.h>
#include <algorithm>
#include <cassert>
#include <iterator>
#include <filesystem>
#include <fstream>
#include <set>
#include <sstream>
#include <string>

namespace fs = std::filesystem;

static const LspLaunch *_Launch(const std::vector<LspLaunch> &launches, std::string_view name)
{
  for (const LspLaunch &launch : launches) {
    if (launch.name == name) return &launch;
  }
  return nullptr;
}

void test_lsp_language_ids_and_roots()
{
  assert(LspLanguageId(".rs") == "rust");
  assert(LspLanguageId(".tsx") == "typescriptreact");
  assert(LspLanguageId(".py") == "python");
  assert(LspLanguageId(".nope").empty());

  std::set<std::string> files = {"/w/.git", "/w/crates/core/Cargo.toml", "/w/Cargo.toml", "/w/py/pyproject.toml"};
  auto exists = [&](const std::string &path) { return files.count(path) > 0; };
  std::vector<std::string> rust = {"Cargo.toml", ".git"};
  // The nearest folder with any marker, whichever marker it is.
  assert(LspFindRoot("/w/crates/core/src/lib.rs", rust, exists) == "/w/crates/core");
  assert(LspFindRoot("/w/src/main.rs", rust, exists) == "/w");
  assert(LspFindRoot("/w/py/pkg/mod.py", {"pyproject.toml", ".git"}, exists) == "/w/py");
  assert(LspFindRoot("/elsewhere/a.rs", rust, exists).empty());
  assert(LspFindRoot("/w/src/main.rs", {}, exists).empty());
}

void test_lsp_launches()
{
  // Installed: clangd, pylsp (not pyright), rust-analyzer.
  std::set<std::string> installed = {"clangd", "pylsp", "rust-analyzer"};
  auto find = [&](std::string_view program) -> std::string {
    return installed.count(std::string(program)) ? "/usr/bin/" + std::string(program) : "";
  };

  std::vector<LspLaunch> launches = LspLaunches({}, find);
  assert(launches.size() == 3);
  const LspLaunch *python = _Launch(launches, "python");
  assert(python && python->args == std::vector<std::string>({"/usr/bin/pylsp"})); // the first alternative installed
  assert(python->label == "pylsp");
  assert(python->lang_ids.at(".py") == "python");
  assert(_Launch(launches, "rust-analyzer")->root_markers[0] == "Cargo.toml");
  assert(!_Launch(launches, "gopls")); // not installed: not offered

  // The config turns one off, changes another, and adds its own, which comes
  // first and so wins .h from clangd.
  std::vector<LspServerConfig> config(3);
  config[0].name = "rust-analyzer";
  config[0].enabled = false;
  config[1].name = "python";
  config[1].command = {"my-pyright", "--stdio"};
  config[2].name = "ccls";
  config[2].command = {"ccls"};
  config[2].extensions = {".h", ".ccls"};
  config[2].language_id = "cpp";
  launches = LspLaunches(config, find);
  assert(!_Launch(launches, "rust-analyzer"));
  assert(_Launch(launches, "python")->args == std::vector<std::string>({"my-pyright", "--stdio"}));
  assert(launches[0].name == "python" || launches[0].name == "ccls");
  const LspLaunch *ccls = _Launch(launches, "ccls");
  assert(ccls && ccls->lang_ids.at(".ccls") == "cpp" && ccls->root_markers == std::vector<std::string>({".git"}));
  LspService service(launches);
  assert(service.GetLaunch("/p/a.h")->name == "ccls");
  assert(service.GetLaunch("/p/a.cpp")->name == "clangd");
  assert(!service.GetLaunch("/p/a.rs"));
  assert(!service.GetLaunch("/p/Makefile"));
}

void test_lsp_config_round_trip()
{
  Config config;
  config.SetTheme("dark");
  config.font_ui = "assets/uifont.ttf";
  config.font_code = "assets/d2coding.ttf";
  config.lsp.resize(2);
  config.lsp[0].name = "clangd";
  config.lsp[0].enabled = false;
  config.lsp[0].format_on_save = false; // set, even though false
  config.editor.format_on_save = true;
  config.lsp[1].name = "my.server";
  config.lsp[1].command = {"C:\\tools\\srv.exe", "--stdio"};
  config.lsp[1].extensions = {".x"};
  config.lsp[1].root_markers = {"x.json"};
  config.lsp[1].language_id = "xlang";

  std::string path = (fs::temp_directory_path() / "test_lsp_config.toml").string();
  assert(config.Save(path));
  auto loaded = Config::Load(path);
  if (auto *error = std::get_if<Config::Error>(&loaded)) fprintf(stderr, "%s\n", error->c_str());
  assert(std::holds_alternative<Config>(loaded));
  assert(std::get<Config>(loaded).editor.format_on_save);
  const std::vector<LspServerConfig> &lsp = std::get<Config>(loaded).lsp;
  assert(lsp.size() == 2);
  for (const LspServerConfig &server : lsp) {
    if (server.name == "clangd") {
      assert(!server.enabled && server.command.empty());
      assert(server.format_on_save == false);
    } else {
      assert(!server.format_on_save.has_value());
      assert(server.name == "my.server" && server.enabled);
      assert(server.command == config.lsp[1].command);
      assert(server.extensions == config.lsp[1].extensions);
      assert(server.root_markers == config.lsp[1].root_markers);
      assert(server.language_id == "xlang");
    }
  }
  fs::remove(path);
}

// A file's server is started for its project folder, which it's told about.
void test_lsp_service_sends_root()
{
  std::string python = LspFindExecutable("python3");
  if (python.empty()) TestSkip("no python3 for the fake language server");
  fs::path dir = fs::temp_directory_path() / "redactor_lsp_root_test";
  fs::remove_all(dir);
  fs::create_directories(dir / "proj" / "src");
  dir = fs::canonical(dir);  // as the server's working directory reads (macOS's /var is a link)
  std::ofstream(dir / "proj" / "Cargo.toml") << "";
  std::ofstream(dir / "proj" / "src" / "main.fake") << "fn main() {}";
  std::ofstream(dir / "lone.fake") << "";
  fs::path log = dir / "initialize.log";
  fs::path script = dir / "fake_server.py";
  std::ofstream(script) <<
    "import sys, json, os\n"
    "log = open(sys.argv[1], 'a')\n"
    "while True:\n"
    "    headers = {}\n"
    "    while True:\n"
    "        line = sys.stdin.buffer.readline()\n"
    "        if not line: sys.exit(0)\n"
    "        line = line.strip()\n"
    "        if not line: break\n"
    "        k, v = line.split(b':', 1)\n"
    "        headers[k.strip().lower()] = v.strip()\n"
    "    msg = json.loads(sys.stdin.buffer.read(int(headers[b'content-length'])))\n"
    "    if msg.get('method') == 'initialize':\n"
    "        p = msg['params']\n"
    "        kinds = p['capabilities']['textDocument']['completion']['completionItemKind']\n"
    "        log.write(json.dumps([p.get('rootUri'), os.getcwd(), type(kinds).__name__]) + '\\n'); log.flush()\n"
    "        body = json.dumps({'jsonrpc': '2.0', 'id': msg['id'], 'result': {'capabilities': {}}}).encode()\n"
    "        sys.stdout.buffer.write(b'Content-Length: %d\\r\\n\\r\\n' % len(body) + body); sys.stdout.buffer.flush()\n";

  std::vector<LspServerConfig> config(2);
  config[0].name = "fake";
  config[0].command = {python, script.string(), log.string()};
  config[0].extensions = {".fake"};
  config[0].root_markers = {"Cargo.toml"};
  config[1].name = "missing";
  config[1].command = {"/no/such/language-server"};
  config[1].extensions = {".missing"};
  {
    LspService service(LspLaunches(config, [](std::string_view) { return std::string(); }));
    LspClient *in_project = service.GetClient((dir / "proj" / "src" / "main.fake").string());
    LspClient *lone = service.GetClient((dir / "lone.fake").string());
    assert(in_project && lone && in_project != lone); // one server per root
    assert(in_project->name == "python3" && in_project->root == (dir / "proj").string()); // the program
    assert(lone->root.empty());
    assert(service.GetClient((dir / "proj" / "src" / "main.fake").string()) == in_project);

    for (int i = 0; i < 500 && (in_project->state != LspState::INIT_DONE || lone->state != LspState::INIT_DONE); i++) {
      service.Update();
      SDL_Delay(10);
    }
    assert(in_project->state == LspState::INIT_DONE && lone->state == LspState::INIT_DONE);

    // A server that can't start shows as stopped rather than starting forever.
    LspClient *missing = service.GetClient((dir / "x.missing").string());
    for (int i = 0; i < 200 && !missing->json_rpc.HasExited(); i++) SDL_Delay(10);
    assert(missing->json_rpc.HasExited());
  }

  std::ifstream in(log);
  std::stringstream lines;
  lines << in.rdbuf();
  std::string text = lines.str();
  std::string root_uri = "file://" + (dir / "proj").string();
  // The project's server got the root as its workspace and working folder;
  // the lone file's got none.
  assert(text.find("[\"" + root_uri + "\", \"" + (dir / "proj").string() + "\", ") != std::string::npos);
  assert(text.find("[null, ") != std::string::npos);
  // Capabilities in the spec's shape: strict servers (rust-analyzer) refuse others.
  assert(text.find("\"list\"") == std::string::npos && text.find("\"dict\"") != std::string::npos);
  fs::remove_all(dir);
}

REGISTER_TEST(test_lsp_language_ids_and_roots);
REGISTER_TEST(test_lsp_launches);
REGISTER_TEST(test_lsp_config_round_trip);
REGISTER_TEST(test_lsp_service_sends_root);

// A server that never answers hover (fake_lsp_server.py --hang): the hover's
// on_result runs once, empty, at its deadline, while the server keeps
// answering everything else. The deadline is on the test's clock, so a slow
// machine only makes the waits for real answers longer.
void test_lsp_hung_request_times_out()
{
  std::string python = LspFindExecutable("python3");
  if (python.empty()) TestSkip("no python3 for the fake language server");
  fs::path dir = fs::temp_directory_path() / "redactor_lsp_hang_test";
  fs::remove_all(dir);
  fs::create_directories(dir);
  dir = fs::canonical(dir);
  std::string file = (dir / "main.fake").string();
  std::ofstream(file) << "alpha beta\n";
  fs::path script = fs::path(__FILE__).parent_path() / "fake_lsp_server.py";

  LspClient client(RefCnt<std::vector<std::string>>::Make(std::vector<std::string>{
                     python, "-I", script.string(), "--hang", "textDocument/hover"}),
                   dir.string());
  U64 now = 1000;
  client.json_rpc.clock = [&now] { return now; };
  auto pump_until = [&](auto done) {
    for (int i = 0; i < 2000 && !done(); i++) {
      client.Update();
      SDL_Delay(5);
    }
    return done();
  };
  assert(pump_until([&] { return client.state == LspState::INIT_DONE; }));

  client.SendOpenFile({.path = file, .file = "alpha beta\n"});
  int hovers = 0, completions = 0;
  bool hover_value = true;
  int owner = 0;
  client.SendReqHover({.text_document_uri = file, .cursor_line = 0, .cursor_column = 1}, &owner,
                      [&](std::optional<LspHoverInfo> info) { hovers++; hover_value = info.has_value(); });
  client.SendReqComplete({.text_document_uri = file, .cursor_line = 0, .cursor_column = 1}, &owner,
                         [&](std::vector<LspCompletion> items) { completions++; assert(!items.empty()); });
  assert(pump_until([&] { return completions == 1; })); // answered after the hover was asked
  assert(hovers == 0);

  now += LspRequestTimeoutMs("textDocument/hover");
  client.Update();
  assert(hovers == 1 && !hover_value);
  assert(client.requests.empty() && client.json_rpc.ids.empty());
  for (int i = 0; i < 20; i++) {
    client.Update();
    SDL_Delay(5);
  }
  assert(hovers == 1);
  fs::remove_all(dir);
}
REGISTER_TEST(test_lsp_hung_request_times_out);

// A server that crashes (fake_lsp_server.py --exit-on): what it was asked
// fails at once instead of waiting for an answer that can't come, the user
// is told once, and after a pause the server is started again in the same
// LspClient, with the documents that were open on it opened again.
void test_lsp_exited_server_restarts()
{
  std::string python = LspFindExecutable("python3");
  if (python.empty()) TestSkip("no python3 for the fake language server");
  fs::path dir = fs::temp_directory_path() / "redactor_lsp_exit_test";
  fs::remove_all(dir);
  fs::create_directories(dir);
  dir = fs::canonical(dir);
  std::string file = (dir / "main.fake").string();
  std::string text = "fn alpha()\nfn beta()\n";
  std::ofstream(file) << text;
  fs::path script = fs::path(__FILE__).parent_path() / "fake_lsp_server.py";

  std::vector<LspServerConfig> config(1);
  config[0].name = "fake";
  config[0].command = {python, "-I", script.string(), "--exit-on", "textDocument/hover"};
  config[0].extensions = {".fake"};
  LspService service(LspLaunches(config, [](std::string_view) { return std::string(); }));
  U64 now = 1000;
  service.clock = [&now] { return now; };
  std::vector<std::pair<std::string, bool>> notices;
  service.on_notice = [&](const std::string &notice, bool failed) { notices.push_back({notice, failed}); };
  auto pump_until = [&](auto done) {
    for (int i = 0; i < 2000 && !done(); i++) {
      service.Update();
      SDL_Delay(5);
    }
    return done();
  };

  LspClient *client = service.GetClient(file);
  assert(client);
  assert(pump_until([&] { return client->state == LspState::INIT_DONE; }));
  client->SendOpenFile({.path = file, .file = text});

  // The hover makes it exit; the symbols asked for after it never get an answer.
  int owner = 0;
  int hovers = 0, symbol_answers = 0;
  bool hover_value = true;
  std::vector<LspSymbol> symbols = {LspSymbol{}};
  client->SendReqHover({.text_document_uri = file, .cursor_line = 0, .cursor_column = 4}, &owner,
                       [&](std::optional<LspHoverInfo> info) { hovers++; hover_value = info.has_value(); });
  client->SendReqDocumentSymbol({.text_document_uri = file}, &owner,
                                [&](std::vector<LspSymbol> got) { symbol_answers++; symbols = std::move(got); });
  assert(pump_until([&] { return client->state == LspState::EXITED; }));
  assert(hovers == 1 && !hover_value);
  assert(symbol_answers == 1 && symbols.empty());
  assert(client->requests.empty());
  assert(client->status.find("exited (code 3)") != std::string::npos);
  assert(notices.size() == 1 && !notices[0].second);
  assert(notices[0].first.find("exited (code 3); restarting it") != std::string::npos);

  // Before the pause is over it's still the exited one: asking fails at once.
  assert(service.GetClient(file) == client && client->state == LspState::EXITED);
  client->SendReqDocumentSymbol({.text_document_uri = file}, &owner,
                                [&](std::vector<LspSymbol> got) { symbol_answers++; symbols = std::move(got); });
  service.Update();
  assert(symbol_answers == 2 && symbols.empty());
  for (int i = 0; i < 20; i++) {
    service.Update();
    SDL_Delay(5);
  }
  assert(notices.size() == 1); // told once, not every frame
  assert(hovers == 1 && symbol_answers == 2); // each failed once

  // Past the pause, a new server in the same place, which has the document.
  now += LspService::RESTART_DELAY_MS;
  service.Update();
  assert(service.GetClient(file) == client && client->state != LspState::EXITED);
  assert(pump_until([&] { return client->state == LspState::INIT_DONE; }));
  assert(client->Version(file) == 1);
  client->SendReqDocumentSymbol({.text_document_uri = file}, &owner,
                                [&](std::vector<LspSymbol> got) { symbol_answers++; symbols = std::move(got); });
  assert(pump_until([&] { return symbol_answers == 3; }));
  assert(symbols.size() == 2 && symbols[0].name == "alpha" && symbols[1].name == "beta");
  assert(notices.size() == 1);
  fs::remove_all(dir);
}
REGISTER_TEST(test_lsp_exited_server_restarts);

// A server that exits as soon as it starts, and one that can't be started at
// all: each is restarted RESTART_MAX times, then left stopped, and its files
// get no server rather than one restarting forever.
void test_lsp_restart_cap()
{
  std::string python = LspFindExecutable("python3");
  if (python.empty()) TestSkip("no python3 for the fake language server");
  fs::path dir = fs::temp_directory_path() / "redactor_lsp_restart_cap_test";
  fs::remove_all(dir);
  fs::create_directories(dir);
  dir = fs::canonical(dir);
  std::string crashing = (dir / "main.fake").string();
  std::string missing = (dir / "main.missing").string();
  fs::path script = fs::path(__FILE__).parent_path() / "fake_lsp_server.py";

  std::vector<LspServerConfig> config(2);
  config[0].name = "fake";
  config[0].command = {python, "-I", script.string(), "--exit-on", "initialize"};
  config[0].extensions = {".fake"};
  config[1].name = "missing";
  config[1].command = {"/no/such/language-server"};
  config[1].extensions = {".missing"};
  LspService service(LspLaunches(config, [](std::string_view) { return std::string(); }));
  U64 now = 1000;
  service.clock = [&now] { return now; };
  std::vector<std::pair<std::string, bool>> notices;
  service.on_notice = [&](const std::string &notice, bool failed) { notices.push_back({notice, failed}); };
  auto count = [&](std::string_view what, bool failed) {
    return std::count_if(notices.begin(), notices.end(), [&](const auto &notice) {
      return notice.second == failed && notice.first.find(what) != std::string::npos;
    });
  };

  LspClient *crashing_client = service.GetClient(crashing);
  LspClient *missing_client = service.GetClient(missing);
  assert(crashing_client && missing_client);
  // Each is asked for every frame, as an open editor would. The clock runs
  // faster than the real one, so the pauses pass, but all well within
  // RESTART_WINDOW_MS.
  for (int i = 0; i < 4000; i++) {
    bool any = service.GetClient(crashing) != nullptr;
    any = service.GetClient(missing) != nullptr || any;
    if (!any) break;
    service.Update();
    now += 50;
    SDL_Delay(2);
  }
  assert(!service.GetClient(crashing) && !service.GetClient(missing));
  assert(now - 1000 < LspService::RESTART_WINDOW_MS);
  assert(count("python3 exited (code 3); restarting it", false) == (long)LspService::RESTART_MAX);
  assert(count("python3 exited (code 3), after", true) == 1);
  // "couldn't be started", or exited 127 where spawning doesn't report it.
  assert(count("language-server ", false) == (long)LspService::RESTART_MAX);
  assert(count("language-server ", true) == 1);
  assert(crashing_client->state == LspState::EXITED && missing_client->state == LspState::EXITED);

  // And it stays that way, without another word.
  size_t told = notices.size();
  for (int i = 0; i < 50; i++) {
    service.Update();
    assert(!service.GetClient(crashing) && !service.GetClient(missing));
    now += 1000;
    SDL_Delay(2);
  }
  assert(notices.size() == told);
  fs::remove_all(dir);
}
REGISTER_TEST(test_lsp_restart_cap);

// ---- Format on save (#141)

// Which files format on save: the server's own setting, else the default.
void test_lsp_format_on_save_setting()
{
  std::vector<LspServerConfig> config(2);
  config[0].name = "fmt";
  config[0].command = {"fmt-server"};
  config[0].extensions = {".fmt"};
  config[0].format_on_save = false;
  config[1].name = "plain";
  config[1].command = {"plain-server"};
  config[1].extensions = {".plain"};
  auto launches = LspLaunches(config, [](std::string_view) { return std::string(); });
  assert(_Launch(launches, "fmt")->format_on_save == false);
  assert(!_Launch(launches, "plain")->format_on_save.has_value());

  LspService service(launches);
  assert(!service.FormatOnSave("a.plain")); // the default: off
  service.format_on_save = true;
  assert(service.FormatOnSave("a.plain"));
  assert(!service.FormatOnSave("a.fmt"));   // its server says no
  assert(!service.FormatOnSave("a.txt"));   // no server
}
REGISTER_TEST(test_lsp_format_on_save_setting);

static std::vector<std::string> _SentMethods(LspClient &client)
{
  std::vector<std::string> methods;
  MsgQue::Packet packet;
  while (client.json_rpc.shared->msg_in.Peek(packet)) {
    std::string framed(packet.begin(), packet.end());
    cJSON *json = cJSON_Parse(framed.c_str() + framed.find("\r\n\r\n") + 4);
    const char *method = cJSON_GetStringValue(cJSON_GetObjectItem(json, "method"));
    methods.push_back(method ? method : "(reply)");
    cJSON_Delete(json);
  }
  return methods;
}

static bool _Has(const std::vector<std::string> &items, std::string_view item)
{
  return std::find(items.begin(), items.end(), item) != items.end();
}

static void _Reply(LspClient &client, UZ id, const std::string &result)
{
  std::string json = "{\"jsonrpc\":\"2.0\",\"id\":" + std::to_string(id) + ",\"result\":" + result + "}";
  client.json_rpc.shared->msg_out.Send({(U8 *)json.data(), json.size()});
}

static std::string _ReadFile(const fs::path &path)
{
  std::ifstream in(path, std::ios::binary);
  return std::string(std::istreambuf_iterator<char>(in), {});
}

// Saving formats first when it's on, as one undo step; a server too slow to
// answer gets the file saved as it is, and its late answer is dropped.
void test_lsp_format_on_save()
{
  fs::path dir = fs::temp_directory_path() / "redactor format on save";
  fs::remove_all(dir);
  fs::create_directories(dir);
  fs::path file = dir / "a.fmt";
  std::ofstream(file, std::ios::binary) << "int  x;\n";

  // No command line: no process, the test plays the server.
  LspLaunch launch;
  launch.name = "fmt";
  launch.lang_ids = {{".fmt", "fmt"}};
  LspService service({launch});
  HighlightScopes hl;
  ResourcePack res;
  ExtensionRegistry registry;
  {
    Editor ed(service, hl, res, registry, file.string());
    LspClient *client = service.GetClient(file.string());
    assert(client);
    _Reply(*client, 1, "{}"); // initialize
    client->Update();
    assert(client->state == LspState::INIT_DONE);
    _SentMethods(*client);

    const std::string formatted = "[{\"range\":{\"start\":{\"line\":0,\"character\":0},"
                                  "\"end\":{\"line\":0,\"character\":7}},\"newText\":\"int x;\"}]";

    // 1. Off (the default): a plain save, nothing asked.
    assert(ed.SaveFormatted());
    assert(!_Has(_SentMethods(*client), "textDocument/formatting"));
    assert(_ReadFile(file) == "int  x;\n");

    // 2. On: formatted, then written; one undo takes the formatting back.
    service.format_on_save = true;
    _Reply(*client, client->json_rpc.NextId(), formatted); // answered as soon as it's asked
    assert(ed.SaveFormatted());
    assert(_Has(_SentMethods(*client), "textDocument/formatting"));
    assert(_ReadFile(file) == "int x;\n");
    ed.Undo();
    assert(ed.buffer.GetRange(ed.buffer.GetWholeRange()) == "int  x;\n");

    // 3. No answer in time: not formatted, and the request is cancelled, so
    // an answer arriving after the save doesn't change the text.
    UZ late_id = client->json_rpc.NextId();
    assert(!ed.FormatNow(30));
    assert(_Has(_SentMethods(*client), "$/cancelRequest"));
    _Reply(*client, late_id, formatted);
    client->Update();
    assert(ed.buffer.GetRange(ed.buffer.GetWholeRange()) == "int  x;\n");
  }
  fs::remove_all(dir);
}
REGISTER_TEST(test_lsp_format_on_save);

// The options of the last textDocument/formatting request sent: {tabSize,
// insertSpaces}, or {-1, false} if none was.
static auto _SentFormattingOptions(LspClient &client) -> std::pair<int, bool>
{
  std::pair<int, bool> options = {-1, false};
  MsgQue::Packet packet;
  while (client.json_rpc.shared->msg_in.Peek(packet)) {
    std::string framed(packet.begin(), packet.end());
    cJSON *json = cJSON_Parse(framed.c_str() + framed.find("\r\n\r\n") + 4);
    const char *method = cJSON_GetStringValue(cJSON_GetObjectItem(json, "method"));
    if (method && std::string_view(method) == "textDocument/formatting") {
      cJSON *opts = cJSON_GetObjectItem(cJSON_GetObjectItem(json, "params"), "options");
      options = {(int)cJSON_GetNumberValue(cJSON_GetObjectItem(opts, "tabSize")),
                 (bool)cJSON_IsTrue(cJSON_GetObjectItem(opts, "insertSpaces"))};
    }
    cJSON_Delete(json);
  }
  return options;
}

// Formatting a tab-indented file asks for tabs as wide as the editor draws
// them (#243); a space-indented one keeps its own indent size.
void test_lsp_formatting_tab_size()
{
  fs::path dir = fs::temp_directory_path() / "redactor formatting tab size";
  fs::remove_all(dir);
  fs::create_directories(dir);
  fs::path tabs = dir / "tabs.fmt";
  fs::path spaces = dir / "spaces.fmt";
  std::ofstream(tabs, std::ios::binary) << "f {\n\tx;\n\ty;\n}\n";
  std::ofstream(spaces, std::ios::binary) << "f {\n  x;\n  y;\n}\n";

  LspLaunch launch;
  launch.name = "fmt";
  launch.lang_ids = {{".fmt", "fmt"}};
  LspService service({launch});
  HighlightScopes hl;
  ResourcePack res;
  res.tab_width = 8;
  ExtensionRegistry registry;
  {
    Editor tab_ed(service, hl, res, registry, tabs.string());
    Editor space_ed(service, hl, res, registry, spaces.string());
    LspClient *client = service.GetClient(tabs.string());
    assert(client && client == service.GetClient(spaces.string()));
    _Reply(*client, 1, "{}"); // initialize
    client->Update();
    assert(client->state == LspState::INIT_DONE);
    _SentMethods(*client);

    tab_ed.RequestFormatting();
    assert((_SentFormattingOptions(*client) == std::pair<int, bool>{8, false}));
    space_ed.RequestFormatting();
    assert((_SentFormattingOptions(*client) == std::pair<int, bool>{2, true}));
  }
  fs::remove_all(dir);
}
REGISTER_TEST(test_lsp_formatting_tab_size);

// A position's byte offset in `text`, its character counted in UTF-16 the
// way a server counts it (decoded here, not with LspClient's own code).
static size_t _ServerOffset(const std::string &text, cJSON *position)
{
  int line = cJSON_GetObjectItem(position, "line")->valueint;
  int character = cJSON_GetObjectItem(position, "character")->valueint;
  size_t at = 0;
  for (; line > 0; line--) at = text.find('\n', at) + 1;
  while (character > 0 && at < text.size() && text[at] != '\n') {
    unsigned char lead = (unsigned char)text[at];
    int bytes = lead < 0x80 ? 1 : lead < 0xE0 ? 2 : lead < 0xF0 ? 3 : 4;
    character -= bytes == 4 ? 2 : 1;
    at += bytes;
  }
  return at;
}

// The document as a server has it after what the client sent since.
static void _ServerApply(LspClient &client, std::string &text)
{
  MsgQue::Packet packet;
  while (client.json_rpc.shared->msg_in.Peek(packet)) {
    std::string framed(packet.begin(), packet.end());
    cJSON *json = cJSON_Parse(framed.c_str() + framed.find("\r\n\r\n") + 4);
    const char *method = cJSON_GetStringValue(cJSON_GetObjectItem(json, "method"));
    cJSON *params = cJSON_GetObjectItem(json, "params");
    if (method && std::string_view(method) == "textDocument/didOpen") {
      text = cJSON_GetStringValue(cJSON_GetObjectItem(cJSON_GetObjectItem(params, "textDocument"), "text"));
    } else if (method && std::string_view(method) == "textDocument/didChange") {
      cJSON *changes = cJSON_GetObjectItem(params, "contentChanges");
      for (cJSON *change = changes->child; change; change = change->next) {
        const char *new_text = cJSON_GetStringValue(cJSON_GetObjectItem(change, "text"));
        cJSON *range = cJSON_GetObjectItem(change, "range");
        if (!range) {
          text = new_text;
          continue;
        }
        size_t from = _ServerOffset(text, cJSON_GetObjectItem(range, "start"));
        size_t to = _ServerOffset(text, cJSON_GetObjectItem(range, "end"));
        assert(from <= to);
        text.replace(from, to - from, new_text);
      }
    }
    cJSON_Delete(json);
  }
}

// What the editor tells the server keeps the server's copy the same as the
// buffer, typing and deleting after characters UTF-16 counts differently.
void test_lsp_server_copy_follows_edits()
{
  fs::path dir = fs::temp_directory_path() / "redactor lsp server copy";
  fs::remove_all(dir);
  fs::create_directories(dir);
  fs::path file = dir / "a.u16";
  std::ofstream(file, std::ios::binary) << "\xC3\xA9\xF0\x9F\x98\x80 = 1;\n"; // é😀 = 1;

  LspLaunch launch;
  launch.name = "u16";
  launch.lang_ids = {{".u16", "u16"}};
  LspService service({launch});
  HighlightScopes hl;
  ResourcePack res;
  ExtensionRegistry registry;
  {
    Editor ed(service, hl, res, registry, file.string());
    LspClient *client = service.GetClient(file.string());
    assert(client);
    _Reply(*client, 1, "{}"); // initialize
    client->Update();
    std::string server;
    _ServerApply(*client, server);
    auto same = [&] {
      _ServerApply(*client, server);
      return server == ed.buffer.GetRange(ed.buffer.GetWholeRange());
    };
    assert(same());

    ed.cursor_a = ed.cursor_b = {0, 2}; // after the emoji
    ed.Insert("x");
    assert(same());
    ed.Remove(); // backspace: the x
    assert(same());
    ed.Insert("\tq"); // the tab goes in as spaces
    assert(same());
    ed.cursor_a = {0, 0};
    ed.cursor_b = {0, 3};
    ed.Remove(); // a selection: é😀 and a space
    assert(same());
    ed.Undo();
    assert(same());
  }
  fs::remove_all(dir);
}
REGISTER_TEST(test_lsp_server_copy_follows_edits);

// Saving tells the server, after the edits it's saving.
void test_lsp_save_notifies_server()
{
  fs::path dir = fs::temp_directory_path() / "redactor lsp save notifies";
  fs::remove_all(dir);
  fs::create_directories(dir);
  fs::path file = dir / "a.sv";
  std::ofstream(file, std::ios::binary) << "int x;\n";

  LspLaunch launch;
  launch.name = "sv";
  launch.lang_ids = {{".sv", "sv"}};
  LspService service({launch});
  HighlightScopes hl;
  ResourcePack res;
  ExtensionRegistry registry;
  {
    Editor ed(service, hl, res, registry, file.string());
    LspClient *client = service.GetClient(file.string());
    assert(client);
    _Reply(*client, 1, "{\"capabilities\":{\"textDocumentSync\":{\"change\":2,\"save\":{\"includeText\":true}}}}");
    client->Update();
    _SentMethods(*client);

    ed.cursor_a = ed.cursor_b = {0, 6};
    ed.Insert("y");
    assert(ed.Save());
    std::vector<std::string> methods = _SentMethods(*client);
    auto change = std::find(methods.begin(), methods.end(), "textDocument/didChange");
    auto save = std::find(methods.begin(), methods.end(), "textDocument/didSave");
    assert(change != methods.end() && save != methods.end() && change < save);
    assert(std::count(methods.begin(), methods.end(), "textDocument/didSave") == 1);
  }
  fs::remove_all(dir);
}
REGISTER_TEST(test_lsp_save_notifies_server);

// The uses of the symbol under the cursor: asked for once the cursor has
// rested, kept while it moves within one of them, gone when it leaves or
// the text changes.
void test_lsp_symbol_highlights_follow_cursor()
{
  fs::path dir = fs::temp_directory_path() / "redactor lsp symbol highlights";
  fs::remove_all(dir);
  fs::create_directories(dir);
  fs::path file = dir / "a.hl";
  std::ofstream(file, std::ios::binary) << "int foo = 1;\nint bar = foo + foo;\n";

  LspLaunch launch;
  launch.name = "hl";
  launch.lang_ids = {{".hl", "hl"}};
  LspService service({launch});
  HighlightScopes hl;
  ResourcePack res;
  ExtensionRegistry registry;
  {
    Editor ed(service, hl, res, registry, file.string());
    LspClient *client = service.GetClient(file.string());
    assert(client);
    _Reply(*client, 1, "{\"capabilities\":{\"documentHighlightProvider\":true}}");
    client->Update();
    _SentMethods(*client);
    auto asked = [&] { return _Has(_SentMethods(*client), "textDocument/documentHighlight"); };

    // 1. Not until the cursor has rested.
    ed.cursor_a = ed.cursor_b = {1, 11}; // in the first foo on line 1
    ed.UpdateSymbolHighlights(10000);
    ed.UpdateSymbolHighlights(10000 + Editor::highlight_delay_ms - 1);
    assert(!asked());
    UZ id = client->json_rpc.NextId();
    ed.UpdateSymbolHighlights(10000 + Editor::highlight_delay_ms);
    assert(asked());
    ed.UpdateSymbolHighlights(10000 + 2 * Editor::highlight_delay_ms);
    assert(!asked()); // once per resting place
    _Reply(*client, id, "[{\"range\":{\"start\":{\"line\":0,\"character\":4},\"end\":{\"line\":0,\"character\":7}},\"kind\":3},"
                        "{\"range\":{\"start\":{\"line\":1,\"character\":10},\"end\":{\"line\":1,\"character\":13}},\"kind\":2},"
                        "{\"range\":{\"start\":{\"line\":1,\"character\":16},\"end\":{\"line\":1,\"character\":19}},\"kind\":2}]");
    client->Update();
    assert(ed.lsp_highlights.size() == 3);

    // 2. Moving within one: kept (and asked again there once it rests).
    ed.cursor_a = ed.cursor_b = {1, 17};
    ed.UpdateSymbolHighlights(20000);
    assert(ed.lsp_highlights.size() == 3);
    ed.UpdateSymbolHighlights(20000 + Editor::highlight_delay_ms);
    assert(asked());

    // 3. Leaving them: gone at once.
    ed.cursor_a = ed.cursor_b = {1, 2};
    ed.UpdateSymbolHighlights(30000);
    assert(ed.lsp_highlights.empty());

    // 4. An answer about text that has changed since isn't shown, and an
    // edit clears what is.
    ed.cursor_a = ed.cursor_b = {1, 11};
    UZ stale = client->json_rpc.NextId();
    ed.UpdateSymbolHighlights(40000);
    ed.UpdateSymbolHighlights(40000 + Editor::highlight_delay_ms);
    ed.cursor_a = ed.cursor_b = {1, 0};
    ed.Insert(" ");
    _Reply(*client, stale, "[{\"range\":{\"start\":{\"line\":1,\"character\":10},\"end\":{\"line\":1,\"character\":13}}}]");
    client->Update();
    assert(ed.lsp_highlights.empty());

    // 5. A selection: none.
    ed.lsp_highlights = {LspHighlight{}};
    ed.cursor_a = {1, 0};
    ed.cursor_b = {1, 3};
    ed.UpdateSymbolHighlights(50000);
    assert(ed.lsp_highlights.empty());
  }
  fs::remove_all(dir);
}
REGISTER_TEST(test_lsp_symbol_highlights_follow_cursor);
