#include "test_common.hpp"
#include "Redactor/SearchView.hpp"
#include "TextEngine/Buffer.hpp"
#include "TextEngine/TxtActionLog.hpp"
#include <cassert>
#include <string>
#include <vector>
#include <algorithm>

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
