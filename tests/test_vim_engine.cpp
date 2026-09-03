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
