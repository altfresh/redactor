#include "test_common.hpp"
#include "Redactor/SearchView.hpp"
#include "TextEngine/Buffer.hpp"
#include "TextEngine/TxtActionLog.hpp"
#include <cassert>
#include <string>
#include <vector>
#include <algorithm>
#include <filesystem>
#include <fstream>

void test_search_view()
{
  Buffer buf;
  buf.Insert({0, 0}, "Hello world\nThis is a Search Test\nCase Insensitive search test\nfinal line without match");

  SearchView sv;
  
  // 1. Empty query should yield no results
  sv.query_input.buf = "";
  sv.SearchInBuffer(buf);
  assert(sv.results.empty());

  // 2. Query not found
  sv.query_input.buf = "nonexistent_string";
  sv.SearchInBuffer(buf);
  assert(sv.results.empty());

  // 3. Case-insensitive search match on line 1, 2, 3
  sv.query_input.buf = "search";
  sv.SearchInBuffer(buf);
  assert(sv.results.size() == 2);
  // Match on line 2 (1-based: line 2, text: "This is a Search Test", column: 10)
  assert(sv.results[0].line == 2);
  assert(sv.results[0].column == 10);
  assert(sv.results[0].text == "This is a Search Test");
  // Match on line 3 (1-based: line 3, text: "Case Insensitive search test", column: 17)
  assert(sv.results[1].line == 3);
  assert(sv.results[1].column == 17);
  assert(sv.results[1].text == "Case Insensitive search test");

  // 4. Exact match at start of line
  sv.query_input.buf = "hello";
  sv.SearchInBuffer(buf);
  assert(sv.results.size() == 1);
  assert(sv.results[0].line == 1);
  assert(sv.results[0].column == 0);

  // 5. Execute with null path calls SearchInBuffer
  sv.path_input.buf = "";
  sv.query_input.buf = "world";
  sv.Execute(&buf);
  assert(sv.results.size() == 1);
  assert(sv.results[0].line == 1);
  assert(sv.results[0].column == 6);
}
REGISTER_TEST(test_search_view);

static void WriteTestFile(const std::filesystem::path &path, const std::string &content)
{
  std::filesystem::create_directories(path.parent_path());
  std::ofstream out(path, std::ios::binary);
  out << content;
}

void test_search_in_path()
{
  namespace fs = std::filesystem;
  // Space and '$' in the path are deliberate: the old implementation passed
  // the path through a shell.
  fs::path root = fs::temp_directory_path() / "redactor search $test";
  fs::remove_all(root);

  WriteTestFile(root / "a.txt", "first line\nNeedle here\nlast line\n");
  WriteTestFile(root / "sub" / "b.txt", "no match\nsecond NEEDLE\n");
  WriteTestFile(root / "sub" / "deeper" / "c.txt", "needle at the start");
  WriteTestFile(root / ".git" / "config", "needle in git");
  WriteTestFile(root / "build" / "out.txt", "needle in build");
  WriteTestFile(root / "build-web" / "out.txt", "needle in build-web");
  WriteTestFile(root / "build-asan" / "out.txt", "needle in build-asan");
  WriteTestFile(root / "notbuild" / "x.txt", "needle in a dir merely containing 'build'");
  WriteTestFile(root / "builder" / "y.txt", "needle in builder, not a build output dir");
  WriteTestFile(root / "build_tools" / "z.txt", "needle in build_tools");
  WriteTestFile(root / "buildings" / "w.txt", "needle in buildings");
  WriteTestFile(root / "bin.dat", std::string("needle\0binary", 13));
  WriteTestFile(root / "crlf.txt", "needle\r\nother\r\n");
  WriteTestFile(root / "long.txt", std::string(20000, 'x') + "needle" + std::string(20000, 'y') + "\nshort\n");
  WriteTestFile(root / "regex.txt", "axb\na.b\na*b\n[x\n");

  SearchView sv;
  sv.path_input.buf = root.string();

  // 1. Case-insensitive, recursive, sorted by path; .git/build* pruned; binary skipped
  sv.query_input.buf = "needle";
  sv.SearchInPath();
  std::vector<std::string> found;
  for (const SearchResult &r : sv.results) {
    found.push_back(fs::path(r.file).lexically_relative(root).generic_string() + ":" + std::to_string(r.line) + ":" + std::to_string(r.column));
  }
  std::vector<std::string> expected = {
    "a.txt:2:0",
    "build_tools/z.txt:1:0",
    "builder/y.txt:1:0",
    "buildings/w.txt:1:0",
    "crlf.txt:1:0",
    "long.txt:1:20000",
    "notbuild/x.txt:1:0",
    "sub/b.txt:2:7",
    "sub/deeper/c.txt:1:0",
  };
  assert(found == expected);

  // 2. Result text is the whole line, CR stripped, and a long line isn't split
  for (const SearchResult &r : sv.results) {
    if (fs::path(r.file).filename() == "a.txt") assert(r.text == "Needle here");
    if (fs::path(r.file).filename() == "crlf.txt") assert(r.text == "needle");
    if (fs::path(r.file).filename() == "long.txt") assert(r.text.size() == 40006);
  }

  // 3. The query is a literal string, not a regex
  sv.query_input.buf = "a.b";
  sv.SearchInPath();
  assert(sv.results.size() == 1);
  assert(sv.results[0].text == "a.b");
  sv.query_input.buf = "[x";
  sv.SearchInPath();
  assert(sv.results.size() == 1);
  assert(sv.results[0].text == "[x");

  // 4. A query with shell metacharacters is just text
  sv.query_input.buf = "\"$(touch pwned)`";
  sv.SearchInPath();
  assert(sv.results.empty());
  assert(!fs::exists(root / "pwned"));

  // 5. A path to a single file searches just that file
  sv.path_input.buf = (root / "sub" / "b.txt").string();
  sv.query_input.buf = "needle";
  sv.SearchInPath();
  assert(sv.results.size() == 1);
  assert(sv.results[0].line == 2);

  // 6. Missing path and empty query yield nothing
  sv.path_input.buf = (root / "does-not-exist").string();
  sv.SearchInPath();
  assert(sv.results.empty());
  sv.path_input.buf = root.string();
  sv.query_input.buf = "";
  sv.SearchInPath();
  assert(sv.results.empty());

  // 7. Results are capped, and stop mid-file
  std::string many;
  for (int i = 0; i < 700; i++) many += "needle\n";
  WriteTestFile(root / "many.txt", many);
  sv.query_input.buf = "needle";
  sv.SearchInPath();
  assert(sv.results.size() == 500);

  // 8. Execute() with a path routes to the path search
  sv.Execute(nullptr);
  assert(sv.results.size() == 500);

  fs::remove_all(root);
}
REGISTER_TEST(test_search_in_path);

void test_find_and_replace()
{
  Buffer buf;
  buf.Insert({0, 0}, "apple Apple APPLE orange apple");

  // Helper for case-sensitive and insensitive searches
  auto find_matches = [&](std::string_view query, bool match_case) -> std::vector<BufferRange> {
    std::vector<BufferRange> matches;
    for (IZ l = 0; l < (IZ)buf.lines.size(); l++) {
      std::string_view line_text(buf.lines[l].data.c_str(), buf.lines[l].data.size());
      size_t pos = 0;
      if (match_case) {
        while ((pos = line_text.find(query, pos)) != std::string_view::npos) {
          BufferCurs from = { (int)l, (int)pos };
          BufferCurs to = { (int)l, (int)(pos + query.length()) };
          matches.push_back({ from, to });
          pos += query.length();
        }
      } else {
        auto it = line_text.begin();
        while (it != line_text.end()) {
          auto match_it = std::search(
            it, line_text.end(),
            query.begin(), query.end(),
            [](char c1, char c2) { return std::tolower((unsigned char)c1) == std::tolower((unsigned char)c2); }
          );
          if (match_it == line_text.end()) break;
          size_t start_col = std::distance(line_text.begin(), match_it);
          matches.push_back({ {(int)l, (int)start_col}, {(int)l, (int)(start_col + query.length())} });
          it = match_it + query.length();
        }
      }
    }
    return matches;
  };

  // 1. Case-sensitive search
  auto cs_matches = find_matches("apple", true);
  assert(cs_matches.size() == 2);
  assert(cs_matches[0].from.column == 0);
  assert(cs_matches[1].from.column == 25);

  // 2. Case-insensitive search
  auto ci_matches = find_matches("apple", false);
  assert(ci_matches.size() == 4);

  // 3. Replace single match
  TxtActionLog action_log;
  auto apply_action = [&](TxtAction a) {
    if (a.type == TxtAction::Type::INSERT) {
      buf.Insert(a.range.from, a.txt);
    } else {
      buf.Remove(a.range);
    }
  };

  // Replace first match "apple" -> "banana"
  auto m0 = cs_matches[0];
  action_log.NewBatch();
  action_log.Do(apply_action, TxtAction{TxtAction::Type::REMOVE, m0, "apple"});
  action_log.Do(apply_action, TxtAction{TxtAction::Type::INSERT, {m0.from, m0.from}, "banana"});
  assert(buf.GetRange(buf.GetWholeRange()) == "banana Apple APPLE orange apple");

  // 4. Replace All ("apple" -> "grape") on remaining matches
  auto remaining = find_matches("apple", true);
  assert(remaining.size() == 1);
  action_log.NewBatch();
  for (int i = (int)remaining.size() - 1; i >= 0; --i) {
    auto m = remaining[i];
    action_log.Do(apply_action, TxtAction{TxtAction::Type::REMOVE, m, "apple"});
    action_log.Do(apply_action, TxtAction{TxtAction::Type::INSERT, {m.from, m.from}, "grape"});
  }
  assert(buf.GetRange(buf.GetWholeRange()) == "banana Apple APPLE orange grape");

  // 5. Undo and Redo Replace All
  action_log.Undo(apply_action);
  assert(buf.GetRange(buf.GetWholeRange()) == "banana Apple APPLE orange apple");

  action_log.Redo(apply_action);
  assert(buf.GetRange(buf.GetWholeRange()) == "banana Apple APPLE orange grape");
}
REGISTER_TEST(test_find_and_replace);

void test_fuzzy_file_switcher()
{
  auto fuzzy_match = [](std::string_view query, std::string_view text) -> bool {
    if (query.empty()) return true;
    size_t i = 0;
    for (char c : text) {
      if (std::tolower(c) == query[i]) {
        i++;
        if (i == query.size()) return true;
      }
    }
    return false;
  };

  std::vector<std::string> files = {
    "src/TextEngine/Editor.cpp",
    "src/TextEngine/Editor.hpp",
    "src/App/Config.cpp",
    "src/App/Config.hpp",
    "src/Terminal/TerminalUI.cpp",
    "CMakeLists.txt",
    "README.md"
  };

  auto search = [&](std::string_view q) -> std::vector<std::string> {
    std::string query_lower(q);
    for (auto &c : query_lower) c = std::tolower(c);
    std::vector<std::string> res;
    for (const auto &f : files) {
      if (fuzzy_match(query_lower, f)) res.push_back(f);
    }
    return res;
  };

  // Exact substring
  auto res_cmake = search("cmake");
  assert(res_cmake.size() == 1);
  assert(res_cmake[0] == "CMakeLists.txt");

  // Acronym/fuzzy match: "edcpp" -> "src/TextEngine/Editor.cpp"
  auto res_edcpp = search("edcpp");
  assert(res_edcpp.size() == 1);
  assert(res_edcpp[0] == "src/TextEngine/Editor.cpp");

  // Multi-match
  auto res_conf = search("config");
  assert(res_conf.size() == 2);
  assert(res_conf[0] == "src/App/Config.cpp");
  assert(res_conf[1] == "src/App/Config.hpp");
}
REGISTER_TEST(test_fuzzy_file_switcher);

void test_search_skips_symlinks()
{
  namespace fs = std::filesystem;
  fs::path root = fs::temp_directory_path() / "redactor_search_symlink_test";
  fs::remove_all(root);
  fs::create_directories(root / "real_dir");

  WriteTestFile(root / "real_dir" / "regular.txt", "found regular needle here\n");
  WriteTestFile(root / "target.txt", "found target needle in target file\n");

  std::error_code ec;
  fs::create_symlink(root / "target.txt", root / "symlink_file.txt", ec);
  assert(!ec);
  fs::create_directory_symlink(root / "real_dir", root / "symlink_dir", ec);
  assert(!ec);

  SearchView sv;
  sv.path_input.buf = root.string();
  sv.query_input.buf = "needle";
  sv.SearchInPath();

  // Only real_dir/regular.txt and target.txt should match; symlink_file.txt and symlink_dir must be skipped
  std::vector<std::string> found;
  for (const SearchResult &r : sv.results) {
    found.push_back(fs::path(r.file).lexically_relative(root).generic_string());
  }
  std::sort(found.begin(), found.end());
  std::vector<std::string> expected = {
    "real_dir/regular.txt",
    "target.txt"
  };
  assert(found == expected);

  fs::remove_all(root);
}
REGISTER_TEST(test_search_skips_symlinks);
