// The modules under src/ form layers: a file may include headers from its own
// module or from lower layers, never from a higher one. Includes that break
// that today are listed below with why; the list may only shrink.
// A forward declaration (`struct RedactorWindow;`) gets past the include check
// while still depending on a higher layer, so those are checked the same way.
#include "test_common.hpp"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <regex>
#include <set>
#include <string>
#include <vector>

namespace {

namespace fs = std::filesystem;

// Lowest first. Modules on the same layer may include each other.
const std::map<std::string, int> kLayers = {
  {"Basics", 0}, {"Doctor", 0},
  {"Gfx", 1}, {"LSP", 1}, {"Rpc", 1}, {"Live", 1},
  {"Acp", 2}, {"DAP", 2}, {"UI", 2}, {"Services", 2},
  {"TextEngine", 3}, {"Ext", 3},
  {"Terminal", 4}, {"A11y", 4},  // A11y reads the UI and editors; the window drives it
  {"Redactor", 5},
  {"Boot", 6},
};

// "src/<file> -> <included header>": known upward includes, to be removed.
const std::set<std::string> kAllowed = {};

// "src/<file> -> <Module>::<Type>": known forward declarations of a type that a
// higher layer defines, to be removed.
const std::set<std::string> kAllowedForward = {
  // Extension host APIs hand scripts the window they run in.
  "src/Ext/Extension.hpp -> Redactor::RedactorWindow",
  "src/Ext/LuaHostApi.hpp -> Redactor::RedactorWindow",
  "src/Ext/ScriptHost.hpp -> Redactor::RedactorWindow",
  // Commands get the window they act on.
  "src/Services/Command.hpp -> Redactor::RedactorWindow",
  // ... and CommandContext::Editor() returns the window's focused editor.
  "src/Services/Command.hpp -> TextEngine::Editor",
};

// Blanks out comments and the insides of string and char literals, keeping
// newlines, so a `struct X;` in a comment or string doesn't count and a "/*"
// inside a string doesn't swallow code.
std::string StripCommentsAndLiterals(const std::string &text)
{
  auto ident = [](char c) { return std::isalnum((unsigned char)c) || c == '_'; };
  std::string out;
  size_t i = 0, n = text.size();
  while (i < n) {
    char c = text[i], d = i + 1 < n ? text[i + 1] : '\0';
    if (c == '/' && d == '/') {
      while (i < n && text[i] != '\n') i++;
      continue;
    }
    if (c == '/' && d == '*') {
      i += 2;
      while (i < n && !(text[i] == '*' && i + 1 < n && text[i + 1] == '/')) {
        if (text[i] == '\n') out += '\n';
        i++;
      }
      i += 2;
      out += ' ';
      continue;
    }
    if (c == 'R' && d == '"' && (i == 0 || !ident(text[i - 1]))) {
      size_t open = text.find('(', i + 2);
      size_t end = std::string::npos;
      std::string delim;
      if (open != std::string::npos) {
        delim = text.substr(i + 2, open - (i + 2));
        end = text.find(")" + delim + "\"", open);
      }
      if (end == std::string::npos) end = n;
      out += "\"\"";
      out.append(std::count(text.begin() + i, text.begin() + end, '\n'), '\n');
      i = end + delim.size() + 2;
      continue;
    }
    // A ' after a letter or digit is a digit separator (1'000), not a char.
    if (c == '"' || (c == '\'' && (i == 0 || !ident(text[i - 1])))) {
      i++;
      while (i < n && text[i] != c && text[i] != '\n') {
        if (text[i] == '\\') i++;
        i++;
      }
      if (i < n && text[i] == c) i++;
      out += c;
      out += c;
      continue;
    }
    out += c;
    i++;
  }
  return out;
}

} // namespace

void test_module_layering()
{
  fs::path repo = fs::path(__FILE__).parent_path().parent_path();
  fs::path src = repo / "src";
  if (!fs::is_directory(src)) TestSkip("sources not found next to the test files");

  const std::regex include(R"(^\s*#\s*include\s*"([A-Za-z]+)/([^"]+)\")");
  std::set<std::string> upward;
  for (const auto &entry : fs::recursive_directory_iterator(src)) {
    std::string ext = entry.path().extension().string();
    if (!entry.is_regular_file() || (ext != ".cpp" && ext != ".hpp")) continue;
    std::string module = entry.path().lexically_relative(src).begin()->string();
    auto own = kLayers.find(module);
    if (own == kLayers.end()) {
      printf("src/%s isn't in kLayers: give it a layer\n", module.c_str());
      assert(false && "a module without a layer");
    }
    std::ifstream in(entry.path());
    std::string line;
    while (std::getline(in, line)) {
      std::smatch m;
      if (!std::regex_search(line, m, include)) continue;
      auto target = kLayers.find(m[1].str());
      if (target == kLayers.end() || target->second <= own->second) continue;
      upward.insert(entry.path().lexically_relative(repo).generic_string() + " -> " + m[1].str() + "/" + m[2].str());
    }
  }

  bool ok = true;
  for (const std::string &inc : upward) {
    if (!kAllowed.contains(inc)) {
      printf("includes a higher layer: %s\n", inc.c_str());
      ok = false;
    }
  }
  for (const std::string &inc : kAllowed) {
    if (!upward.contains(inc)) {
      printf("gone, so take it off kAllowed: %s\n", inc.c_str());
      ok = false;
    }
  }
  assert(ok && "see the includes printed above");
}
REGISTER_TEST(test_module_layering);

// An editor's buffer changes only through the editor (Insert, Remove,
// ApplyEditsAsOneStep, ...): that is what records the undo step, tells the
// language server and the parser, and marks the file changed. Outside
// TextEngine, nothing calls the buffer's own Insert/Remove. Justified
// exceptions go here as "src/<file>", with why.
void test_buffer_edits_go_through_the_editor()
{
  fs::path repo = fs::path(__FILE__).parent_path().parent_path();
  fs::path src = repo / "src";
  if (!fs::is_directory(src)) TestSkip("sources not found next to the test files");

  const std::set<std::string> allowed = {};
  const std::regex direct(R"(\bbuffer\s*(\.|->)\s*(Insert|Remove)\s*\()");
  std::set<std::string> found;
  for (const auto &entry : fs::recursive_directory_iterator(src)) {
    if (!entry.is_regular_file()) continue;
    std::string ext = entry.path().extension().string();
    if (ext != ".cpp" && ext != ".hpp") continue;
    std::string rel = fs::relative(entry.path(), repo).generic_string();
    if (rel.rfind("src/TextEngine/", 0) == 0) continue;
    std::ifstream in(entry.path());
    std::string line;
    int number = 0;
    while (std::getline(in, line)) {
      number++;
      if (std::regex_search(line, direct) && !allowed.count(rel)) {
        printf("  %s:%d edits a buffer directly: %s\n", rel.c_str(), number, line.c_str());
        found.insert(rel);
      }
    }
  }
  assert(found.empty());
}
REGISTER_TEST(test_buffer_edits_go_through_the_editor);

void test_module_layering_forward_declarations()
{
  fs::path repo = fs::path(__FILE__).parent_path().parent_path();
  fs::path src = repo / "src";
  if (!fs::is_directory(src)) TestSkip("sources not found next to the test files");

  // Definitions at column 0, so nested types (indented) don't count:
  // `struct X {`, `class X final : Base`, `enum class X : U8 {`, `struct X` with
  // the brace on the next line.
  const std::regex definition(R"(^(?:template\s*<[^>]*>\s*)?(?:struct|class|union|enum(?:\s+(?:class|struct))?)\s+([A-Za-z_]\w*)\s*(?:final\b\s*)?(?:\{|:(?!:)|$))");
  // `struct X;` anywhere a declaration can start, also `namespace a { class X; }`.
  const std::regex forward(R"((?:^|[{};])\s*(?:enum\s+)?(?:struct|class)\s+([A-Za-z_]\w*)\s*;)");

  struct File { std::string path, module; std::vector<std::string> lines; };
  std::vector<File> files;
  std::map<std::string, std::set<std::string>> definedIn;
  for (const auto &entry : fs::recursive_directory_iterator(src)) {
    std::string ext = entry.path().extension().string();
    if (!entry.is_regular_file() || (ext != ".cpp" && ext != ".hpp")) continue;
    File file;
    file.path = entry.path().lexically_relative(repo).generic_string();
    file.module = entry.path().lexically_relative(src).begin()->string();
    if (!kLayers.contains(file.module)) continue; // test_module_layering reports it
    std::ifstream in(entry.path(), std::ios::binary);
    std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    std::string stripped = StripCommentsAndLiterals(text);
    size_t start = 0;
    while (start <= stripped.size()) {
      size_t end = stripped.find('\n', start);
      if (end == std::string::npos) end = stripped.size();
      std::string line = stripped.substr(start, end - start);
      if (!line.empty() && line.back() == '\r') line.pop_back();
      std::smatch m;
      if (std::regex_search(line, m, definition)) definedIn[m[1].str()].insert(file.module);
      file.lines.push_back(std::move(line));
      start = end + 1;
    }
    files.push_back(std::move(file));
  }

  // A name defined in several modules counts as the lowest of them, so the
  // check never complains about a declaration it can't pin down.
  auto lowest = [&](const std::set<std::string> &modules) {
    std::string best;
    for (const std::string &mod : modules)
      if (best.empty() || kLayers.at(mod) < kLayers.at(best)) best = mod;
    return best;
  };

  std::set<std::string> upward;
  for (const File &file : files) {
    int own = kLayers.at(file.module);
    for (const std::string &line : file.lines) {
      for (std::sregex_iterator it(line.begin(), line.end(), forward), end; it != end; ++it) {
        std::string name = (*it)[1].str();
        auto def = definedIn.find(name);
        if (def == definedIn.end()) continue; // third party, e.g. cJSON, ix::WebSocket
        std::string module = lowest(def->second);
        if (kLayers.at(module) <= own) continue;
        upward.insert(file.path + " -> " + module + "::" + name);
      }
    }
  }

  bool ok = true;
  for (const std::string &decl : upward) {
    if (!kAllowedForward.contains(decl)) {
      printf("forward-declares a higher layer's type: %s\n", decl.c_str());
      ok = false;
    }
  }
  for (const std::string &decl : kAllowedForward) {
    if (!upward.contains(decl)) {
      printf("gone, so take it off kAllowedForward: %s\n", decl.c_str());
      ok = false;
    }
  }
  assert(ok && "see the forward declarations printed above");
}
REGISTER_TEST(test_module_layering_forward_declarations);
