// The modules under src/ form layers: a file may include headers from its own
// module or from lower layers, never from a higher one. Includes that break
// that today are listed below with why; the list may only shrink.
#include "test_common.hpp"

#include <filesystem>
#include <fstream>
#include <map>
#include <regex>
#include <set>
#include <string>

namespace {

namespace fs = std::filesystem;

// Lowest first. Modules on the same layer may include each other.
const std::map<std::string, int> kLayers = {
  {"Basics", 0}, {"Doctor", 0},
  {"Gfx", 1}, {"LSP", 1},
  {"Acp", 2}, {"DAP", 2}, {"UI", 2}, {"Services", 2},
  {"TextEngine", 3}, {"Ext", 3},
  {"Terminal", 4},
  {"Redactor", 5},
  {"Boot", 6},
};

// "src/<file> -> <included header>": known upward includes, to be removed.
const std::set<std::string> kAllowed = {};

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
