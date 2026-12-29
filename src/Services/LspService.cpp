#include "LspService.hpp"
#include "Services/RemoteClient.hpp"
#include "Doctor/Doctor.hpp"
#include "SDL3/SDL_timer.h"
#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <system_error>
#include <unordered_map>

namespace {

// Built-in servers: the first of `commands` that is installed is the one used.
struct BuiltinServer
{
  const char *name;
  std::vector<const char *> extensions;
  std::vector<std::vector<const char *>> commands;
  std::vector<const char *> root_markers;
};

const std::vector<BuiltinServer> &_Builtins()
{
  static const std::vector<BuiltinServer> builtins = {
    {"clangd", {".c", ".h", ".cpp", ".hpp", ".cc", ".hh", ".cxx", ".hxx"},
      {{"clangd"}},
      {"compile_commands.json", "compile_flags.txt", ".clangd", ".git"}},
    {"typescript", {".ts", ".tsx", ".js", ".jsx", ".mts", ".cts", ".mjs", ".cjs"},
      {{"vtsls", "--stdio"}, {"typescript-language-server", "--stdio"}},
      {"tsconfig.json", "jsconfig.json", "package.json", ".git"}},
    {"python", {".py", ".pyi"},
      {{"pyright-langserver", "--stdio"}, {"basedpyright-langserver", "--stdio"}, {"pylsp"}, {"jedi-language-server"}},
      {"pyproject.toml", "setup.py", "setup.cfg", "pyrightconfig.json", "requirements.txt", ".git"}},
    {"rust-analyzer", {".rs"},
      {{"rust-analyzer"}},
      {"Cargo.toml", ".git"}},
    {"gopls", {".go"},
      {{"gopls"}},
      {"go.work", "go.mod", ".git"}},
    {"bash", {".sh", ".bash"},
      {{"bash-language-server", "start"}},
      {".git"}},
    {"css", {".css", ".scss", ".less"},
      {{"vscode-css-language-server", "--stdio"}},
      {"package.json", ".git"}},
    {"html", {".html", ".htm"},
      {{"vscode-html-language-server", "--stdio"}},
      {"package.json", ".git"}},
    {"json", {".json", ".jsonc"},
      {{"vscode-json-language-server", "--stdio"}},
      {"package.json", ".git"}},
    {"taplo", {".toml"},
      {{"taplo", "lsp", "stdio"}},
      {".git"}},
    {"php", {".php"},
      {{"intelephense", "--stdio"}, {"phpactor", "language-server"}},
      {"composer.json", ".git"}},
    {"lua", {".lua"},
      {{"lua-language-server"}},
      {".luarc.json", ".git"}},
    {"zls", {".zig"},
      {{"zls"}},
      {"build.zig", ".git"}},
  };
  return builtins;
}

auto _Key(const std::string &name, const std::string &root) -> std::string
{
  return name + "\n" + root;
}

// npm installs servers on Windows as .cmd shims, which only cmd.exe runs.
auto _CommandLine(const std::string &resolved, const std::vector<std::string> &args) -> std::vector<std::string>
{
  std::vector<std::string> out;
  std::string lower = resolved;
  for (char &c : lower) c = (char)std::tolower((unsigned char)c);
  if (lower.ends_with(".cmd") || lower.ends_with(".bat")) {
    out = {"cmd", "/C"};
  }
  out.push_back(resolved);
  out.insert(out.end(), args.begin() + 1, args.end());
  return out;
}

} // namespace

auto LspLanguageId(std::string_view extension) -> std::string
{
  static const std::unordered_map<std::string, std::string> ids = {
    {".c", "c"}, {".h", "cpp"}, {".cpp", "cpp"}, {".hpp", "cpp"}, {".cc", "cpp"}, {".hh", "cpp"},
    {".cxx", "cpp"}, {".hxx", "cpp"},
    {".ts", "typescript"}, {".mts", "typescript"}, {".cts", "typescript"}, {".tsx", "typescriptreact"},
    {".js", "javascript"}, {".mjs", "javascript"}, {".cjs", "javascript"}, {".jsx", "javascriptreact"},
    {".py", "python"}, {".pyi", "python"}, {".rs", "rust"}, {".go", "go"},
    {".sh", "shellscript"}, {".bash", "shellscript"},
    {".css", "css"}, {".scss", "scss"}, {".less", "less"}, {".html", "html"}, {".htm", "html"},
    {".json", "json"}, {".jsonc", "jsonc"}, {".toml", "toml"}, {".php", "php"}, {".lua", "lua"},
    {".zig", "zig"}, {".java", "java"}, {".rb", "ruby"}, {".cs", "csharp"}, {".kt", "kotlin"},
    {".swift", "swift"}, {".md", "markdown"}, {".yaml", "yaml"}, {".yml", "yaml"}, {".sql", "sql"},
  };
  auto it = ids.find(std::string(extension));
  return it == ids.end() ? "" : it->second;
}

auto LspFindRoot(std::string_view path, const std::vector<std::string> &markers,
                 const std::function<bool(const std::string &)> &exists) -> std::string
{
  namespace fs = std::filesystem;
  if (markers.empty()) return "";
  fs::path dir = fs::path(path).parent_path();
  // Folder by folder up from the file, every marker in each: the nearest
  // folder with any of them is the root.
  while (!dir.empty()) {
    for (const std::string &marker : markers) {
      if (exists((dir / marker).string())) return dir.string();
    }
    fs::path parent = dir.parent_path();
    if (parent == dir) break;
    dir = parent;
  }
  return "";
}

auto LspFindExecutable(std::string_view program) -> std::string
{
  namespace fs = std::filesystem;
  std::error_code ec;
  if (program.find('/') != std::string_view::npos || program.find('\\') != std::string_view::npos) {
    return fs::exists(program, ec) ? std::string(program) : "";
  }
  const char *path_env = std::getenv("PATH");
  if (!path_env) return "";
#ifdef _WIN32
  const char sep = ';';
  std::vector<std::string> suffixes = {"", ".exe", ".cmd", ".bat"};
#else
  const char sep = ':';
  std::vector<std::string> suffixes = {""};
#endif
  std::string_view dirs(path_env);
  while (!dirs.empty()) {
    size_t end = dirs.find(sep);
    std::string_view dir = dirs.substr(0, end);
    dirs = end == std::string_view::npos ? std::string_view() : dirs.substr(end + 1);
    if (dir.empty()) continue;
    for (const std::string &suffix : suffixes) {
      fs::path candidate = fs::path(dir) / (std::string(program) + suffix);
      if (fs::is_regular_file(candidate, ec)) return candidate.string();
    }
  }
  return "";
}

auto LspLaunches(const std::vector<LspServerConfig> &config,
                 const std::function<std::string(std::string_view)> &find) -> std::vector<LspLaunch>
{
  auto configured = [&](std::string_view name) -> const LspServerConfig * {
    for (const LspServerConfig &server : config) {
      if (server.name == name) return &server;
    }
    return nullptr;
  };
  auto lang_ids = [](const std::vector<std::string> &extensions, const std::string &language_id) {
    std::unordered_map<std::string, std::string> ids;
    for (const std::string &ext : extensions) {
      ids[ext] = !language_id.empty() ? language_id : LspLanguageId(ext);
    }
    return ids;
  };

  std::vector<LspLaunch> user, builtin;
  for (const BuiltinServer &server : _Builtins()) {
    const LspServerConfig *changes = configured(server.name);
    if (changes && !changes->enabled) continue;

    LspLaunch launch;
    launch.name = server.name;
    std::vector<std::string> extensions(server.extensions.begin(), server.extensions.end());
    if (changes && !changes->extensions.empty()) extensions = changes->extensions;
    launch.lang_ids = lang_ids(extensions, changes ? changes->language_id : "");
    launch.root_markers.assign(server.root_markers.begin(), server.root_markers.end());
    if (changes && !changes->root_markers.empty()) launch.root_markers = changes->root_markers;
    if (changes) launch.format_on_save = changes->format_on_save;

    if (changes && !changes->command.empty()) {
      launch.args = RefCnt<std::vector<std::string>>::Make(changes->command);
    } else {
      for (const auto &command : server.commands) {
        std::string resolved = find(command[0]);
        if (resolved.empty()) continue;
        launch.args = RefCnt<std::vector<std::string>>::Make(_CommandLine(resolved, std::vector<std::string>(command.begin(), command.end())));
        break;
      }
    }
    if (!launch.args || launch.args->empty()) continue; // not installed
    (changes ? user : builtin).push_back(std::move(launch));
  }

  for (const LspServerConfig &server : config) {
    bool is_builtin = false;
    for (const BuiltinServer &b : _Builtins()) is_builtin |= server.name == b.name;
    if (is_builtin || !server.enabled || server.command.empty() || server.extensions.empty()) continue;
    LspLaunch launch;
    launch.name = server.name;
    launch.args = RefCnt<std::vector<std::string>>::Make(server.command);
    launch.lang_ids = lang_ids(server.extensions, server.language_id);
    launch.root_markers = server.root_markers.empty() ? std::vector<std::string>{".git"} : server.root_markers;
    launch.format_on_save = server.format_on_save;
    user.push_back(std::move(launch));
  }

  user.insert(user.end(), std::make_move_iterator(builtin.begin()), std::make_move_iterator(builtin.end()));
  for (LspLaunch &launch : user) {
    // The program, past a "cmd /C" (Windows .cmd shims) and without its folder or ".exe".
    size_t program = launch.args && launch.args->size() > 2 && (*launch.args)[0] == "cmd" && (*launch.args)[1] == "/C" ? 2 : 0;
    launch.label = launch.args && !launch.args->empty()
        ? std::filesystem::path((*launch.args)[program]).stem().string()
        : "";
  }
  return user;
}

auto DefaultLspLaunches() -> std::vector<LspLaunch>
{
  return LspLaunches({});
}

auto LspService::GetLaunch(const std::string &path) const -> const LspLaunch*
{
  std::string ext = std::filesystem::path(path).extension().string();
  if (ext.empty()) return nullptr;
  for (const LspLaunch &launch : this->_launch) {
    if (launch.lang_ids.contains(ext)) return &launch;
  }
  return nullptr;
}

auto LspService::FormatOnSave(const std::string &path) const -> bool
{
  const LspLaunch *launch = this->GetLaunch(path);
  if (!launch) return false;
  return launch->format_on_save.value_or(this->format_on_save);
}

auto LspService::GetClient(const std::string &path) -> LspClient*
{
  if (this->remote_client && this->remote_client->IsConnected()) {
    std::string key = "remote\n" + path;
    auto it = this->_clients.find(key);
    if (it == this->_clients.end()) {
      auto client = Box<LspClient>::Make(RefCnt<std::vector<std::string>>{}, "");
      client->name = "remote-lsp";
      client->apply_edit = [this](const LspWorkspaceEdit &edit) { return this->apply_edit && this->apply_edit(edit); };
      it = this->_clients.emplace(key, std::move(client)).first;
    }
    // Also after the bridges went away with a previous connection.
    if (!this->_bridges.contains(key)) {
      this->_bridges.emplace(key, Box<RemoteLspBridge>::Make(it->second.get(), this->remote_client, path));
    }
    return it->second.get();
  }

  auto cached = this->_client_keys.find(path);
  if (cached == this->_client_keys.end()) {
    ClientKey entry;
    if (const LspLaunch *launch = this->GetLaunch(path)) {
      std::error_code ec;
      std::string absolute = std::filesystem::absolute(path, ec).lexically_normal().string();
      std::string root = LspFindRoot(ec ? path : absolute, launch->root_markers, [](const std::string &p) {
        std::error_code exists_ec;
        return std::filesystem::exists(p, exists_ec);
      });
      entry.key = _Key(launch->name, root);
      entry.language_id = launch->lang_ids.at(std::filesystem::path(path).extension().string());
      if (!this->_clients.contains(entry.key)) {
        auto client = Box<LspClient>::Make(launch->args, root);
        client->name = launch->label.empty() ? launch->name : launch->label;
        client->apply_edit = [this](const LspWorkspaceEdit &edit) { return this->apply_edit && this->apply_edit(edit); };
        this->_clients.emplace(entry.key, std::move(client));
      }
    }
    cached = this->_client_keys.emplace(path, std::move(entry)).first;
  }
  if (cached->second.key.empty()) return nullptr;
  auto it = this->_clients.find(cached->second.key);
  if (it == this->_clients.end()) return nullptr;
  if (!this->_Revive(it->first, *it->second, true)) return nullptr;
  it->second->language_id = cached->second.language_id;
  return it->second.get();
}

void LspService::SetRemoteClient(RemoteClient *client)
{
  // The bridges use the old client (to say goodbye to its server): they go
  // first, while it's still alive.
  if (client != this->remote_client) this->_bridges.clear();
  this->remote_client = client;
}

auto LspService::Update() -> bool
{
  bool did_work = false;
  for (auto &pair : _clients) {
    if (pair.second->Update()) did_work = true;
    this->_Revive(pair.first, *pair.second, false);
  }
  return did_work;
}

auto LspService::_Now() const -> U64
{
  return this->clock ? this->clock() : (U64)SDL_GetTicks();
}

auto LspService::_Revive(const std::string &key, LspClient &client, bool in_use) -> bool
{
  if (client.state != LspState::EXITED) return true;
  Restarts &restarts = this->_restarts[key];
  if (restarts.gave_up) return false;
  U64 now = this->_Now();
  if (restarts.due == 0) {
    // Just exited: its restart is planned, or it has had enough of them.
    std::erase_if(restarts.times, [now](U64 at) { return at + RESTART_WINDOW_MS <= now; });
    if (restarts.times.size() >= RESTART_MAX) {
      restarts.gave_up = true;
      std::string text = client.status + ", after " + std::to_string(RESTART_MAX) +
                         " restarts in a few minutes; not restarting it again";
      Doctor::At("LSP").Error("LSP: %s", text.c_str());
      if (this->on_notice) this->on_notice(text, true);
      return false;
    }
    restarts.due = now + (RESTART_DELAY_MS << restarts.times.size());
    std::string text = client.status + (client.json_rpc.shared->is_command_valid ? "; restarting it" : "; trying again");
    Doctor::At("LSP").Warning("LSP: %s", text.c_str());
    if (this->on_notice) this->on_notice(text, false);
  }
  if (now < restarts.due || (!in_use && client.texts.empty())) return true;
  restarts.due = 0;
  restarts.times.push_back(now);
  this->_Restart(client);
  return true;
}

auto LspService::_Restart(LspClient &client) -> void
{
  client.Update(); // every pending request has had its answer (a failure)

  // A new client in the old one's place: editors, RedactorServer's sessions
  // and the remote bridges hold its address.
  LspClient fresh(client.json_rpc.shared->args, client.root);
  fresh.name = client.name;
  fresh.apply_edit = std::move(client.apply_edit);
  fresh.json_rpc.raw_tap = std::move(client.json_rpc.raw_tap);
  fresh.progress_ended = client.progress_ended; // counted on by whoever waits for work to end
  std::unordered_map<std::string, std::vector<std::string>> texts = std::move(client.texts);
  std::string language_id = client.language_id;
  client = std::move(fresh);
  Doctor::At("LSP").Info("LSP: restarted %s, reopening %zu documents", client.name.c_str(), texts.size());

  // The new server knows nothing of the documents open on the old one: they
  // open again, with the text the old one had, which is the editors' (every
  // edit since was sent to it as well).
  for (const auto &[uri, lines] : texts) {
    std::string text;
    for (UZ i = 0; i < lines.size(); i++) {
      if (i > 0) text += '\n';
      text += lines[i];
    }
    std::string path = UriToPath(uri);
    client.language_id = language_id;
    if (const LspLaunch *launch = this->GetLaunch(path)) {
      auto id = launch->lang_ids.find(std::filesystem::path(path).extension().string());
      if (id != launch->lang_ids.end()) client.language_id = id->second;
    }
    client.SendOpenFile({.path = path, .file = text});
  }
  client.language_id = language_id;
}
