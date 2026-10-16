#include "ClaudeCodeConfig.hpp"
#include "Basics/FS.hpp"
#include "cJSON.h"
#include <algorithm>
#include <filesystem>

static const char *const _DOT = " \xC2\xB7 "; // ·

static std::string _Trim(const std::string &s)
{
  size_t a = s.find_first_not_of(" \t\r");
  if (a == std::string::npos) return "";
  return s.substr(a, s.find_last_not_of(" \t\r") + 1 - a);
}

static std::string _Unquote(const std::string &s)
{
  if (s.size() >= 2 && (s.front() == '"' || s.front() == '\'') && s.back() == s.front()) {
    std::string out;
    for (size_t i = 1; i + 1 < s.size(); i++) {
      if (s[i] == '\\' && s.front() == '"' && i + 2 < s.size()) {
        char c = s[++i];
        out += c == 'n' ? ' ' : c;
      } else {
        out += s[i];
      }
    }
    return out;
  }
  return s;
}

auto ParseClaudeFrontmatter(const std::string &text) -> ClaudeFrontmatter
{
  ClaudeFrontmatter fm;
  std::vector<std::string> lines;
  size_t pos = 0;
  while (pos <= text.size()) {
    size_t eol = text.find('\n', pos);
    if (eol == std::string::npos) eol = text.size();
    lines.push_back(text.substr(pos, eol - pos));
    pos = eol + 1;
  }
  if (lines.empty() || _Trim(lines[0]) != "---") return fm;
  for (size_t i = 1; i < lines.size(); i++) {
    const std::string &line = lines[i];
    if (_Trim(line) == "---") break;
    size_t colon = line.find(':');
    if (colon == std::string::npos || line.empty() || line[0] == ' ' || line[0] == '\t' || line[0] == '#') continue;
    std::string key = _Trim(line.substr(0, colon));
    if (key != "name" && key != "description") continue;
    std::string value = _Trim(line.substr(colon + 1));
    if (value.empty() || value[0] == '>' || value[0] == '|') {
      // Block scalar or plain multi-line: the following indented lines, joined.
      value.clear();
      while (i + 1 < lines.size() && (lines[i + 1].empty() || lines[i + 1][0] == ' ' || lines[i + 1][0] == '\t')) {
        std::string part = _Trim(lines[++i]);
        if (part.empty()) continue;
        if (!value.empty()) value += ' ';
        value += part;
      }
    } else {
      value = _Unquote(value);
    }
    (key == "name" ? fm.name : fm.description) = value;
  }
  return fm;
}

// 0-based line of the first `"key"` in the text (starting at `from`), 0 if not found.
static int _LineOfKey(const std::string &text, const std::string &key, size_t from = 0)
{
  size_t at = text.find("\"" + key + "\"", from);
  if (at == std::string::npos && from > 0) at = text.find("\"" + key + "\"");
  if (at == std::string::npos) return 0;
  return (int)std::count(text.begin(), text.begin() + at, '\n');
}

static void _ScanHooks(const std::string &path, const char *source, std::vector<ClaudeConfigEntry> &out)
{
  auto text = FS::ReadRawFileString(path);
  if (!text) return;
  cJSON *root = cJSON_Parse(text->c_str());
  cJSON *hooks = root ? cJSON_GetObjectItemCaseSensitive(root, "hooks") : nullptr;
  cJSON *event;
  cJSON_ArrayForEach(event, hooks) {
    if (!event->string || !cJSON_IsArray(event)) continue;
    int line = _LineOfKey(*text, event->string);
    cJSON *group;
    cJSON_ArrayForEach(group, event) {
      cJSON *matcher = cJSON_GetObjectItemCaseSensitive(group, "matcher");
      std::string matcher_text = cJSON_IsString(matcher) && matcher->valuestring[0] ? matcher->valuestring : "*";
      cJSON *list = cJSON_GetObjectItemCaseSensitive(group, "hooks");
      cJSON *hook;
      cJSON_ArrayForEach(hook, list) {
        cJSON *command = cJSON_GetObjectItemCaseSensitive(hook, "command");
        cJSON *url = cJSON_GetObjectItemCaseSensitive(hook, "url");
        cJSON *prompt = cJSON_GetObjectItemCaseSensitive(hook, "prompt");
        std::string what;
        if (cJSON_IsString(command)) what = command->valuestring;
        else if (cJSON_IsString(url)) what = url->valuestring;
        else if (cJSON_IsString(prompt)) what = prompt->valuestring;
        else continue;
        std::replace(what.begin(), what.end(), '\n', ' ');
        out.push_back({ClaudeConfigEntry::Kind::HOOK, std::string(event->string) + _DOT + matcher_text + _DOT + what,
                       source, path, line});
      }
    }
  }
  cJSON_Delete(root);
}

static void _ScanMcpServers(const std::string &path, const char *source, std::vector<ClaudeConfigEntry> &out)
{
  auto text = FS::ReadRawFileString(path);
  if (!text) return;
  cJSON *root = cJSON_Parse(text->c_str());
  if (!root) return;
  cJSON *servers = cJSON_GetObjectItemCaseSensitive(root, "mcpServers");
  if (!servers) {
    cJSON *mcp = cJSON_GetObjectItemCaseSensitive(root, "mcp");
    if (mcp) servers = cJSON_GetObjectItemCaseSensitive(mcp, "servers");
  }
  if (servers && cJSON_IsObject(servers)) {
    size_t search_pos = text->find("\"mcpServers\"");
    if (search_pos == std::string::npos) search_pos = text->find("\"servers\"");
    if (search_pos == std::string::npos) search_pos = 0;

    cJSON *server;
    cJSON_ArrayForEach(server, servers) {
      if (!server->string) continue;
      std::string name = server->string;
      size_t key_at = text->find("\"" + name + "\"", search_pos);
      int line = 0;
      if (key_at != std::string::npos) {
        line = (int)std::count(text->begin(), text->begin() + key_at, '\n');
        search_pos = key_at + name.size() + 2;
      } else {
        line = _LineOfKey(*text, name);
      }

      std::string what;
      cJSON *cmd = cJSON_GetObjectItemCaseSensitive(server, "command");
      cJSON *args = cJSON_GetObjectItemCaseSensitive(server, "args");
      cJSON *url = cJSON_GetObjectItemCaseSensitive(server, "url");
      if (cJSON_IsString(cmd) && cmd->valuestring && cmd->valuestring[0]) {
        what = cmd->valuestring;
        if (cJSON_IsArray(args)) {
          cJSON *arg;
          cJSON_ArrayForEach(arg, args) {
            if (cJSON_IsString(arg) && arg->valuestring) {
              if (!what.empty()) what += ' ';
              what += arg->valuestring;
            }
          }
        }
      } else if (cJSON_IsString(url) && url->valuestring && url->valuestring[0]) {
        what = url->valuestring;
      }
      if (what.empty()) continue;
      std::replace(what.begin(), what.end(), '\n', ' ');
      out.push_back({ClaudeConfigEntry::Kind::MCP, name + _DOT + what, source, path, line});
    }
  }
  cJSON_Delete(root);
}

static std::string _Row(const ClaudeFrontmatter &fm, const std::string &fallback_name)
{
  std::string row = fm.name.empty() ? fallback_name : fm.name;
  if (!fm.description.empty()) row += _DOT + fm.description;
  return row;
}

static void _ScanSkills(const std::string &dir, const char *source, std::vector<ClaudeConfigEntry> &out)
{
  std::error_code ec;
  std::vector<std::filesystem::path> folders;
  for (const auto &entry : std::filesystem::directory_iterator(dir, ec)) {
    if (entry.is_directory(ec)) folders.push_back(entry.path());
  }
  std::sort(folders.begin(), folders.end());
  for (const auto &folder : folders) {
    std::string file = (folder / "SKILL.md").string();
    auto text = FS::ReadRawFileString(file);
    if (!text) continue;
    out.push_back({ClaudeConfigEntry::Kind::SKILL, _Row(ParseClaudeFrontmatter(*text), folder.filename().string()),
                   source, file, 0});
  }
}

static void _ScanAgents(const std::string &dir, const char *source, std::vector<ClaudeConfigEntry> &out)
{
  std::error_code ec;
  std::vector<std::filesystem::path> files;
  for (const auto &entry : std::filesystem::recursive_directory_iterator(dir, ec)) {
    if (entry.is_regular_file(ec) && entry.path().extension() == ".md") files.push_back(entry.path());
  }
  std::sort(files.begin(), files.end());
  for (const auto &file : files) {
    auto text = FS::ReadRawFileString(file.string());
    if (!text) continue;
    out.push_back({ClaudeConfigEntry::Kind::AGENT, _Row(ParseClaudeFrontmatter(*text), file.stem().string()),
                   source, file.string(), 0});
  }
}

auto ScanClaudeConfig(const std::string &home, const std::string &cwd) -> std::vector<ClaudeConfigEntry>
{
  struct Scope { const char *source; std::string base; };
  std::vector<Scope> scopes;
  if (!home.empty()) scopes.push_back({"user", home + "/.claude"});
  if (!cwd.empty()) scopes.push_back({"project", cwd + "/.claude"});
  std::vector<ClaudeConfigEntry> out;
  for (const Scope &scope : scopes) {
    _ScanHooks(scope.base + "/settings.json", scope.source, out);
    if (std::string(scope.source) == "project") _ScanHooks(scope.base + "/settings.local.json", "local", out);
  }
  for (const Scope &scope : scopes) _ScanSkills(scope.base + "/skills", scope.source, out);
  for (const Scope &scope : scopes) _ScanAgents(scope.base + "/agents", scope.source, out);
  if (!home.empty()) {
    _ScanMcpServers(home + "/.mcp.json", "user", out);
    _ScanMcpServers(home + "/.claude.json", "user", out);
    _ScanMcpServers(home + "/.claude/settings.json", "user", out);
  }
  if (!cwd.empty()) {
    _ScanMcpServers(cwd + "/.mcp.json", "project", out);
    _ScanMcpServers(cwd + "/.claude/settings.json", "project", out);
    _ScanMcpServers(cwd + "/.claude/settings.local.json", "local", out);
  }
  return out;
}
