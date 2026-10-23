#include "EditorConfig.hpp"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <sstream>
#include <vector>

// ------------------------------------------------------------ glob

// Every spelling of `pattern` without {..} choices: "a{b,c}" gives "ab" and
// "ac"; "{1..3}" gives 1, 2, 3; a brace pair with a single choice stays
// literal, as an unmatched one does.
static void _EcExpandBraces(const std::string &pattern, std::vector<std::string> &out, int depth = 0)
{
  size_t open = std::string::npos;
  for (size_t i = 0; i < pattern.size(); i++) {
    if (pattern[i] == '\\') { i++; continue; }
    if (pattern[i] == '{') { open = i; break; }
  }
  if (open == std::string::npos || depth > 8) { out.push_back(pattern); return; }

  // The matching close, and the top-level commas between.
  size_t close = std::string::npos;
  int nesting = 0;
  std::vector<size_t> commas;
  for (size_t i = open; i < pattern.size(); i++) {
    if (pattern[i] == '\\') { i++; continue; }
    if (pattern[i] == '{') nesting++;
    else if (pattern[i] == '}') { if (--nesting == 0) { close = i; break; } }
    else if (pattern[i] == ',' && nesting == 1) commas.push_back(i);
  }
  if (close == std::string::npos) { out.push_back(pattern); return; }

  std::string head = pattern.substr(0, open), tail = pattern.substr(close + 1);
  std::string body = pattern.substr(open + 1, close - open - 1);

  std::vector<std::string> choices;
  size_t dots = body.find("..");
  bool range = false;
  if (commas.empty() && dots != std::string::npos) {
    std::string a = body.substr(0, dots), b = body.substr(dots + 2);
    auto number = [](const std::string &t, int &v) {
      if (t.empty() || t.size() > 6) return false;
      size_t k = t[0] == '-' ? 1 : 0;
      if (k == t.size()) return false;
      for (size_t i = k; i < t.size(); i++) if (!std::isdigit((unsigned char)t[i])) return false;
      v = std::stoi(t);
      return true;
    };
    int lo = 0, hi = 0;
    if (number(a, lo) && number(b, hi) && std::abs(hi - lo) <= 1000) {
      for (int v = std::min(lo, hi); v <= std::max(lo, hi); v++) choices.push_back(std::to_string(v));
      range = true;
    }
  }
  if (!range) {
    if (commas.empty()) {
      // Not a choice: the braces are text. Expand what follows them.
      std::vector<std::string> rest;
      _EcExpandBraces(tail, rest, depth + 1);
      for (const std::string &r : rest) out.push_back(head + "{" + body + "}" + r);
      return;
    }
    size_t start = open + 1;
    for (size_t comma : commas) { choices.push_back(pattern.substr(start, comma - start)); start = comma + 1; }
    choices.push_back(pattern.substr(start, close - start));
  }
  for (const std::string &choice : choices) _EcExpandBraces(head + choice + tail, out, depth + 1);
}

static bool _EcMatch(std::string_view pat, size_t p, std::string_view str, size_t s)
{
  while (p < pat.size()) {
    char c = pat[p];
    if (c == '*') {
      if (p + 1 < pat.size() && pat[p + 1] == '*') {
        // ** takes anything, directories too; "**/" may also be nothing at all.
        if (p + 2 < pat.size() && pat[p + 2] == '/' && _EcMatch(pat, p + 3, str, s)) return true;
        for (size_t i = s; i <= str.size(); i++) if (_EcMatch(pat, p + 2, str, i)) return true;
        return false;
      }
      for (size_t i = s;; i++) {
        if (_EcMatch(pat, p + 1, str, i)) return true;
        if (i >= str.size() || str[i] == '/') return false;
      }
    }
    if (s >= str.size() && c != '*') return false;
    if (c == '?') {
      if (str[s] == '/') return false;
      p++; s++;
    } else if (c == '[') {
      size_t close = pat.find(']', p + 2);
      if (close == std::string_view::npos) {  // no end: a plain '['
        if (str[s] != '[') return false;
        p++; s++;
        continue;
      }
      bool negate = p + 1 < pat.size() && (pat[p + 1] == '!' || pat[p + 1] == '^');
      bool hit = false;
      for (size_t i = p + 1 + (negate ? 1 : 0); i < close; i++) {
        if (i + 2 < close && pat[i + 1] == '-') { hit |= str[s] >= pat[i] && str[s] <= pat[i + 2]; i += 2; }
        else hit |= str[s] == pat[i];
      }
      if (hit == negate || str[s] == '/') return false;
      p = close + 1; s++;
    } else {
      if (c == '\\' && p + 1 < pat.size()) { p++; c = pat[p]; }
      if (str[s] != c) return false;
      p++; s++;
    }
  }
  return s == str.size();
}

bool EditorConfigGlobMatch(std::string_view glob, std::string_view relative_path)
{
  std::string pattern(glob);
  std::string_view target = relative_path;
  if (pattern.find('/') == std::string::npos) {
    size_t slash = target.rfind('/');
    if (slash != std::string_view::npos) target = target.substr(slash + 1);
  } else if (pattern[0] == '/') {
    pattern.erase(0, 1);
  }
  std::vector<std::string> spellings;
  _EcExpandBraces(pattern, spellings);
  for (const std::string &spelling : spellings) {
    if (_EcMatch(spelling, 0, target, 0)) return true;
  }
  return false;
}

// ------------------------------------------------------------ text

static std::string _EcLower(std::string_view text)
{
  std::string out(text);
  for (char &c : out) c = (char)std::tolower((unsigned char)c);
  return out;
}

static std::string_view _EcTrim(std::string_view text)
{
  while (!text.empty() && std::isspace((unsigned char)text.front())) text.remove_prefix(1);
  while (!text.empty() && std::isspace((unsigned char)text.back())) text.remove_suffix(1);
  return text;
}

static void _EcSet(EditorConfigProps &props, const std::string &key, const std::string &value)
{
  bool unset = value == "unset";
  auto number = [&](std::optional<int> &target) {
    if (unset) { target.reset(); return; }
    if (value.empty() || value.size() > 3 || !std::all_of(value.begin(), value.end(), [](char c) { return std::isdigit((unsigned char)c); })) return;
    int v = std::stoi(value);
    if (v >= 1) target = v;
  };
  auto flag = [&](std::optional<bool> &target) {
    if (unset) target.reset();
    else if (value == "true") target = true;
    else if (value == "false") target = false;
  };
  if (key == "indent_style") {
    if (unset) props.indent_tabs.reset();
    else if (value == "tab") props.indent_tabs = true;
    else if (value == "space") props.indent_tabs = false;
  } else if (key == "indent_size") {
    if (value == "tab") props.indent_size = 0;
    else number(props.indent_size);
  } else if (key == "tab_width") {
    number(props.tab_width);
  } else if (key == "end_of_line") {
    if (unset) props.end_of_line.reset();
    else if (value == "lf" || value == "crlf" || value == "cr") props.end_of_line = value;
  } else if (key == "trim_trailing_whitespace") {
    flag(props.trim_trailing_whitespace);
  } else if (key == "insert_final_newline") {
    flag(props.insert_final_newline);
  }
}

void ApplyEditorConfigText(EditorConfigProps &props, std::string_view text, std::string_view relative_path, bool &root)
{
  root = false;
  bool in_section = false, applies = false;
  std::istringstream lines{std::string(text)};
  std::string raw;
  while (std::getline(lines, raw)) {
    std::string_view line = _EcTrim(raw);
    if (line.empty() || line[0] == '#' || line[0] == ';') continue;
    if (line[0] == '[') {
      size_t close = line.rfind(']');
      if (close == std::string_view::npos) { in_section = true; applies = false; continue; }
      in_section = true;
      applies = EditorConfigGlobMatch(line.substr(1, close - 1), relative_path);
      continue;
    }
    size_t eq = line.find('=');
    if (eq == std::string_view::npos) continue;
    std::string key = _EcLower(_EcTrim(line.substr(0, eq)));
    std::string value = _EcLower(_EcTrim(line.substr(eq + 1)));
    if (!in_section) {
      if (key == "root") root = value == "true";
      continue;
    }
    if (applies) _EcSet(props, key, value);
  }
}

// ------------------------------------------------------------ files

EditorConfigProps EditorConfigFor(const std::filesystem::path &file)
{
  namespace fs = std::filesystem;
  struct Level { fs::path dir; std::string text; };
  std::vector<Level> levels;  // nearest first

  std::error_code ec;
  fs::path path = fs::absolute(file, ec).lexically_normal();
  if (ec) return {};
  for (fs::path dir = path.parent_path();; dir = dir.parent_path()) {
    fs::path candidate = dir / ".editorconfig";
    if (fs::is_regular_file(candidate, ec)) {
      std::ifstream in(candidate, std::ios::binary);
      std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
      EditorConfigProps unused;
      bool root = false;
      ApplyEditorConfigText(unused, text, "", root);
      levels.push_back({dir, std::move(text)});
      if (root) break;
    }
    if (dir == dir.parent_path()) break;
  }

  // The topmost file first, so the nearest has the last word.
  EditorConfigProps props;
  for (auto it = levels.rbegin(); it != levels.rend(); ++it) {
    std::string relative = path.lexically_relative(it->dir).generic_string();
    bool root = false;
    ApplyEditorConfigText(props, it->text, relative, root);
  }
  return props;
}
