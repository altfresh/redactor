#include "test_common.hpp"
#include "TextEngine/VimEngine.hpp"
#include "TextEngine/Buffer.hpp"
#include <cassert>
#include <string>

void test_vim_engine()
{
  Buffer buf;
  buf.Insert({}, "  hello world foo_bar\nsecond line 123\n  third line end\n");

  // 1. First non-blank column
  assert(VimEngine::FirstNonBlankCol(buf, 0) == 2);
  assert(VimEngine::FirstNonBlankCol(buf, 1) == 0);
  assert(VimEngine::FirstNonBlankCol(buf, 2) == 2);

  // 2. Motion Next Word (w)
  BufferCurs c = {0, 2}; // at 'h' in hello
  c = VimEngine::MotionNextWord(buf, c, 1);
  assert(c.line == 0 && c.column == 8); // at 'w' in world
  c = VimEngine::MotionNextWord(buf, c, 1);
  assert(c.line == 0 && c.column == 14); // at 'f' in foo_bar
  c = VimEngine::MotionNextWord(buf, c, 1);
  assert(c.line == 1 && c.column == 0); // at 's' in second

  // 3. Motion Prev Word (b)
  c = VimEngine::MotionPrevWord(buf, c, 1);
  assert(c.line == 0 && c.column == 14); // back to 'f' in foo_bar
  c = VimEngine::MotionPrevWord(buf, c, 2);
  assert(c.line == 0 && c.column == 2); // back to 'h' in hello

  // 4. Motion End Word (e)
  c = {0, 2};
  c = VimEngine::MotionEndWord(buf, c, 1);
  assert(c.line == 0 && c.column == 6); // at 'o' in hello
  c = VimEngine::MotionEndWord(buf, c, 1);
  assert(c.line == 0 && c.column == 12); // at 'd' in world

  // 5. Find char on line (f / t)
  int f_pos = VimEngine::FindCharOnLine(buf, {0, 2}, 'w', true, false);
  assert(f_pos == 8);
  int t_pos = VimEngine::FindCharOnLine(buf, {0, 2}, 'w', true, true);
  assert(t_pos == 7);
  int back_pos = VimEngine::FindCharOnLine(buf, {0, 8}, 'e', false, false);
  assert(back_pos == 3);

  // 6. VimState mode string
  VimState vs;
  assert(vs.mode == VimMode::NORMAL);
  assert(std::string(vs.GetModeString()) == "NORMAL");
  vs.mode = VimMode::INSERT;
  assert(std::string(vs.GetModeString()) == "INSERT");
  vs.mode = VimMode::VISUAL;
  assert(std::string(vs.GetModeString()) == "VISUAL");
  vs.mode = VimMode::VISUAL_LINE;
  assert(std::string(vs.GetModeString()) == "V-LINE");
  vs.mode = VimMode::COMMAND;
  assert(std::string(vs.GetModeString()) == "COMMAND");

  // 7. Count accumulator
  vs.count = 42;
  assert(vs.GetCount() == 42);
  assert(vs.GetCount() == 1); // resets to 1 after consumption
}
REGISTER_TEST(test_vim_engine);

void test_vim_text_objects()
{
  Buffer buf;
  buf.Insert({}, "const char *str = \"hello world\";\nint fn(int a, int b) {\n  return a + b;\n}\n");

  // 1. Inner word (iw)
  auto iw = VimEngine::FindTextObject(buf, {0, 27}, 'i', 'w'); // inside "world"
  assert(iw.has_value());
  assert(buf.GetRange(*iw) == "world");

  // 2. Around word (aw)
  auto aw = VimEngine::FindTextObject(buf, {0, 7}, 'a', 'w'); // on "char "
  assert(aw.has_value());
  assert(buf.GetRange(*aw) == "char ");

  // 3. Inner quote (i")
  auto iq = VimEngine::FindTextObject(buf, {0, 22}, 'i', '"');
  assert(iq.has_value());
  assert(buf.GetRange(*iq) == "hello world");

  // 4. Around quote (a")
  auto aq = VimEngine::FindTextObject(buf, {0, 22}, 'a', '"');
  assert(aq.has_value());
  assert(buf.GetRange(*aq) == "\"hello world\"");

  // 5. Inner parentheses (i( or ib)
  auto ip = VimEngine::FindTextObject(buf, {1, 12}, 'i', '(');
  assert(ip.has_value());
  assert(buf.GetRange(*ip) == "int a, int b");

  // 6. Around parentheses (a()
  auto ap = VimEngine::FindTextObject(buf, {1, 12}, 'a', '(');
  assert(ap.has_value());
  assert(buf.GetRange(*ap) == "(int a, int b)");

  // 7. Inner braces (i{ or iB)
  auto ib = VimEngine::FindTextObject(buf, {2, 5}, 'i', '{');
  assert(ib.has_value());
  std::string inside_brace = buf.GetRange(*ib);
  assert(inside_brace.find("return a + b;") != std::string::npos);
}
REGISTER_TEST(test_vim_text_objects);

void test_vim_bracket_matching()
{
  Buffer buf;
  buf.Insert({}, "void calc(int x) {\n  int y = (x + 1);\n  return;\n}\n");

  // Matching ( on line 0
  auto match_paren = VimEngine::FindMatchingBracket(buf, {0, 9});
  assert(match_paren.has_value());
  assert(match_paren->line == 0 && match_paren->column == 15); // closes at ')'

  // Matching ) backwards
  auto match_paren_back = VimEngine::FindMatchingBracket(buf, {0, 15});
  assert(match_paren_back.has_value());
  assert(match_paren_back->line == 0 && match_paren_back->column == 9);

  // Matching { on line 0 to } on line 3
  auto match_brace = VimEngine::FindMatchingBracket(buf, {0, 17});
  assert(match_brace.has_value());
  assert(match_brace->line == 3 && match_brace->column == 0);

  // Reverse matching } on line 3 to { on line 0
  auto match_brace_rev = VimEngine::FindMatchingBracket(buf, {3, 0});
  assert(match_brace_rev.has_value());
  assert(match_brace_rev->line == 0 && match_brace_rev->column == 17);
}
REGISTER_TEST(test_vim_bracket_matching);

void test_vim_search_and_word_nav()
{
  Buffer buf;
  buf.Insert({}, "apple banana orange\napple cherry apple\nbanana grape\n");

  // 1. Forward search for "apple"
  auto m1 = VimEngine::FindNextMatch(buf, {0, 0}, "apple", true);
  assert(m1.has_value());
  assert(m1->line == 1 && m1->column == 0); // next line

  auto m2 = VimEngine::FindNextMatch(buf, *m1, "apple", true);
  assert(m2.has_value());
  assert(m2->line == 1 && m2->column == 13);

  // Wrap around back to line 0
  auto m3 = VimEngine::FindNextMatch(buf, *m2, "apple", true);
  assert(m3.has_value());
  assert(m3->line == 0 && m3->column == 0);

  // 2. Backward search for "banana"
  auto mb1 = VimEngine::FindNextMatch(buf, {2, 0}, "banana", false);
  assert(mb1.has_value());
  assert(mb1->line == 0 && mb1->column == 6);

  // Wrap around from line 0 backwards to end of buffer
  auto mb2 = VimEngine::FindNextMatch(buf, {0, 0}, "banana", false);
  assert(mb2.has_value());
  assert(mb2->line == 2 && mb2->column == 0);
}
REGISTER_TEST(test_vim_search_and_word_nav);
