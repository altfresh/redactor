// DocDetect: line endings and indentation guessed from a file's text, the
// conversion to and from the buffer's '\n' lines, and binary detection.

#include "test_common.hpp"
#include "TextEngine/DocDetect.hpp"
#include <cassert>
#include <string>

using namespace std::string_literals;

namespace {

auto _Info(DocLineEndings ending) -> DocInfo
{
  DocInfo info = {};
  info.line_ending = ending;
  return info;
}

} // namespace

void test_doc_detect_line_endings_round_trip()
{
  struct Case { std::string file; DocLineEndings ending; };
  const Case cases[] = {
    {"a\nb\n", DocLineEndings::LF},
    {"a\r\nb\r\n", DocLineEndings::CRLF},
    {"a\rb\r", DocLineEndings::CR},
    {"a\r\n\r\nb", DocLineEndings::CRLF},
    {"\n", DocLineEndings::LF},
    {"\r\n", DocLineEndings::CRLF},
  };
  for (const Case &c : cases) {
    DocInfo info = DocDetect(c.file);
    assert(info.type == DocType::TEXT);
    assert(info.line_ending == c.ending);
    std::string text = DocConvToStr(c.file, DocConvDir::READ, info);
    assert(text.find('\r') == std::string::npos);
    assert(DocConvToStr(text, DocConvDir::WRITE, info) == c.file);
  }

  // No line break: nothing to go by, and the text passes through unchanged.
  DocInfo none = DocDetect("one line");
  assert(none.line_ending == DocLineEndings::UNKNOWN);
  assert(DocConvToStr("a\nb", DocConvDir::WRITE, none) == "a\nb");
  assert(DocConvToStr("a\nb", DocConvDir::READ, none) == "a\nb");

  // Reading a CRLF file, a CR alone still ends a line.
  assert(DocConvToStr("a\rb\r\nc", DocConvDir::READ, _Info(DocLineEndings::CRLF)) == "a\nb\nc");
  // A CR in an LF file is text.
  assert(DocConvToStr("a\rb\nc", DocConvDir::READ, _Info(DocLineEndings::LF)) == "a\rb\nc");

  // Line and column as the conversion goes.
  DocConv conv = DocConvBegin("ab\r\ncd", DocConvDir::READ, DocLineEndings::CRLF);
  assert(DocConvNext(conv) == 'a' && conv.line == 0 && conv.col == 1);
  assert(DocConvNext(conv) == 'b');
  assert(DocConvNext(conv) == '\n' && conv.line == 1 && conv.col == 0);
  assert(DocConvNext(conv) == 'c' && conv.col == 1);
  assert(DocConvNext(conv) == 'd');
  assert(DocConvNext(conv) == 0);
}
REGISTER_TEST(test_doc_detect_line_endings_round_trip);

// A NUL byte in the buffer (pasted, or put there by a plugin) is saved like
// any other byte: the conversion used to stop at it, and the save dropped
// the rest of the file.
void test_doc_conv_keeps_nul_bytes()
{
  std::string text = "before\0after\nnext"s;
  for (DocLineEndings ending : {DocLineEndings::LF, DocLineEndings::CRLF, DocLineEndings::CR, DocLineEndings::UNKNOWN}) {
    std::string written = DocConvToStr(text, DocConvDir::WRITE, _Info(ending));
    assert(written.size() >= text.size());
    assert(written.find("after") != std::string::npos);
    assert(DocConvToStr(written, DocConvDir::READ, _Info(ending)) == text);
  }
  assert(DocConvToStr("a\nb\0"s, DocConvDir::WRITE, _Info(DocLineEndings::CRLF)) == "a\r\nb\0"s);
}
REGISTER_TEST(test_doc_conv_keeps_nul_bytes);

// A CRLF file with some LF lines: a save gives each untouched line its own
// ending back, and a new line the file's (CRLF).
void test_doc_conv_keeps_mixed_line_endings()
{
  auto round = [](const std::string &file, auto edit) {
    DocInfo info = DocDetect(file);
    assert(info.line_ending == DocLineEndings::CRLF);
    std::string text = DocConvToStr(file, DocConvDir::READ, info);
    return DocConvToStr(edit(text), DocConvDir::WRITE, info);
  };
  auto same = [](std::string t) { return t; };

  assert(round("a\r\nb\nc\r\n", same) == "a\r\nb\nc\r\n");
  assert(round("a\r\nb\nc", same) == "a\r\nb\nc");
  assert(round("a\r\nb\n", same) == "a\r\nb\n");
  assert(round("a\r\n\nb\r\n\n", same) == "a\r\n\nb\r\n\n");
  // An edit inside a line, a line added, a line removed.
  assert(round("a\r\nb\nc\r\n", [](std::string t) { return t.replace(0, 1, "A"); }) == "A\r\nb\nc\r\n");
  assert(round("a\r\nb\nc\r\n", [](std::string t) { return t.insert(2, "new\n"); }) == "a\r\nnew\r\nb\nc\r\n");
  assert(round("a\r\nb\nc\r\n", [](std::string t) { return t + "d\n"; }) == "a\r\nb\nc\r\nd\r\n");
  assert(round("a\r\nb\nc\r\n", [](std::string t) { return t.erase(0, 2); }) == "b\nc\r\n");
  // A file with a uniform ending is as before.
  assert(DocDetect("a\r\nb\r\n").line_ends == nullptr);
  assert(DocDetect("a\nb\n").line_ends == nullptr);
  // Another ending set for the document wins over what was read.
  DocInfo info = DocDetect("a\r\nb\nc\r\n");
  info.line_ending = DocLineEndings::LF;
  assert(DocConvToStr("a\nb\nc\n", DocConvDir::WRITE, info) == "a\nb\nc\n");
}
REGISTER_TEST(test_doc_conv_keeps_mixed_line_endings);

void test_doc_detect_indentation()
{
  DocInfo two = DocDetect("a\n  b\n  c\n    d\n");
  assert(two.indent_style == DocIndentStyle::SPACES && two.indent_size == 2);

  DocInfo four = DocDetect("x {\n    y {\n        z\n    }\n}\n");
  assert(four.indent_style == DocIndentStyle::SPACES && four.indent_size == 4);

  DocInfo tabs = DocDetect("x {\n\ty {\n\t\tz\n\t}\n}\n");
  assert(tabs.indent_style == DocIndentStyle::TABS);

  // Spaces after the text don't count, nor does a line that isn't indented.
  DocInfo flat = DocDetect("a  b\nc    d\n");
  assert(flat.indent_style == DocIndentStyle::UNKNOWN && flat.indent_size == 0);

  // CRLF files are measured the same.
  DocInfo crlf = DocDetect("a\r\n   b\r\n   c\r\n");
  assert(crlf.indent_style == DocIndentStyle::SPACES && crlf.indent_size == 3);
}
REGISTER_TEST(test_doc_detect_indentation);

void test_doc_is_binary_utf8()
{
  assert(!DocIsBinary(""));
  assert(!DocIsBinary("plain ascii\n\ttab"));
  assert(!DocIsBinary("caf\xC3\xA9 \xE2\x82\xAC \xF0\x9F\x98\x80"));  // é € 😀
  assert(DocIsBinary("a\0b"s));
  assert(DocIsBinary("\xC0\xAF"));          // overlong '/'
  assert(DocIsBinary("\xE0\x80\xAF"));      // overlong, 3 bytes
  assert(DocIsBinary("\xED\xA0\x80"));      // a UTF-16 surrogate
  assert(DocIsBinary("\xF4\x90\x80\x80"));  // past U+10FFFF
  assert(DocIsBinary("\xF5\x80\x80\x80"));
  assert(DocIsBinary("\xFF"));
  assert(DocIsBinary("\x80"));              // a continuation byte first
  assert(DocIsBinary("\xC3("));             // a lead byte without its continuation
  // A character cut off by the end of the head isn't proof of binary.
  assert(!DocIsBinary("ok \xE2\x82"));
  assert(!DocIsBinary("ok \xF0"));

  assert(DocDetect("PK\x03\x04"s).type == DocType::BINARY);
  assert(DocDetect("tab\there\r\nform\ffeed").type == DocType::TEXT);
}
REGISTER_TEST(test_doc_is_binary_utf8);
