#include "ScriptHostInternal.hpp"
#include "Notify.hpp"
#include "Doctor/Doctor.hpp"
#include "UI/DeclarativeUi.hpp"
#include "GithubHost.hpp"
#include "GitHost.hpp"
#include "TaskHost.hpp"
#include "LuaRunner.hpp"
#include "UmkaRunner.hpp"
#include "Basics/FS.hpp"
#include "Basics/Paths.hpp"
#include "Basics/TomlValue.hpp"
#include "LuaHostApi.hpp"
#include <algorithm>
#include <cctype>
#include <filesystem>
#include <map>

// State the Umka bindings share (declared in ScriptHostInternal.hpp).
namespace ScriptHost::Internal {
CallState g_call;
std::function<void(RedactorWindow *, std::string, std::string)> g_open_diff_fn;
std::string g_course_bundled_dir, g_course_install_dir;
std::function<void(RedactorWindow *, const std::string &)> g_open_folder_fn;
} // namespace ScriptHost::Internal

namespace {
using namespace ScriptHost::Internal;

static std::unordered_map<std::string, std::map<std::string, std::vector<LspDiagnostic>>> g_diagnostics_by_file;
static std::function<void(const std::string &file_path)> g_diagnostics_changed_fn;

static std::string _NormalizeDiagPath(std::string_view path)
{
  if (path.empty()) return "";
  std::string p(path);
  if (p.rfind("file://", 0) == 0) {
    p = UriToPath(p);
  }
  std::string root = ScriptHost::GetWorkspaceRoot();
  std::filesystem::path fp(p);
  if (fp.is_relative() && !root.empty()) {
    fp = std::filesystem::path(root) / fp;
  }
  return fp.lexically_normal().string();
}


static std::vector<ScriptHost::StatusBarItem> g_status_bar_items;
} // namespace

namespace ScriptHost {
using namespace ScriptHost::Internal;

void SetGithubHost(GithubHost *host)
{
  g_call.github = host;
}

GithubHost *GetGithubHost()
{
  return g_call.github;
}

void SetGitHost(GitHost *host)
{
  g_call.git = host;
}

GitHost *GetGitHost()
{
  return g_call.git;
}

void SetTaskHost(TaskHost *host)
{
  g_call.tasks = host;
}

TaskHost *GetTaskHost()
{
  return g_call.tasks;
}

constexpr size_t kMaxStorageBytes = 1024 * 1024;

std::function<std::string(RedactorWindow *)> g_project_root_fn;

bool ValidStorageName(const std::string &name)
{
  if (name.empty() || name.size() > 64) return false;
  for (char c : name) {
    if (!std::isalnum(static_cast<unsigned char>(c)) && c != '_' && c != '-') return false;
  }
  return true;
}

std::string StorageDir(const std::string &plugin_name, bool has_permission, RedactorWindow *win)
{
  if (plugin_name.empty() || !win || !g_project_root_fn) {
    Doctor::LogWarning("storage: no plugin or window to store in");
    return "";
  }
  if (!has_permission) {
    Doctor::LogWarning("storage: plugin '%s' didn't declare permissions = [\"storage\"]", plugin_name.c_str());
    return "";
  }
  if (!ValidStorageName(plugin_name)) {
    Doctor::LogWarning("storage: invalid plugin name '%s'", plugin_name.c_str());
    return "";
  }
  std::string root = g_project_root_fn(win);
  if (root.empty()) {
    Doctor::LogWarning("storage: no project folder is open");
    return "";
  }
  return root + "/.redactor/plugins/" + plugin_name;
}

std::string StoragePath(const std::string &plugin_name, bool has_permission, const std::string &key, RedactorWindow *win)
{
  if (!ValidStorageName(key)) {
    Doctor::LogWarning("storage: refused key '%s' from plugin '%s'", key.c_str(), plugin_name.c_str());
    return "";
  }
  std::string dir = StorageDir(plugin_name, has_permission, win);
  if (dir.empty()) return "";
  return dir + "/" + key + ".txt";
}

bool StorageHasKey(const std::string &plugin_name, bool has_permission, const std::string &key, RedactorWindow *win)
{
  std::string path = StoragePath(plugin_name, has_permission, key, win);
  if (path.empty()) return false;
  std::error_code ec;
  return std::filesystem::exists(path, ec) && std::filesystem::is_regular_file(path, ec);
}

std::string StorageReadText(const std::string &plugin_name, bool has_permission, const std::string &key, RedactorWindow *win)
{
  std::string path = StoragePath(plugin_name, has_permission, key, win);
  if (!path.empty()) {
    if (auto content = FS::ReadRawFileString(path)) return std::move(*content);
  }
  return "";
}

bool StorageWriteText(const std::string &plugin_name, bool has_permission, const std::string &key, const std::string &text, RedactorWindow *win)
{
  if (text.size() > kMaxStorageBytes) {
    Doctor::LogWarning("storage: value for key '%s' exceeds 1MB limit", key.c_str());
    return false;
  }
  std::string path = StoragePath(plugin_name, has_permission, key, win);
  if (path.empty()) return false;
  std::error_code ec;
  std::filesystem::create_directories(std::filesystem::path(path).parent_path(), ec);
  if (!ec) {
    std::vector<U8> bytes(text.begin(), text.end());
    return FS::WriteRawFile(path, bytes);
  }
  return false;
}

bool StorageDeleteKey(const std::string &plugin_name, bool has_permission, const std::string &key, RedactorWindow *win)
{
  std::string path = StoragePath(plugin_name, has_permission, key, win);
  if (path.empty()) return false;
  std::error_code ec;
  if (!std::filesystem::exists(path, ec)) return true;
  return std::filesystem::remove(path, ec);
}

std::vector<std::string> StorageListKeys(const std::string &plugin_name, bool has_permission, RedactorWindow *win)
{
  std::string dir = StorageDir(plugin_name, has_permission, win);
  if (dir.empty()) return {};
  std::vector<std::string> keys;
  std::error_code ec;
  if (!std::filesystem::exists(dir, ec) || !std::filesystem::is_directory(dir, ec)) return {};
  for (const auto &entry : std::filesystem::directory_iterator(dir, ec)) {
    if (ec) break;
    if (entry.is_regular_file(ec)) {
      std::string filename = entry.path().filename().string();
      if (filename.size() > 4 && filename.substr(filename.size() - 4) == ".txt") {
        std::string key = filename.substr(0, filename.size() - 4);
        if (ValidStorageName(key)) keys.push_back(std::move(key));
      }
    }
  }
  std::sort(keys.begin(), keys.end());
  return keys;
}

static std::unordered_map<std::string, std::unordered_map<std::string, std::string>> g_manifest_config_defaults;

static std::unordered_map<std::string, std::unordered_map<std::string, std::string>> g_manifest_config_types;

static std::unordered_map<std::string, std::unordered_map<std::string, std::string>> g_config_cache;

static std::unordered_map<std::string, bool> g_config_loaded;

static std::unordered_map<std::string, WeakRef<UmkaRunner>> g_plugin_umka_runners;

static std::unordered_map<std::string, WeakRef<LuaRunner>> g_plugin_lua_runners;

void RegisterUmkaRunner(const std::string &plugin_name, WeakRef<UmkaRunner> runner)
{
  if (!plugin_name.empty()) {
    g_plugin_umka_runners[plugin_name] = runner;
  }
}

void RegisterLuaRunner(const std::string &plugin_name, WeakRef<LuaRunner> runner)
{
  if (!plugin_name.empty()) {
    g_plugin_lua_runners[plugin_name] = runner;
  }
}

RefCnt<UmkaRunner> GetUmkaRunner(const std::string &plugin_name)
{
  auto it = g_plugin_umka_runners.find(plugin_name);
  if (it != g_plugin_umka_runners.end()) {
    return it->second.Lock();
  }
  return {};
}

RefCnt<LuaRunner> GetLuaRunner(const std::string &plugin_name)
{
  auto it = g_plugin_lua_runners.find(plugin_name);
  if (it != g_plugin_lua_runners.end()) {
    return it->second.Lock();
  }
  return {};
}

static bool ValidConfigKey(const std::string &key)
{
  if (key.empty() || key.size() > 128) return false;
  if (key.front() == '.' || key.back() == '.') return false;
  for (size_t i = 0; i < key.size(); ++i) {
    char c = key[i];
    if (c == '.' && i + 1 < key.size() && key[i + 1] == '.') return false;
    if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '.')) {
      return false;
    }
  }
  return true;
}

static std::string ConfigDir(const std::string &plugin_name, RedactorWindow *win)
{
  if (plugin_name.empty() || !ValidStorageName(plugin_name)) return "";
  std::string root = g_project_root_fn ? g_project_root_fn(win) : "";
  if (!root.empty()) {
    return root + "/.redactor/plugins/" + plugin_name;
  }
  return "";
}

static std::string ConfigPath(const std::string &plugin_name, RedactorWindow *win)
{
  std::string dir = ConfigDir(plugin_name, win);
  if (dir.empty()) return "";
  return dir + "/config.toml";
}

static std::string TomlEscape(const std::string &s)
{
  std::string out;
  out.reserve(s.size() + 2);
  for (char c : s) {
    if (c == '"') out += "\\\"";
    else if (c == '\\') out += "\\\\";
    else if (c == '\n') out += "\\n";
    else if (c == '\r') out += "\\r";
    else if (c == '\t') out += "\\t";
    else out += c;
  }
  return out;
}

static void LoadTomlTable(toml_table_t *tbl, const std::string &prefix, std::unordered_map<std::string, std::string> &cache)
{
  if (!tbl) return;
  int count = toml_table_len(tbl);
  for (int i = 0; i < count; ++i) {
    int klen = 0;
    const char *k = toml_table_key(tbl, i, &klen);
    if (!k) continue;
    std::string raw_key(k, klen);
    std::string full_key = prefix.empty() ? raw_key : (prefix + "." + raw_key);

    toml_table_t *sub_tbl = toml_table_table(tbl, k);
    if (sub_tbl) {
      LoadTomlTable(sub_tbl, full_key, cache);
      continue;
    }

    if (auto s = TomlString(tbl, k)) {
      cache[full_key] = *s;
    } else {
      toml_value_t b = toml_table_bool(tbl, k);
      if (b.ok) {
        cache[full_key] = b.u.b ? "true" : "false";
      } else {
        toml_value_t iv = toml_table_int(tbl, k);
        if (iv.ok) {
          cache[full_key] = std::to_string(iv.u.i);
        } else {
          toml_value_t dv = toml_table_double(tbl, k);
          if (dv.ok) {
            cache[full_key] = std::to_string(dv.u.d);
          }
        }
      }
    }
  }
}

static void EnsureConfigLoaded(const std::string &plugin_name, RedactorWindow *win)
{
  if (g_config_loaded[plugin_name]) return;
  g_config_loaded[plugin_name] = true;

  std::string path = ConfigPath(plugin_name, win);
  if (path.empty()) return;

  std::error_code ec;
  if (!std::filesystem::exists(path, ec)) return;

  auto content = FS::ReadRawFileString(path);
  if (!content) return;

  char error_buf[256];
  TomlDoc doc(toml_parse((char *)content->c_str(), error_buf, sizeof(error_buf)));
  if (!doc.table) return;

  LoadTomlTable(doc.table, "", g_config_cache[plugin_name]);
}

static void NotifyConfigChanged(const std::string &plugin_name, const std::string &key, const std::string &value)
{
  thread_local bool s_in_config_changed = false;
  if (s_in_config_changed) return;
  s_in_config_changed = true;

  // 1. Umka runner
  RefCnt<UmkaRunner> active_u = g_call.active_runner.Lock();
  if (active_u && active_u->plugin_name == plugin_name) {
    if (active_u->HasEntry("onConfigChanged")) {
      active_u->CallEntryWithStrArgs("onConfigChanged", {key, value});
    }
  } else {
    auto it = g_plugin_umka_runners.find(plugin_name);
    if (it != g_plugin_umka_runners.end()) {
      if (auto u = it->second.Lock()) {
        if (u->HasEntry("onConfigChanged")) {
          u->CallEntryWithStrArgs("onConfigChanged", {key, value});
        }
      }
    }
  }

  // 2. Lua runner
  RefCnt<LuaRunner> active_l = LuaHostApi::GetActiveRunner().Lock();
  if (active_l && active_l->plugin_name == plugin_name) {
    if (active_l->HasEntry("onConfigChanged")) {
      active_l->CallEntryWithStrArgs("onConfigChanged", {key, value});
    }
  } else {
    auto it = g_plugin_lua_runners.find(plugin_name);
    if (it != g_plugin_lua_runners.end()) {
      if (auto l = it->second.Lock()) {
        if (l->HasEntry("onConfigChanged")) {
          l->CallEntryWithStrArgs("onConfigChanged", {key, value});
        }
      }
    }
  }

  s_in_config_changed = false;
}

void SetManifestConfigDefault(const std::string &plugin_name, const std::string &key, const std::string &val)
{
  if (!plugin_name.empty() && !key.empty()) {
    g_manifest_config_defaults[plugin_name][key] = val;
  }
}

std::string GetManifestConfigDefault(const std::string &plugin_name, const std::string &key)
{
  auto it_p = g_manifest_config_defaults.find(plugin_name);
  if (it_p != g_manifest_config_defaults.end()) {
    auto it_k = it_p->second.find(key);
    if (it_k != it_p->second.end()) return it_k->second;
  }
  return "";
}

void SetManifestConfigType(const std::string &plugin_name, const std::string &key, const std::string &type)
{
  if (!plugin_name.empty() && !key.empty()) {
    g_manifest_config_types[plugin_name][key] = type;
  }
}

std::string GetManifestConfigType(const std::string &plugin_name, const std::string &key)
{
  auto it_p = g_manifest_config_types.find(plugin_name);
  if (it_p != g_manifest_config_types.end()) {
    auto it_k = it_p->second.find(key);
    if (it_k != it_p->second.end()) return it_k->second;
  }
  return "string";
}

void ClearConfigCache()
{
  g_manifest_config_defaults.clear();
  g_manifest_config_types.clear();
  g_config_cache.clear();
  g_config_loaded.clear();
  g_plugin_umka_runners.clear();
  g_plugin_lua_runners.clear();
}

std::string ConfigGet(const std::string &plugin_name, const std::string &key, const std::string &default_val, RedactorWindow *win)
{
  if (plugin_name.empty() || key.empty()) return default_val;
  EnsureConfigLoaded(plugin_name, win);

  auto it_p = g_config_cache.find(plugin_name);
  if (it_p != g_config_cache.end()) {
    auto it_k = it_p->second.find(key);
    if (it_k != it_p->second.end()) return it_k->second;
  }

  auto it_def_p = g_manifest_config_defaults.find(plugin_name);
  if (it_def_p != g_manifest_config_defaults.end()) {
    auto it_def_k = it_def_p->second.find(key);
    if (it_def_k != it_def_p->second.end()) return it_def_k->second;
  }

  return default_val;
}

bool ConfigHas(const std::string &plugin_name, const std::string &key, RedactorWindow *win)
{
  if (plugin_name.empty() || key.empty()) return false;
  EnsureConfigLoaded(plugin_name, win);

  auto it_p = g_config_cache.find(plugin_name);
  if (it_p != g_config_cache.end()) {
    if (it_p->second.find(key) != it_p->second.end()) return true;
  }

  auto it_def_p = g_manifest_config_defaults.find(plugin_name);
  if (it_def_p != g_manifest_config_defaults.end()) {
    if (it_def_p->second.find(key) != it_def_p->second.end()) return true;
  }

  return false;
}

bool ConfigSet(const std::string &plugin_name, const std::string &key, const std::string &value, RedactorWindow *win)
{
  if (!ValidConfigKey(key)) {
    Doctor::LogWarning("config: invalid key '%s' from plugin '%s'", key.c_str(), plugin_name.c_str());
    return false;
  }
  if (!ValidStorageName(plugin_name)) {
    Doctor::LogWarning("config: invalid plugin name '%s'", plugin_name.c_str());
    return false;
  }

  EnsureConfigLoaded(plugin_name, win);
  g_config_cache[plugin_name][key] = value;

  std::string path = ConfigPath(plugin_name, win);
  if (!path.empty()) {
    std::error_code ec;
    std::filesystem::create_directories(std::filesystem::path(path).parent_path(), ec);
    if (!ec) {
      std::string toml = "# Configuration for " + plugin_name + "\n";
      std::vector<std::pair<std::string, std::string>> items(g_config_cache[plugin_name].begin(), g_config_cache[plugin_name].end());
      std::sort(items.begin(), items.end());
      for (const auto &item : items) {
        toml += item.first + " = \"" + TomlEscape(item.second) + "\"\n";
      }
      std::vector<U8> bytes(toml.begin(), toml.end());
      FS::WriteRawFile(path, bytes);
    }
  }

  NotifyConfigChanged(plugin_name, key, value);
  return true;
}

std::vector<PanelEvent> g_panel_events;

void WireClicks(DeclarativeWidget &w, const std::string &panel, int depth = 0)
{
  if (depth >= DeclarativeUiRenderer::MAX_NESTING_DEPTH) return;
  if (w.kind == WidgetKind::BUTTON) {
    auto original_on_click = std::move(w.on_click);
    w.on_click = [panel, original_on_click = std::move(original_on_click)](const std::string &id, const std::string &arg) {
      if (original_on_click) original_on_click(id, arg);
      g_panel_events.push_back({panel, id});
    };
  }
  for (DeclarativeWidget &child : w.children) WireClicks(child, panel, depth + 1);
}

bool SetRootOfCurrentPanel(int handle)
{
  bool ok = ValidHandle(handle) && !g_call.current_panel.empty();
  if (ok) {
    DeclarativeWidget root = g_call.widget_arena[handle];
    WireClicks(root, g_call.current_panel);
    g_call.panel_root = std::move(root);
    g_call.have_panel_root = true;
  }
  return ok;
}

void SetActiveEditor(Buffer *buffer,
    std::function<BufferCurs()> get_cursor_a,
    std::function<BufferCurs()> get_cursor_b,
    std::function<void(std::vector<BufferEdit>)> apply_edits,
    std::function<std::string()> get_file_path,
    std::function<std::string()> get_language,
    std::function<bool()> is_dirty,
    std::function<bool()> save,
    std::function<void(BufferCurs, BufferCurs)> set_selection)
{
  g_call.active_buffer = buffer;
  g_call.get_cursor_a = std::move(get_cursor_a);
  g_call.get_cursor_b = std::move(get_cursor_b);
  g_call.apply_edits = std::move(apply_edits);
  g_call.get_file_path = std::move(get_file_path);
  g_call.get_language = std::move(get_language);
  g_call.is_dirty = std::move(is_dirty);
  g_call.save_editor = std::move(save);
  g_call.set_selection = std::move(set_selection);
}

void SetCourseDirs(std::string bundled_dir, std::string install_dir)
{
  g_course_bundled_dir = std::move(bundled_dir);
  g_course_install_dir = std::move(install_dir);
}

void SetOpenFolderFn(std::function<void(RedactorWindow *, const std::string &)> open_folder)
{
  g_open_folder_fn = std::move(open_folder);
}

void SetProjectRootFn(std::function<std::string(RedactorWindow *)> root_of)
{
  g_project_root_fn = std::move(root_of);
}

void SetActiveWindow(RedactorWindow *window,
    std::function<void(RedactorWindow *, DeclarativeWidget, WeakRef<UmkaRunner>, std::string)> show_modal,
    std::function<void(RedactorWindow *)> close_modal,
    std::function<void(RedactorWindow *, std::string)> open_file,
    std::function<void(RedactorWindow *, std::string)> new_buffer,
    std::function<double(RedactorWindow *, std::string)> get_zoom,
    std::function<bool(RedactorWindow *, std::string, double)> set_zoom,
    std::function<std::string(RedactorWindow *)> get_project_root,
    std::function<std::vector<std::string>(RedactorWindow *)> get_open_files,
    std::function<std::vector<std::string>(RedactorWindow *, std::string)> find_files,
    std::function<int(RedactorWindow *)> get_width,
    std::function<int(RedactorWindow *)> get_height,
    std::function<bool(RedactorWindow *)> is_focused,
    std::function<void(RedactorWindow *, std::vector<QuickPickItem>, std::string, WeakRef<UmkaRunner>, std::string)> show_quick_pick,
    std::function<void(RedactorWindow *, DeclarativeWidget, std::string, std::string)> show_wasm_modal)
{
  g_call.widget_arena.clear();
  g_call.active_window = window;
  g_call.show_modal_fn = std::move(show_modal);
  g_call.close_modal_fn = std::move(close_modal);
  g_call.open_file_fn = std::move(open_file);
  g_call.new_buffer_fn = std::move(new_buffer);
  g_call.get_zoom_fn = std::move(get_zoom);
  g_call.set_zoom_fn = std::move(set_zoom);
  g_call.get_workspace_root_fn = std::move(get_project_root);
  g_call.get_open_files_fn = std::move(get_open_files);
  g_call.find_files_fn = std::move(find_files);
  g_call.get_window_width_fn = std::move(get_width);
  g_call.get_window_height_fn = std::move(get_height);
  g_call.is_window_focused_fn = std::move(is_focused);
  g_call.show_quick_pick_fn = std::move(show_quick_pick);
  g_call.show_wasm_modal_fn = std::move(show_wasm_modal);
}

void SetActiveRunner(WeakRef<UmkaRunner> runner)
{
  g_call.active_runner = runner;
  if (auto r = runner.Lock()) {
    if (!r->plugin_name.empty()) {
      RegisterUmkaRunner(r->plugin_name, runner);
    }
  }
}

Buffer *GetActiveBuffer() { return g_call.active_buffer; }

BufferCurs GetCursorA() { return CursorA(); }

BufferCurs GetCursorB() { return CursorB(); }

void ApplyEdits(std::vector<BufferEdit> edits) {
  if (g_call.apply_edits) g_call.apply_edits(std::move(edits));
}

std::string GetEditorFilePath() {
  return g_call.get_file_path ? g_call.get_file_path() : "";
}

std::string GetEditorLanguage() {
  return g_call.get_language ? g_call.get_language() : "";
}

bool GetEditorIsDirty() {
  return g_call.is_dirty ? g_call.is_dirty() : false;
}

bool SaveActiveEditor() {
  return g_call.save_editor ? g_call.save_editor() : false;
}

bool SetEditorSelection(BufferCurs a, BufferCurs b) {
  if (!g_call.active_buffer || !g_call.set_selection) return false;
  int total_lines = (int)g_call.active_buffer->lines.size();
  if (total_lines == 0) return false;
  a.line = std::clamp(a.line, 0, total_lines - 1);
  b.line = std::clamp(b.line, 0, total_lines - 1);
  a.column = std::clamp(a.column, 0, (int)g_call.active_buffer->lines[a.line].data.size());
  b.column = std::clamp(b.column, 0, (int)g_call.active_buffer->lines[b.line].data.size());
  g_call.set_selection(a, b);
  return true;
}

RedactorWindow *GetActiveWindow() { return g_call.active_window; }

void CloseActiveModal() {
  if (g_call.active_window && g_call.close_modal_fn) g_call.close_modal_fn(g_call.active_window);
}

bool ShowWasmModal(const std::string &plugin, const DeclarativeWidget &widget, const std::string &on_result) {
  if (!g_call.active_window || !g_call.show_wasm_modal_fn) return false;
  g_call.show_wasm_modal_fn(g_call.active_window, widget, plugin, on_result);
  return true;
}

void RequestOpenFile(const std::string &path) {
  if (g_call.active_window && g_call.open_file_fn) g_call.open_file_fn(g_call.active_window, path);
}

void RequestNewBuffer(const std::string &content) {
  if (g_call.active_window && g_call.new_buffer_fn) g_call.new_buffer_fn(g_call.active_window, content);
}

void SetOpenTableFn(std::function<bool(RedactorWindow *, std::string, std::string)> fn) {
  g_call.open_table_fn = std::move(fn);
}

bool RequestOpenTable(const std::string &title, const std::string &csv) {
  if (g_call.active_window && g_call.open_table_fn) {
    return g_call.open_table_fn(g_call.active_window, title, csv);
  }
  return false;
}

void RequestOpenDiff(const std::string &title, const std::string &patch) {
  if (g_call.active_window && g_open_diff_fn) g_open_diff_fn(g_call.active_window, title, patch);
}

double QueryZoom(const std::string &target) {
  return (g_call.active_window && g_call.get_zoom_fn) ? g_call.get_zoom_fn(g_call.active_window, target) : 1.0;
}

bool ApplyZoom(const std::string &target, double factor) {
  return (g_call.active_window && g_call.set_zoom_fn) ? g_call.set_zoom_fn(g_call.active_window, target, factor) : false;
}

std::string GetWorkspaceRoot() {
  if (g_call.active_window) {
    if (g_call.get_workspace_root_fn) return g_call.get_workspace_root_fn(g_call.active_window);
    if (g_project_root_fn) return g_project_root_fn(g_call.active_window);
  }
  return "";
}

std::string GetWorkspaceActiveFile() {
  return GetEditorFilePath();
}

std::vector<std::string> GetWorkspaceOpenFiles() {
  return (g_call.active_window && g_call.get_open_files_fn) ? g_call.get_open_files_fn(g_call.active_window) : std::vector<std::string>{};
}

std::vector<std::string> FindWorkspaceFiles(const std::string &pattern) {
  return (g_call.active_window && g_call.find_files_fn) ? g_call.find_files_fn(g_call.active_window, pattern) : std::vector<std::string>{};
}

bool SetStatusBarItem(const std::string &id, const std::string &text, const std::string &command_id) {
  for (auto &item : g_status_bar_items) {
    if (item.id == id) {
      item.text = text;
      item.command_id = command_id;
      return true;
    }
  }
  g_status_bar_items.push_back({id, text, command_id});
  return true;
}

std::string GetStatusBarItem(const std::string &id) {
  for (const auto &item : g_status_bar_items) {
    if (item.id == id) return item.text;
  }
  return "";
}

bool RemoveStatusBarItem(const std::string &id) {
  for (auto it = g_status_bar_items.begin(); it != g_status_bar_items.end(); ++it) {
    if (it->id == id) {
      g_status_bar_items.erase(it);
      return true;
    }
  }
  return false;
}

std::vector<StatusBarItem> GetStatusBarItems() {
  return g_status_bar_items;
}

void ClearStatusBarItems() {
  g_status_bar_items.clear();
}

int GetWindowWidth() {
  return (g_call.active_window && g_call.get_window_width_fn) ? g_call.get_window_width_fn(g_call.active_window) : 0;
}

int GetWindowHeight() {
  return (g_call.active_window && g_call.get_window_height_fn) ? g_call.get_window_height_fn(g_call.active_window) : 0;
}

bool IsWindowFocused() {
  return (g_call.active_window && g_call.is_window_focused_fn) ? g_call.is_window_focused_fn(g_call.active_window) : false;
}

bool ShowActionPrompt(const std::string &title, const std::string &message, const std::vector<std::string> &actions, const std::string &on_result) {
  if (!g_call.active_window || !g_call.show_modal_fn) return false;
  DeclarativeWidget prompt = DeclarativeWidget::Modal(title.empty() ? "Action Required" : title);
  prompt.style.background_color = 0x2a2e42FF;
  prompt.style.border_color = 0x3b4261FF;
  prompt.style.padding_x = 16.0f;
  prompt.style.padding_y = 16.0f;

  if (!message.empty()) {
    prompt.children.push_back(DeclarativeWidget::Text(message));
    prompt.children.push_back(DeclarativeWidget::Gap(0, 12));
  }

  std::vector<DeclarativeWidget> row_children;
  for (const auto &act : actions) {
    row_children.push_back(DeclarativeWidget::Button(act, act));
    row_children.push_back(DeclarativeWidget::Gap(8, 0));
  }
  if (!row_children.empty()) {
    row_children.pop_back();
  }
  prompt.children.push_back(DeclarativeWidget::Row(std::move(row_children)));

  g_call.show_modal_fn(g_call.active_window, std::move(prompt), g_call.active_runner, on_result);
  return true;
}

bool ShowQuickPick(const std::vector<QuickPickItem> &items, const std::string &placeholder, const std::string &on_result) {
  if (!g_call.active_window || !g_call.show_quick_pick_fn) return false;
  g_call.show_quick_pick_fn(g_call.active_window, items, placeholder, g_call.active_runner, on_result);
  return true;
}

bool SetDiagnostics(const std::string &file_path, const std::string &collection_id, const std::vector<LspDiagnostic> &diags)
{
  if (file_path.empty()) return false;
  std::string norm = _NormalizeDiagPath(file_path);
  std::string col = collection_id.empty() ? "default" : collection_id;

  if (diags.empty()) {
    auto it = g_diagnostics_by_file.find(norm);
    if (it != g_diagnostics_by_file.end()) {
      it->second.erase(col);
      if (it->second.empty()) {
        g_diagnostics_by_file.erase(it);
      }
    }
  } else {
    std::vector<LspDiagnostic> copy = diags;
    for (auto &d : copy) {
      if (d.uri.empty()) d.uri = NormalizePath(norm);
    }
    g_diagnostics_by_file[norm][col] = std::move(copy);
  }

  if (g_diagnostics_changed_fn) {
    g_diagnostics_changed_fn(norm);
  }
  return true;
}

bool ClearDiagnostics(const std::string &file_path, const std::string &collection_id)
{
  if (file_path.empty()) return false;
  std::string norm = _NormalizeDiagPath(file_path);

  auto it = g_diagnostics_by_file.find(norm);
  if (it == g_diagnostics_by_file.end()) {
    for (auto iter = g_diagnostics_by_file.begin(); iter != g_diagnostics_by_file.end(); ++iter) {
      if (FS::SamePath(iter->first, norm) || FS::SamePath(iter->first, file_path)) {
        it = iter;
        norm = iter->first;
        break;
      }
    }
  }

  if (it != g_diagnostics_by_file.end()) {
    if (collection_id.empty()) {
      g_diagnostics_by_file.erase(it);
    } else {
      it->second.erase(collection_id);
      if (it->second.empty()) {
        g_diagnostics_by_file.erase(it);
      }
    }
  }

  if (g_diagnostics_changed_fn) {
    g_diagnostics_changed_fn(norm);
  }
  return true;
}

bool ClearAllDiagnostics()
{
  g_diagnostics_by_file.clear();
  if (g_diagnostics_changed_fn) {
    g_diagnostics_changed_fn("");
  }
  return true;
}

std::vector<LspDiagnostic> GetDiagnostics(const std::string &file_path, const std::string &collection_id)
{
  if (file_path.empty()) return {};
  std::string norm = _NormalizeDiagPath(file_path);

  auto it = g_diagnostics_by_file.find(norm);
  if (it == g_diagnostics_by_file.end()) {
    for (auto iter = g_diagnostics_by_file.begin(); iter != g_diagnostics_by_file.end(); ++iter) {
      if (FS::SamePath(iter->first, norm) || FS::SamePath(iter->first, file_path)) {
        it = iter;
        break;
      }
    }
  }

  if (it == g_diagnostics_by_file.end()) return {};

  if (!collection_id.empty()) {
    auto col_it = it->second.find(collection_id);
    if (col_it != it->second.end()) return col_it->second;
    return {};
  }

  std::vector<LspDiagnostic> result;
  for (const auto &[cid, list] : it->second) {
    result.insert(result.end(), list.begin(), list.end());
  }
  return result;
}

void SetDiagnosticsChangedFn(std::function<void(const std::string &file_path)> fn)
{
  g_diagnostics_changed_fn = std::move(fn);
}

static std::unordered_map<std::string, std::map<std::string, std::vector<Decoration>>> g_decorations_by_file;

static std::function<void(const std::string &file_path)> g_decorations_changed_fn;

static std::string _NormalizeDecoPath(std::string_view path)
{
  if (path.empty()) return "";
  std::string p(path);
  if (p.rfind("file://", 0) == 0) {
    p = UriToPath(p);
  }
  std::string root = ScriptHost::GetWorkspaceRoot();
  std::filesystem::path fp(p);
  if (fp.is_relative() && !root.empty()) {
    fp = std::filesystem::path(root) / fp;
  }
  return fp.lexically_normal().string();
}

bool SetDecorations(const std::string &file_path, const std::string &collection_id, const std::vector<Decoration> &decs)
{
  if (file_path.empty()) return false;
  std::string norm = _NormalizeDecoPath(file_path);
  std::string col = collection_id.empty() ? "default" : collection_id;

  if (decs.empty()) {
    auto it = g_decorations_by_file.find(norm);
    if (it != g_decorations_by_file.end()) {
      it->second.erase(col);
      if (it->second.empty()) {
        g_decorations_by_file.erase(it);
      }
    }
  } else {
    g_decorations_by_file[norm][col] = decs;
  }

  if (g_decorations_changed_fn) {
    g_decorations_changed_fn(norm);
  }
  return true;
}

bool AddDecoration(const std::string &file_path, const std::string &collection_id, const Decoration &dec)
{
  if (file_path.empty()) return false;
  std::string norm = _NormalizeDecoPath(file_path);
  std::string col = collection_id.empty() ? "default" : collection_id;
  g_decorations_by_file[norm][col].push_back(dec);
  if (g_decorations_changed_fn) {
    g_decorations_changed_fn(norm);
  }
  return true;
}

bool ClearDecorations(const std::string &file_path, const std::string &collection_id)
{
  if (file_path.empty()) return false;
  std::string norm = _NormalizeDecoPath(file_path);

  auto it = g_decorations_by_file.find(norm);
  if (it == g_decorations_by_file.end()) {
    for (auto iter = g_decorations_by_file.begin(); iter != g_decorations_by_file.end(); ++iter) {
      if (FS::SamePath(iter->first, norm) || FS::SamePath(iter->first, file_path)) {
        it = iter;
        norm = iter->first;
        break;
      }
    }
  }

  if (it != g_decorations_by_file.end()) {
    if (collection_id.empty()) {
      g_decorations_by_file.erase(it);
    } else {
      it->second.erase(collection_id);
      if (it->second.empty()) {
        g_decorations_by_file.erase(it);
      }
    }
  }

  if (g_decorations_changed_fn) {
    g_decorations_changed_fn(norm);
  }
  return true;
}

bool ClearAllDecorations(const std::string &collection_id)
{
  if (collection_id.empty()) {
    g_decorations_by_file.clear();
  } else {
    for (auto it = g_decorations_by_file.begin(); it != g_decorations_by_file.end(); ) {
      it->second.erase(collection_id);
      if (it->second.empty()) it = g_decorations_by_file.erase(it);
      else ++it;
    }
  }
  if (g_decorations_changed_fn) {
    g_decorations_changed_fn("");
  }
  return true;
}

std::vector<Decoration> GetDecorations(const std::string &file_path, const std::string &collection_id)
{
  if (file_path.empty()) return {};
  std::string norm = _NormalizeDecoPath(file_path);

  auto it = g_decorations_by_file.find(norm);
  if (it == g_decorations_by_file.end()) {
    for (auto iter = g_decorations_by_file.begin(); iter != g_decorations_by_file.end(); ++iter) {
      if (FS::SamePath(iter->first, norm) || FS::SamePath(iter->first, file_path)) {
        it = iter;
        break;
      }
    }
  }

  if (it == g_decorations_by_file.end()) return {};

  if (!collection_id.empty()) {
    auto col_it = it->second.find(collection_id);
    if (col_it != it->second.end()) return col_it->second;
    return {};
  }

  std::vector<Decoration> result;
  for (const auto &[cid, list] : it->second) {
    result.insert(result.end(), list.begin(), list.end());
  }
  return result;
}

void SetDecorationsChangedFn(std::function<void(const std::string &file_path)> fn)
{
  g_decorations_changed_fn = std::move(fn);
}

static ScriptHost::DocumentEvent g_last_document_event;

DocumentEvent GetLastDocumentEvent()
{
  return g_last_document_event;
}

void ClearLastDocumentEvent()
{
  g_last_document_event = {};
}

static uint64_t g_document_event_count = 0;

uint64_t DocumentEventCount()
{
  return g_document_event_count;
}

void DispatchDocumentEvent(DocumentEventKind kind, const std::string &path)
{
  thread_local bool s_in_dispatch_event = false;
  if (s_in_dispatch_event) return;
  s_in_dispatch_event = true;
  g_document_event_count++;

  g_last_document_event = {kind, path};

  const char *umka_fn1 = nullptr;
  const char *umka_fn2 = nullptr;
  switch (kind) {
    case DocumentEventKind::DID_OPEN:
      umka_fn1 = "onDidOpenTextDocument";
      umka_fn2 = "onDidOpen";
      break;
    case DocumentEventKind::DID_CHANGE:
      umka_fn1 = "onDidChangeTextDocument";
      umka_fn2 = "onDidChange";
      break;
    case DocumentEventKind::DID_SAVE:
      umka_fn1 = "onDidSaveTextDocument";
      umka_fn2 = "onDidSave";
      break;
    case DocumentEventKind::DID_CHANGE_ACTIVE:
      umka_fn1 = "onDidChangeActiveEditor";
      umka_fn2 = "onDidChangeActive";
      break;
  }

  // 1. Umka runners
  // Check active runner first
  auto active_umka = g_call.active_runner.Lock();
  if (active_umka) {
    if (active_umka->HasEntry(umka_fn1)) {
      active_umka->CallEntryWithStrArgs(umka_fn1, {path});
    } else if (active_umka->HasEntry(umka_fn2)) {
      active_umka->CallEntryWithStrArgs(umka_fn2, {path});
    }
  }

  for (const auto &[name, weak_r] : g_plugin_umka_runners) {
    if (auto r = weak_r.Lock()) {
      if (r.get() == active_umka.get()) continue;
      if (r->HasEntry(umka_fn1)) {
        WeakRef<UmkaRunner> prev = g_call.active_runner;
        SetActiveRunner(r);
        r->CallEntryWithStrArgs(umka_fn1, {path});
        SetActiveRunner(prev);
      } else if (r->HasEntry(umka_fn2)) {
        WeakRef<UmkaRunner> prev = g_call.active_runner;
        SetActiveRunner(r);
        r->CallEntryWithStrArgs(umka_fn2, {path});
        SetActiveRunner(prev);
      }
    }
  }

  // 2. Lua runners
  auto active_lua = LuaHostApi::GetActiveRunner().Lock();
  if (active_lua) {
    active_lua->CallDocumentEvent((int)kind, path);
  }

  for (const auto &[name, weak_r] : g_plugin_lua_runners) {
    if (auto r = weak_r.Lock()) {
      if (r.get() == active_lua.get()) continue;
      WeakRef<LuaRunner> prev = LuaHostApi::GetActiveRunner();
      LuaHostApi::SetActiveRunner(r);
      r->CallDocumentEvent((int)kind, path);
      LuaHostApi::SetActiveRunner(prev);
    }
  }

  s_in_dispatch_event = false;
}

void DispatchKeyEvent(const std::string &key)
{
  auto active_lua = LuaHostApi::GetActiveRunner().Lock();
  if (active_lua) {
    active_lua->CallKeyEvent(key);
  }

  for (const auto &[name, weak_r] : g_plugin_lua_runners) {
    if (auto r = weak_r.Lock()) {
      if (r.get() == active_lua.get()) continue;
      WeakRef<LuaRunner> prev = LuaHostApi::GetActiveRunner();
      LuaHostApi::SetActiveRunner(r);
      r->CallKeyEvent(key);
      LuaHostApi::SetActiveRunner(prev);
    }
  }
}

int PushWidget(DeclarativeWidget widget) {
  g_call.widget_arena.push_back(std::move(widget));
  return (int)g_call.widget_arena.size() - 1;
}

bool ValidHandle(int handle) {
  return handle >= 0 && handle < (int)g_call.widget_arena.size();
}

DeclarativeWidget *GetWidget(int handle) {
  return ValidHandle(handle) ? &g_call.widget_arena[handle] : nullptr;
}

bool SetPanelRoot(int handle) {
  return SetRootOfCurrentPanel(handle);
}

bool SetPanelRootWidget(DeclarativeWidget widget) {
  if (g_call.current_panel.empty()) return false;
  WireClicks(widget, g_call.current_panel);
  g_call.panel_root = std::move(widget);
  g_call.have_panel_root = true;
  return true;
}

void SetActiveLuaPlugin(const std::string &plugin) {
  g_call.active_lua_plugin = plugin;
}

void SetCurrentPanel(const std::string &key) {
  g_call.current_panel = key;
  g_call.have_panel_root = false;
}

bool TakePanelRoot(DeclarativeWidget &out) {
  if (!g_call.have_panel_root) return false;
  out = std::move(g_call.panel_root);
  g_call.have_panel_root = false;
  return true;
}

std::vector<PanelEvent> TakePanelEvents() {
  std::vector<PanelEvent> events;
  events.swap(g_panel_events);
  return events;
}

void QueuePanelEvent(const std::string &panel, const std::string &id) {
  g_panel_events.push_back({panel, id});
}

static std::function<std::string(RedactorWindow *, const std::string &)> g_get_modal_text;

static std::function<bool(RedactorWindow *, const std::string &, const std::string &)> g_set_modal_text;

void SetPanelTextAccessors(
  std::function<std::string(const std::string &panel, const std::string &id)> get_text,
  std::function<bool(const std::string &panel, const std::string &id, const std::string &text)> set_text
) {
  g_call.get_panel_text = std::move(get_text);
  g_call.set_panel_text = std::move(set_text);
}

void SetOpenDiffFn(std::function<void(RedactorWindow *, std::string, std::string)> fn) {
  g_open_diff_fn = std::move(fn);
}

void SetModalTextAccessors(
  std::function<std::string(RedactorWindow *, const std::string &)> get_text,
  std::function<bool(RedactorWindow *, const std::string &, const std::string &)> set_text
) {
  g_get_modal_text = std::move(get_text);
  g_set_modal_text = std::move(set_text);
}

std::string GetDeclarativeInputText(const std::string &id) {
  if (!g_call.current_panel.empty() && g_call.get_panel_text) {
    return g_call.get_panel_text(g_call.current_panel, id);
  }
  RefCnt<UmkaRunner> runner = g_call.active_runner.Lock();
  const std::string &plugin = runner ? runner->plugin_name : g_call.active_lua_plugin;
  if (!plugin.empty() && g_call.get_panel_text) {
    std::string text = g_call.get_panel_text(plugin, id);
    if (!text.empty()) return text;
  }
  if (g_call.active_window && g_get_modal_text) {
    return g_get_modal_text(g_call.active_window, id);
  }
  return "";
}

bool SetDeclarativeInputText(const std::string &id, const std::string &text) {
  if (!g_call.current_panel.empty() && g_call.set_panel_text) {
    return g_call.set_panel_text(g_call.current_panel, id, text);
  }
  RefCnt<UmkaRunner> runner = g_call.active_runner.Lock();
  const std::string &plugin = runner ? runner->plugin_name : g_call.active_lua_plugin;
  if (!plugin.empty() && g_call.set_panel_text) {
    if (g_call.set_panel_text(plugin, id, text)) return true;
  }
  if (g_call.active_window && g_set_modal_text) {
    return g_set_modal_text(g_call.active_window, id, text);
  }
  return false;
}

} // namespace ScriptHost

ScriptHost::CallState ScriptHost::SwapCallState(CallState next)
{
  CallState previous = std::move(g_call);
  g_call = std::move(next);
  return previous;
}
