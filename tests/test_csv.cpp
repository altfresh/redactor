#include "test_common.hpp"
#include "TextEngine/Buffer.hpp"
#include <cassert>
#include <string>

// Edits shrink the unchanged start and end of the buffer to what they touch;
// a new buffer counts as entirely changed.
void test_buffer_unchanged_lines()
{
  Buffer buf;
  buf.Insert({0, 0}, "0\n1\n2\n3\n4\n5\n6\n7\n8\n9");
  assert(buf.unchanged_prefix == 0 && buf.unchanged_suffix == 0);

  buf.MarkUnchanged();
  buf.Insert({3, 1}, "x\ny");          // line 3 becomes "3x", a new line "y" follows
  assert(buf.unchanged_prefix == 3);
  assert(buf.unchanged_suffix == 6);   // "4".."9" keep their text

  buf.Remove({{6, 0}, {8, 0}});        // lines "5" and "6" go; "7" moves up to line 6
  assert(buf.unchanged_prefix == 3);
  assert(buf.unchanged_suffix == 2);   // "8", "9"

  buf.MarkUnchanged();
  assert(buf.unchanged_prefix == INT32_MAX && buf.unchanged_suffix == INT32_MAX);
  buf = Buffer();
  assert(buf.unchanged_prefix == 0 && buf.unchanged_suffix == 0);
}
REGISTER_TEST(test_buffer_unchanged_lines);
