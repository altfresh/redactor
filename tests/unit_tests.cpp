#include <iostream>
#include <cassert>
#include <string_view>
#include <stdexcept>
#include "Basics/StrBuf.hpp"
#include "Basics/TempStringBuf.hpp"

// Include Config.cpp directly to test its static ParseHex function.
// We mock or include necessary dependencies so that Config.cpp compiles.
#include "Basics/FS.hpp"
#include "Doctor/Doctor.hpp"
#include "Ext/HighlightScopes.hpp"
#include "Terminal/TermColor.hpp"

#include "Redactor/Config.cpp"

void test_strbuf()
{
  std::cout << "Running test_strbuf..." << std::endl;

  // Test basic creation and additions
  StrBuf buf = StrBuf::Create(16);
  assert(buf.capacity == 16);
  assert(buf.size == 0);

  std::string_view s1 = buf.AddStr("abc");
  assert(s1 == "abc");
  assert(buf.size == 4); // "abc" + null terminator
  assert(buf.data[3] == 0);
  assert(std::string_view((char*)buf.data, 3) == "abc");

  std::string_view s2 = buf.AddStr("defg");
  assert(s2 == "defg");
  assert(buf.size == 9); // "abc\0" + "defg\0"
  assert(buf.data[8] == 0);
  assert(std::string_view((char*)buf.data + 4, 4) == "defg");

  // Verify that subsequent strings are correctly null-terminated and do not overwrite each other's null terminators
  assert(buf.data[3] == 0); 
  assert(buf.data[8] == 0);

  // Test AddFormat
  std::string_view s3 = buf.AddFormat("x=%d", 42);
  std::cout << "  s3 = \"" << s3 << "\" (length=" << s3.length() << ")" << std::endl;
  assert(s3 == "x=42");
  assert(buf.size == 14); // 9 + 5 ("x=42\0")
  assert(buf.data[13] == 0);
  assert(buf.data[8] == 0); // Previous string's null terminator remains untouched!

  // Test overflow handling
  try {
    // 14 + 3 ("hi\0") = 17 > 16. Should throw.
    buf.AddStr("hi");
    assert(false && "Should have thrown runtime_error on overflow");
  } catch (const std::runtime_error& e) {
    std::cout << "  Passed overflow check: " << e.what() << std::endl;
  }

  buf.Destroy();
}

void test_temp_string_buf()
{
  std::cout << "Running test_temp_string_buf..." << std::endl;

  // Test normal size string
  TempStringBuf normal("hello");
  assert(std::string_view(normal.c_str()) == "hello");

  // Test limit size string (511 chars + null)
  std::string limit_str(511, 'a');
  TempStringBuf limit_buf(limit_str);
  assert(std::string_view(limit_buf.c_str()) == limit_str);

  // Test overflow string (512 chars)
  std::string overflow_str(512, 'b');
  try {
    TempStringBuf overflow_buf(overflow_str);
    assert(false && "Should have thrown runtime_error on TempStringBuf overflow");
  } catch (const std::runtime_error& e) {
    std::cout << "  Passed TempStringBuf overflow check: " << e.what() << std::endl;
  }
}

void test_parse_hex()
{
  std::cout << "Running test_parse_hex..." << std::endl;

  // Valid hex codes
  auto c1 = Config::ParseHex("#FFFFFF");
  assert(c1.has_value());
  assert(*c1 == 0xFFFFFFFF);

  auto c2 = Config::ParseHex("#123456");
  assert(c2.has_value());
  assert(*c2 == 0x123456FF);

  // Invalid prefix
  auto c3 = Config::ParseHex("1234567");
  assert(!c3.has_value());

  // Invalid length
  auto c4 = Config::ParseHex("#12345");
  assert(!c4.has_value());

  auto c5 = Config::ParseHex("#1234567");
  assert(!c5.has_value());

  // Invalid characters
  auto c6 = Config::ParseHex("#12345G");
  assert(!c6.has_value());

  // Test safety against non-null-terminated string_view slicing
  // Create a larger string buffer, slice it to length 7, and check that it doesn't parse trailing chars.
  char text[] = "#1234567"; // 8 chars + null
  std::string_view slice(text, 7); // "#123456"
  auto c7 = Config::ParseHex(slice);
  assert(c7.has_value());
  assert(*c7 == 0x123456FF); // parsed "#123456", ignored "7"

  std::cout << "  ParseHex safety checks passed successfully." << std::endl;
}

#include "Ext/Treesitter.hpp"
#include "TextEngine/Buffer.hpp"
#include "Ext/HighlightScopes.hpp"

void test_treesitter_sync_edits()
{
  std::cout << "Running test_treesitter_sync_edits..." << std::endl;

  HighlightScopes hl;
  TreeSitter ts(TreeSitter::Language::CPP);

  Buffer buf;
  buf.Insert({0, 0}, "int main() {\n    return 0;\n}\n");

  // Initial parse
  ts.Reparse(hl, buf);
  assert(ts.tree != nullptr);
  auto segments_initial = ts.GetSegments();
  assert(!segments_initial.empty());

  // Incremental insert: add variable declaration
  std::string inserted_text = "    int x = 42;\n";
  BufferCurs edit_from = {1, 0};
  BufferCurs edit_to = buf.Insert(edit_from, inserted_text);

  TextEdit insert_edit = {
    .kind = TextEdit::Kind::INSERT,
    .range = {edit_from, edit_to},
    .value = inserted_text
  };

  ts.Edit(hl, buf, insert_edit);
  assert(ts.tree != nullptr);
  auto segments_after_insert = ts.GetSegments();
  assert(segments_after_insert.size() >= segments_initial.size());

  // Incremental remove: remove the inserted line
  BufferRange remove_range = {edit_from, edit_to};
  buf.Remove(remove_range);

  TextEdit remove_edit = {
    .kind = TextEdit::Kind::REMOVE,
    .range = remove_range,
    .value = inserted_text
  };

  ts.Edit(hl, buf, remove_edit);
  assert(ts.tree != nullptr);
  auto segments_after_remove = ts.GetSegments();
  assert(!segments_after_remove.empty());

  std::cout << "  TreeSitter incremental edit synchronization tests passed successfully." << std::endl;
}

void test_html_highlighting()
{
  std::cout << "Running test_html_highlighting..." << std::endl;

  HighlightScopes hl;
  hl.Register("editor.scope.tag", {0xFF7777FF});
  hl.Register("editor.scope.attribute", {0x77FFFFFF});
  hl.Register("editor.scope.string", {0xFFFF77FF});
  hl.Register("editor.scope.comment", {0x888888FF});

  TreeSitter ts(TreeSitter::Language::HTML);

  Buffer buf;
  buf.Insert({0, 0}, "<!DOCTYPE html>\n<html>\n<head>\n  <title>Test</title>\n</head>\n<body>\n  <div id=\"app\" class=\"main\">\n    <!-- greeting -->\n    <h1>Hello World</h1>\n  </div>\n</body>\n</html>\n");

  ts.Reparse(hl, buf);
  assert(ts.tree != nullptr);

  auto segments = ts.GetSegments();
  assert(!segments.empty());

  bool found_tag_color = false;
  bool found_attribute_color = false;
  for (const auto &line : segments) {
    for (const auto &seg : line.segments) {
      if (seg.color == 0xFF7777FF) found_tag_color = true;
      if (seg.color == 0x77FFFFFF) found_attribute_color = true;
    }
  }

  assert(found_tag_color);
  assert(found_attribute_color);

  std::cout << "  HTML highlighting tests passed successfully." << std::endl;
}

int main()
{
  try {
    test_strbuf();
    test_temp_string_buf();
    test_parse_hex();
    test_treesitter_sync_edits();
    test_html_highlighting();
    std::cout << "ALL TESTS PASSED SUCCESSFULLY!" << std::endl;
    return 0;
  } catch (const std::exception& e) {
    std::cerr << "TEST RUN FAILED: " << e.what() << std::endl;
    return 1;
  }
}
