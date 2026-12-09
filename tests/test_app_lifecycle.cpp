// The app as a whole (test_app.hpp): its command-line modes, the hooks plugins
// reach it through, the editor requests it carries out, files changed on disk,
// suspend and resume, and sessions. Driven through the same main loop the app runs.
#include "test_app.hpp"
#include "Basics/Paths.hpp"
#include "Ext/Notify.hpp"
#include "Ext/UmkaHostApi.hpp"
#include "Redactor/AgentView.hpp"
#include "Redactor/CrashRecovery.hpp"
#include "Redactor/RedactorServer.hpp"
#include "Services/GitService.hpp"
#include "Services/RemoteClient.hpp"
#include "UI/DeclarativeUi.hpp"

#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <fstream>
#include <optional>
#include <thread>

namespace {

namespace fs = std::filesystem;

// Opens `file` (in the workspace) in the first window, then waits for it.
Editor *_OpenFile(TestApp &t, const std::string &file)
{
  OpenFile(t.Window(), (t.workspace / file).string());
  t.Frames(2);
  Editor *editor = t.ActiveEditor();
  assert(editor && editor->file_target.is_file);
  assert(fs::path(editor->file_target.filename) == t.workspace / file);
  return editor;
}

// Writes `text` to a file in the workspace, as another program would.
void _WriteOutside(TestApp &t, const std::string &file, const std::string &text)
{
  std::ofstream(t.workspace / file, std::ios::binary) << text;
}

// Counts the editors the window's tabs show.
size_t _Tabs(TestApp &t)
{
  size_t tabs = 0;
  for (auto *leaf : t.Window().dock.GetAllLeaves()) tabs += leaf->tabs.size();
  return tabs;
}

} // namespace

// --embed: no minimap, and a smaller code font so a short file fits. The
// default window has both.
void test_app_args_embed_mode()
{
  {
    TestApp t({{"a.txt", "x\n"}}, "", {"--embed"});
    assert(t.app->embed);
    assert(!t.Window().minimap.show);
    assert(t.Window().font_scale == 0.75f);
  }
  {
    TestApp t({{"a.txt", "x\n"}});
    assert(!t.app->embed);
    assert(t.Window().minimap.show);
    assert(t.Window().font_scale == 1.0f);
  }
}
REGISTER_TEST(test_app_args_embed_mode);

// --smoke-test runs 30 frames unless given a count.
void test_app_args_smoke_test_count()
{
  {
    TestApp t({}, "", {"--smoke-test"});
    assert(t.app->smoke_test_frames_remaining == 30);
  }
  {
    TestApp t({}, "", {"--smoke-test=7"});
    assert(t.app->smoke_test_frames_remaining == 7);
  }
}
REGISTER_TEST(test_app_args_smoke_test_count);

// --screenshot-and-exit saves the first frame as a BMP, then the app quits on its own.
void test_app_args_screenshot_and_exit()
{
  fs::path shot = TestTempDir("lifecycle_shot") / "frame.bmp";
  TestApp t({}, "", {"--screenshot-and-exit=" + shot.string()});
  t.Frames(300);
  assert(t.app->windows.empty());
  std::string bmp = TestApp::ReadFile(shot);
  assert(bmp.size() > 54);
  assert(bmp.substr(0, 2) == "BM");
}
REGISTER_TEST(test_app_args_screenshot_and_exit);

// --terminal: the window is the terminal alone, its shells start in the folder
// given on the command line.
void test_app_args_terminal_mode()
{
  TestApp t({}, "", {"--terminal"});
  assert(t.app->terminal_only);
  assert(t.app->terminal_dir == t.workspace.string());
  assert(t.app->windows.size() == 1);
  RedactorWindow &w = t.Window();
  assert(w.layout.show_term);
  assert(w.GetActiveTerminal()->is_focused);
  assert(std::string(SDL_GetWindowTitle(w.sdl_window)) == "Redactor Terminal");
}
REGISTER_TEST(test_app_args_terminal_mode);

// --agent: the window is the agent panel alone, its agents run in the folder
// given on the command line.
void test_app_args_agent_mode()
{
  TestApp t({}, "", {"--agent"});
  assert(t.app->agent_only);
  assert(t.app->agent_dir == t.workspace.string());
  assert(t.app->windows.size() == 1);
  RedactorWindow &w = t.Window();
  assert(std::string(SDL_GetWindowTitle(w.sdl_window)) == "Redactor Agent");
  assert(!w.agent_views.empty());
  assert(w.ActiveAgentView().prompt_input.focused);
}
REGISTER_TEST(test_app_args_agent_mode);

// With --agent the panel is the window: replies and the prompt use its
// width, not the (unseen) sidebar's.
void test_app_agent_mode_uses_window_width()
{
  if (std::system("python3 --version > /dev/null 2>&1") != 0) TestSkip("no python3 for the fake agent");
  TestApp t({}, "", {"--agent"});
  fs::path script = fs::path(__FILE__).parent_path() / "fake_acp_agent.py";
  t.app->config.agent_cmd = {"python3", "-I", script.string()};
  RedactorWindow &w = t.Window();
  SDL_SetWindowSize(w.sdl_window, 1200, 800);
  w.layout.sidebar_width = 260;
  StartAgent(w, "Custom");
  AgentView &view = w.ActiveAgentView();
  assert(t.FramesUntil([&] { return view.client && view.client->state == AcpState::READY; }, 3000));
  view.prompt_input.focused = true;
  t.Type("markdown please");
  t.Key(SDLK_RETURN);
  t.Frames(2);
  assert(t.FramesUntil([&] { return view.client->state == AcpState::READY && !view.client->IsBusy(); }, 3000));
  t.Frames(3);
  auto [out_w, out_h] = w.GetOutputSize();
  F32 window_w = (F32)out_w / w.scale;
  assert(window_w > 600);
  assert(!view.markdown.cache.empty());
  for (const auto &[key, cache] : view.markdown.cache) assert(cache.width > window_w - 100);
}
REGISTER_TEST(test_app_agent_mode_uses_window_width);

// The ws://host:port/?token=... form that --connect takes: the app connects to
// the server, and the server's folder is read over that connection.
void test_app_connect_to_server_url()
{
  fs::path served = TestTempDir("lifecycle_served");
  std::ofstream(served / "remote.txt") << "served\n";
  RedactorServer server;
  assert(server.Start(fs::weakly_canonical(served).string(), 0));
  std::string url = "ws://127.0.0.1:" + std::to_string(server.port) + "/?token=" + server.token;

  // No frames run while connected: the app's own files would then be read
  // through the remote folder.
  TestApp t;
  assert(t.app->ConnectRemote(url));
  assert(t.app->remote_client);
  for (int i = 0; i < 500 && !t.app->remote_client->IsConnected(); i++) SDL_Delay(10);
  assert(t.app->remote_client->IsConnected());
  assert(t.app->remote_vfs);
  assert(t.app->remote_client->FsReadFileString("remote.txt") == std::optional<std::string>("served\n"));
}
REGISTER_TEST(test_app_connect_to_server_url);

// --connect to a server whose folder is not the local project: the project is
// local, so frames run while connected must still read it (#433).
void test_app_connect_frames_read_local_project()
{
  fs::path served = TestTempDir("lifecycle_connect_frames_served");
  std::ofstream(served / "remote.txt") << "served\n";
  RedactorServer server;
  assert(server.Start(fs::weakly_canonical(served).string(), 0));
  std::string url = "ws://127.0.0.1:" + std::to_string(server.port) + "/?token=" + server.token;

  TestApp t({{"local.txt", "local\n"}}, "local.txt");
  std::string project = GetProjectRoot(t.Window());
  assert(t.app->ConnectRemote(url));
  t.Frames(30);
  assert(GetProjectRoot(t.Window()) == project);
  assert(TestApp::Text(*t.ActiveEditor()) == "local\n");
  // The served folder is still read by relative path.
  assert(t.app->remote_vfs->ReadRawFileString("remote.txt") == std::optional<std::string>("served\n"));
}
REGISTER_TEST(test_app_connect_frames_read_local_project);

// A job-pool task still inside a remote call when the app closes: the app
// waits for it before freeing the client (it used to free the client, the
// remote FS backend and the rest, and join the pool's workers only after).
void test_app_close_waits_for_job_in_remote_call()
{
  struct Shared
  {
    std::atomic<bool> entered{false}, release{false}, job_done{false};
    std::atomic<bool> client_gone{false}, gone_before_job_done{false};
  };
  // Goes with the client: its on_state_change holds the last one.
  struct Probe
  {
    Shared *shared;
    explicit Probe(Shared *s) : shared(s) {}
    Probe(const Probe &) = delete;
    ~Probe()
    {
      this->shared->gone_before_job_done = !this->shared->job_done.load();
      this->shared->client_gone = true;
    }
  };
  Shared shared;
  Shared *sh = &shared;

  TestApp t;
  RedactorApp &app = *t.app;
  app.remote_client = Box<RemoteClient>::Make();
  app.remote_client->SetDirectDispatcher([sh](const std::string &raw, const std::string &) -> std::string {
    Shared *s = sh; // (without the fix, this lambda is freed while it runs)
    if (raw.find("\"test.block\"") == std::string::npos) return "";
    s->entered = true;
    for (int i = 0; i < 500 && !s->release; i++) std::this_thread::sleep_for(std::chrono::milliseconds(5));
    return "{\"jsonrpc\":\"2.0\",\"id\":1,\"result\":{}}";
  });
  RefCnt<Probe> probe = RefCnt<Probe>::Make(sh);
  app.remote_client->on_state_change = [probe](RemoteConnectionState) {};
  probe = RefCnt<Probe>();
  GitService::SetRemoteClient(app.remote_client.get());

  app.job_pool.Enqueue([sh] {
    RemoteClient *client = GitService::GetRemoteClient();
    assert(client);
    client->Call("test.block");
    // Still using it after the answer, as a status poll does with its next call.
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    sh->job_done = true;
  });
  for (int i = 0; i < 400 && !shared.entered; i++) std::this_thread::sleep_for(std::chrono::milliseconds(5));
  assert(shared.entered);

  std::thread releaser([sh] {
    std::this_thread::sleep_for(std::chrono::milliseconds(150));
    sh->release = true;
  });
  t.app = Box<RedactorApp>();
  releaser.join();

  assert(shared.job_done);
  assert(shared.client_gone);
  assert(!shared.gone_before_job_done);
}
REGISTER_TEST(test_app_close_waits_for_job_in_remote_call);

// A plugin opens a file or a new untitled buffer in the window.
void test_app_ext_host_open_file_and_buffer()
{
  TestApp t({{"a.txt", "alpha\n"}, {"b.txt", "beta\n"}});
  RedactorWindow *w = &t.Window();

  t.app->ext_host.open_file_fn(w, (t.workspace / "b.txt").string());
  t.Frames(2);
  assert(t.ActiveEditor()->file_target.is_file);
  assert(TestApp::Text(*t.ActiveEditor()) == "beta\n");

  t.app->ext_host.new_buffer_fn(w, "scratch text");
  t.Frames(2);
  assert(TestApp::Text(*t.ActiveEditor()) == "scratch text");
  assert(!t.ActiveEditor()->file_target.is_file);
  // A missing window is a no-op, not a crash.
  t.app->ext_host.open_file_fn(nullptr, (t.workspace / "a.txt").string());
  t.app->ext_host.new_buffer_fn(nullptr, "ignored");
}
REGISTER_TEST(test_app_ext_host_open_file_and_buffer);

// A plugin opens CSV text as a read-only table tab.
void test_app_ext_host_open_table()
{
  TestApp t;
  assert(t.app->ext_host.open_table_fn(&t.Window(), "data.csv", "name,qty\nbolt,4\n"));
  t.Frames(2);
  Editor *table = t.ActiveEditor();
  assert(table && table->CanShowTable());
  assert(table->read_only);
  assert(TestApp::Text(*table) == "name,qty\nbolt,4\n");
  assert(!t.app->ext_host.open_table_fn(nullptr, "x.csv", "a\n"));
}
REGISTER_TEST(test_app_ext_host_open_table);

// get_open_files lists the files open as tabs (not untitled buffers); find_files
// matches paths under the project, skipping the folders that are never searched.
void test_app_ext_host_open_and_find_files()
{
  TestApp t({{"src/main.cpp", ""}, {"src/util/helpers.cpp", ""}, {"notes.txt", ""},
             {"node_modules/pkg/index.js", ""}, {".git/HEAD", ""}});
  RedactorWindow *w = &t.Window();
  _OpenFile(t, "src/main.cpp");
  _OpenFile(t, "notes.txt");
  t.app->ext_host.new_buffer_fn(w, "untitled");
  t.Frames(2);

  std::vector<std::string> open = t.app->ext_host.get_open_files_fn(w);
  assert(open.size() == 2);
  assert(std::find(open.begin(), open.end(), (t.workspace / "src/main.cpp").string()) != open.end());
  assert(std::find(open.begin(), open.end(), (t.workspace / "notes.txt").string()) != open.end());
  assert(t.app->ext_host.get_open_files_fn(nullptr).empty());

  assert(t.app->ext_host.get_project_root_fn(w) == t.workspace.string());
  assert(t.app->ext_host.get_project_root_fn(nullptr).empty());

  // The app keeps its own .redactor folder in the project, so only check what's
  // there, and that nothing from the skipped folders is.
  std::vector<std::string> all = t.app->ext_host.find_files_fn(w, "");
  for (const char *expected : {"notes.txt", "src/main.cpp", "src/util/helpers.cpp"}) {
    assert(std::find(all.begin(), all.end(), expected) != all.end());
  }
  for (const std::string &rel : all) {
    assert(rel.find("node_modules") == std::string::npos);
    assert(rel.rfind(".git/", 0) != 0);
  }

  std::vector<std::string> cpp = t.app->ext_host.find_files_fn(w, "util");
  assert(cpp == std::vector<std::string>{"src/util/helpers.cpp"});
  assert(t.app->ext_host.find_files_fn(nullptr, "").empty());
}
REGISTER_TEST(test_app_ext_host_open_and_find_files);

// Window size, focus and zoom as plugins read and set them.
void test_app_ext_host_window_size_and_zoom()
{
  TestApp t;
  RedactorWindow *w = &t.Window();
  int width = 0, height = 0;
  SDL_GetWindowSize(w->sdl_window, &width, &height);
  assert(t.app->ext_host.get_window_width_fn(w) == width && width > 0);
  assert(t.app->ext_host.get_window_height_fn(w) == height && height > 0);
  assert(t.app->ext_host.get_window_width_fn(nullptr) == 0);
  assert(t.app->ext_host.get_window_height_fn(nullptr) == 0);
  assert(!t.app->ext_host.is_window_focused_fn(nullptr));

  assert(t.app->ext_host.set_zoom_fn(w, "editor", 1.5));
  assert(t.app->ext_host.get_zoom_fn(w, "editor") == 1.5);
  assert(!t.app->ext_host.set_zoom_fn(nullptr, "editor", 2.0));
  assert(t.app->ext_host.get_zoom_fn(nullptr, "editor") == 1.0);
}
REGISTER_TEST(test_app_ext_host_window_size_and_zoom);

// A plugin's modal shows in the window and closes; a quick pick replaces the
// one already open and starts with its filter empty.
void test_app_ext_host_plugin_modal_and_quick_pick()
{
  TestApp t;
  RedactorWindow *w = &t.Window();

  t.app->ext_host.show_plugin_modal(w, DeclarativeWidget::Modal("lifecycle_modal", {DeclarativeWidget::Text("hi")}),
                                    WeakRef<UmkaRunner>{}, "onResult");
  assert(w->plugin_modal.open);
  t.app->ext_host.close_plugin_modal(w);
  assert(!w->plugin_modal.open);

  std::vector<ScriptHost::QuickPickItem> items = {{"one", "One", "first"}, {"two", "Two", ""}};
  t.app->ext_host.show_plugin_quick_pick(w, items, "Pick one", WeakRef<UmkaRunner>{}, "onPick");
  assert(w->plugin_quick_pick.open);
  assert(w->plugin_quick_pick.item_count == 2);
  assert(w->plugin_quick_pick.items.size() == 2);
  assert(w->plugin_quick_pick.items[1].label == "Two");
  assert(w->plugin_quick_pick.placeholder == "Pick one");

  w->plugin_quick_pick.selected = 1;
  t.app->ext_host.show_plugin_quick_pick(w, {{"three", "Three", ""}}, "Again", WeakRef<UmkaRunner>{}, "onPick");
  assert(w->plugin_quick_pick.item_count == 1);
  assert(w->plugin_quick_pick.selected == 0);
  assert(w->plugin_quick_pick.items.size() == 1);
  assert(w->plugin_quick_pick.items[0].label == "Three");
  assert(w->plugin_quick_pick.search.buf.empty());
}
REGISTER_TEST(test_app_ext_host_plugin_modal_and_quick_pick);

// A plugin's notifyWarning shows as a toast in the focused window, titled.
void test_app_notify_hook_shows_toast()
{
  TestApp t;
  ExtNotify::GetHook()(ExtNotify::Level::WARN, "Lint", "3 problems");
  RedactorWindow &w = t.Window();
  assert(!w.toasts.toasts.empty());
  const Toast &toast = w.toasts.toasts.back();
  assert(toast.text == "Lint: 3 problems");
  assert(toast.level == Toast::Level::WARN);

  ExtNotify::GetHook()(ExtNotify::Level::FAILED, "", "plain message");
  assert(w.toasts.toasts.back().text == "plain message");
  assert(w.toasts.toasts.back().level == Toast::Level::FAILED);
}
REGISTER_TEST(test_app_notify_hook_shows_toast);

// A value out of range in the user's redactor.toml is moved into range with a
// warning toast; the file's other settings still count.
void test_app_config_out_of_range_clamped_on_load()
{
  fs::path config = Paths::UserConfigFile();
  fs::create_directories(config.parent_path());
  std::ofstream(config) << "[editor]\ntab_size = 100\nword_wrap = true\n"
                           "[pr]\nmerge_method = \"fast-forward\"\n";
  TestApp t;
  assert(t.app->config.editor.tab_size == 8);
  assert(t.app->config.editor.word_wrap);
  assert(t.app->config.pr.merge_method == "squash");
  std::string why;
  assert(t.app->config.Validate(why));

  RedactorWindow &w = t.Window();
  int warnings = 0;
  for (const Toast &toast : w.toasts.toasts) {
    if (toast.level != Toast::Level::WARN) continue;
    if (toast.text.find("editor.tab_size") != std::string::npos) warnings++;
    if (toast.text.find("pr.merge_method") != std::string::npos) warnings++;
  }
  assert(warnings == 2);
}
REGISTER_TEST(test_app_config_out_of_range_clamped_on_load);

// Workbench "save session" stores the window's tabs; "restore latest" brings
// them back after the tabs have moved on.
void test_app_session_save_and_restore_latest()
{
  TestApp t({{"a.txt", "alpha\n"}, {"b.txt", "beta\n"}});
  _OpenFile(t, "a.txt");
  _OpenFile(t, "b.txt");
  assert(_Tabs(t) == 2);
  assert(t.Command("workbench.action.saveSession"));

  // Moving on: a third file, the active tab, with the saved two still open.
  _WriteOutside(t, "c.txt", "gamma\n");
  _OpenFile(t, "c.txt");
  assert(t.ActiveEditor()->file_target.filename == (t.workspace / "c.txt").string());

  assert(t.Command("workbench.action.restoreLatestSession"));
  t.Frames(2);
  std::vector<std::string> open;
  for (const auto &ed : t.app->editor_controller.editors) {
    if (ed && ed->file_target.is_file) open.push_back(ed->file_target.filename);
  }
  assert(std::find(open.begin(), open.end(), (t.workspace / "a.txt").string()) != open.end());
  assert(std::find(open.begin(), open.end(), (t.workspace / "b.txt").string()) != open.end());
}
REGISTER_TEST(test_app_session_save_and_restore_latest);

// Going to the background saves unsaved text to crash recovery, and the file
// on disk stays as it was.
void test_app_suspend_saves_dirty_buffers()
{
  TestApp t({{"notes.txt", "hello\n"}});
  Editor *editor = _OpenFile(t, "notes.txt");
  t.Type("abc ");
  assert(editor->is_dirty);

  SDL_Event suspend{};
  suspend.type = SDL_EVENT_WILL_ENTER_BACKGROUND;
  t.Send(suspend);
  assert(t.Frames(1) == SDL_APP_CONTINUE);

  std::optional<CrashRecovery::UnsavedData> saved = t.app->crash_recovery.LoadBuffer((t.workspace / "notes.txt").string());
  assert(saved.has_value());
  assert(saved->contents == "abc hello\n");
  assert(TestApp::ReadFile(t.workspace / "notes.txt") == "hello\n");
  assert(editor->is_dirty);
}
REGISTER_TEST(test_app_suspend_saves_dirty_buffers);

// Coming back to the foreground re-reads every window's file tree, once.
void test_app_resume_refreshes_files()
{
  TestApp t({{"a.txt", "x\n"}});
  U64 before = t.app->files_generation;

  SDL_Event resume{};
  resume.type = SDL_EVENT_DID_ENTER_FOREGROUND;
  t.Send(resume);
  assert(t.app->files_generation == before + 1);

  // Each resume asks for one re-read, however many frames follow.
  t.Send(resume);
  t.Frames(3);
  assert(t.app->files_generation == before + 2);
}
REGISTER_TEST(test_app_resume_refreshes_files);

// Back in the foreground with the remote connection gone, the app reconnects
// the same client. The LSP bridges (whose threads call through it) are
// stopped first; they used to keep running across the Connect, which
// replaces the socket under them. GetClient opens new ones once connected.
void test_app_resume_reconnect_drops_remote_lsp_bridges()
{
  fs::path served = TestTempDir("lifecycle_resume_reconnect_served");
  std::ofstream(served / "main.cpp") << "int main() {}\n";
  RedactorServer server;
  assert(server.Start(fs::weakly_canonical(served).string(), 0));

  TestApp t;
  RedactorApp &app = *t.app;
  assert(app.lsp_service);
  app.remote_client = Box<RemoteClient>::Make();
  RemoteClient &client = *app.remote_client;
  assert(client.Connect("127.0.0.1", server.port, server.token));
  for (int i = 0; i < 500 && !client.IsConnected(); i++) SDL_Delay(10);
  assert(client.IsConnected());
  app.lsp_service->SetRemoteClient(&client);
  assert(app.lsp_service->GetClient("main.cpp"));
  assert(app.lsp_service->_bridges.size() == 1);

  // The connection drops (the app was suspended); the client keeps where it
  // was connected to.
  client.Disconnect();
  assert(!client.IsConnected() && client.port == server.port);

  SDL_Event resume{};
  resume.type = SDL_EVENT_DID_ENTER_FOREGROUND;
  t.Send(resume);
  assert(app.lsp_service->_bridges.empty());
  for (int i = 0; i < 500 && !client.IsConnected(); i++) SDL_Delay(10);
  assert(client.IsConnected());
  assert(app.lsp_service->GetClient("main.cpp"));
  assert(app.lsp_service->_bridges.size() == 1);
  t.app = Box<RedactorApp>();
  server.Stop();
}
REGISTER_TEST(test_app_resume_reconnect_drops_remote_lsp_bridges);

// Open files are looked at again once a second, not every frame: a change on
// disk waits for the interval, or for a due check.
void test_app_files_changed_on_disk_polling()
{
  TestApp t({{"notes.txt", "one\n"}});
  Editor *editor = _OpenFile(t, "notes.txt");
  assert(TestApp::Text(*editor) == "one\n");

  const Uint64 start = 1000000;
  t.app->CheckFilesOnDisk(start);
  _WriteOutside(t, "notes.txt", "two\n");

  // Too soon after the last look: nothing.
  t.app->CheckFilesOnDisk(start + RedactorApp::DISK_CHECK_INTERVAL_MS - 1);
  assert(TestApp::Text(*editor) == "one\n");

  // The interval has passed: the clean buffer takes the new text.
  t.app->CheckFilesOnDisk(start + RedactorApp::DISK_CHECK_INTERVAL_MS);
  assert(TestApp::Text(*editor) == "two\n");
  assert(!editor->is_dirty);

  // A due check runs whatever the time.
  _WriteOutside(t, "notes.txt", "three\n");
  t.app->disk_check_due = true;
  t.app->CheckFilesOnDisk(start + RedactorApp::DISK_CHECK_INTERVAL_MS);
  assert(TestApp::Text(*editor) == "three\n");
  assert(!t.app->disk_check_due);
}
REGISTER_TEST(test_app_files_changed_on_disk_polling);

// A change on disk never overwrites unsaved edits: the tab is flagged instead.
void test_app_disk_change_keeps_unsaved_edits()
{
  TestApp t({{"notes.txt", "hello\n"}});
  Editor *editor = _OpenFile(t, "notes.txt");
  t.Type("mine ");
  assert(editor->is_dirty);

  _WriteOutside(t, "notes.txt", "theirs\n");
  t.app->disk_check_due = true;
  t.app->CheckFilesOnDisk(5000);
  assert(TestApp::Text(*editor) == "mine hello\n");
  assert(editor->is_dirty);
  assert(editor->disk_notice == Editor::DiskNotice::CHANGED);
}
REGISTER_TEST(test_app_disk_change_keeps_unsaved_edits);

// An editor's CreatedFile request makes every window re-read its file tree;
// the requests are taken off the editor once drained.
void test_app_drain_created_file_event()
{
  TestApp t({{"notes.txt", "hello\n"}});
  Editor *editor = _OpenFile(t, "notes.txt");
  U64 before = t.app->files_generation;

  editor->events.push_back(EditorEvent{EditorEvent::Kind::CreatedFile, "", {}});
  t.app->DrainEditorEvents();
  assert(t.app->files_generation == before + 1);
  assert(editor->events.empty());

  t.app->DrainEditorEvents();
  assert(t.app->files_generation == before + 1);
}
REGISTER_TEST(test_app_drain_created_file_event);

// An editor's OpenFile request (":e path") opens the file in its window, but
// one for a background tab is dropped.
void test_app_drain_open_file_requests()
{
  TestApp t({{"a.txt", "alpha\n"}, {"b.txt", "beta\n"}, {"c.txt", "gamma\n"}});
  Editor *a = _OpenFile(t, "a.txt");
  _OpenFile(t, "b.txt");
  assert(t.ActiveEditor()->file_target.filename == (t.workspace / "b.txt").string());

  // a.txt is now a background tab: its request is dropped.
  a->events.push_back(EditorEvent{EditorEvent::Kind::OpenFile, (t.workspace / "c.txt").string(), {}});
  t.app->DrainEditorEvents();
  assert(a->events.empty());
  assert(t.ActiveEditor()->file_target.filename == (t.workspace / "b.txt").string());
  assert(TestApp::Text(*t.ActiveEditor()) == "beta\n");

  // The active tab's request opens the file.
  t.ActiveEditor()->events.push_back(EditorEvent{EditorEvent::Kind::OpenFile, (t.workspace / "c.txt").string(), {}});
  t.app->DrainEditorEvents();
  t.Frames(2);
  assert(t.ActiveEditor()->file_target.filename == (t.workspace / "c.txt").string());
  assert(TestApp::Text(*t.ActiveEditor()) == "gamma\n");
}
REGISTER_TEST(test_app_drain_open_file_requests);

// Looking windows up by id or by screen position; an unknown id closes nothing.
void test_app_window_lookup_and_unknown_close()
{
  TestApp t;
  t.Frames(2);
  RedactorWindow *first = &t.Window(0);
  assert(t.app->GetWindowByID(t.WindowID(0)) == first);
  assert(t.app->GetWindowByID(0) == nullptr);

  t.app->CreateWindow("second", 800, 600);
  t.Frames(2);
  RedactorWindow *second = &t.Window(1);
  assert(t.app->GetWindowByID(SDL_GetWindowID(second->sdl_window)) == second);

  int x = 0, y = 0, w = 0, h = 0;
  SDL_GetWindowPosition(first->sdl_window, &x, &y);
  SDL_GetWindowSize(first->sdl_window, &w, &h);
  assert(t.app->FindWindowAtGlobal((float)x + 1, (float)y + 1) == first);
  assert(t.app->FindWindowAtGlobal((float)x - 100000, (float)y - 100000) == nullptr);

  t.app->CloseWindow(987654);
  assert(t.app->windows.size() == 2);
  assert(!t.app->quit);
}
REGISTER_TEST(test_app_window_lookup_and_unknown_close);

// The installed fonts are scanned in the background: null until the scan is
// done, then the same list every time.
void test_app_font_families_scan_once()
{
  TestApp t;
  t.app->FontFamilies();
  assert(t.app->font_catalog.state != FontCatalog::State::NOT_SCANNED);
  assert(t.FramesUntil([&] { return t.app->FontFamilies() != nullptr; }, 3000));
  const std::vector<FontFamily> *first = t.app->FontFamilies();
  assert(first == t.app->FontFamilies());
  assert(t.app->font_catalog.state == FontCatalog::State::SCANNED);
}
REGISTER_TEST(test_app_font_families_scan_once);

// Settings save only what differs from the shipped defaults; the user's config
// file is made on first request for editing.
void test_app_user_config_save_and_edit()
{
  TestApp t;
  std::string path = t.app->UserConfigForEditing();
  assert(!path.empty());
  assert(fs::exists(path));
  assert(path == Paths::UserConfigFile());

  t.app->config.editor.format_on_save = !t.app->config_defaults.editor.format_on_save;
  t.app->SaveConfig();
  std::string saved = TestApp::ReadFile(path);
  assert(saved.find("format_on_save") != std::string::npos);
  assert(saved.find("ui_scale") == std::string::npos);
}
REGISTER_TEST(test_app_user_config_save_and_edit);
