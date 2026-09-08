#include "test_common.hpp"
#include "TextEngine/Buffer.hpp"
#include "TextEngine/TextEngine.hpp"
#include "TextEngine/TxtActionLog.hpp"
#include "Ext/HighlightScopes.hpp"
#include "Ext/Treesitter.hpp"
#include <random>
#include <sstream>
#include <cassert>

// Invariant verification helper for Buffer
static void VerifyBufferInvariants(const Buffer &buf)
{
  assert(buf.lines.size() > 0 && "Buffer must always have at least 1 line");
  assert(buf.lines != nullptr && "Buffer lines array must not be null");

  size_t total_bytes = 0;
  for (size_t i = 0; i < buf.lines.size(); i++) {
    const auto &line = buf.lines[i];
    if (line.data.size() > 0) {
      assert(line.data != nullptr && "Non-empty line must have valid data pointer");
      total_bytes += line.data.size();
    }
  }

  // Range and cursor sanitization invariants
  BufferRange whole = buf.GetWholeRange();
  assert(whole.from.line == 0 && whole.from.column == 0);
  assert(whole.to.line == (int)buf.lines.size() - 1);
  assert(whole.to.column == (int)buf.lines[buf.lines.size() - 1].data.size());

  BufferCurs end_curs = buf.GetEndCursor();
  assert(end_curs.line == whole.to.line && end_curs.column == whole.to.column);

  BufferCurs clamped_neg = buf.SanitizeCursor({-5, -10});
  assert(clamped_neg.line == 0 && clamped_neg.column == 0);

  BufferCurs clamped_overflow = buf.SanitizeCursor({999999, 999999});
  assert(clamped_overflow.line == (int)buf.lines.size() - 1);
  assert(clamped_overflow.column == (int)buf.lines[buf.lines.size() - 1].data.size());
}

void test_buffer_property_fuzzing()
{
  std::mt19937 rng(1337); // deterministic seed for reproducibility
  Buffer buf;

  // Initial invariant check on empty buffer
  VerifyBufferInvariants(buf);

  // Pool of test tokens including multi-byte UTF-8 sequences and newlines
  const std::vector<std::string> tokens = {
    "a", "123", "hello", "world\n", "\n", "\n\n",
    "int x = 42;\n", "/* comment */\n", "const char* s = \"test\";\n",
    "é", "ñ", "こんにちは\n", "🚀", "€", "—"
  };

  std::uniform_int_distribution<size_t> token_dist(0, tokens.size() - 1);

  // 1. Perform 500 random insertions at random valid cursor locations
  for (int step = 0; step < 500; step++) {
    std::uniform_int_distribution<int> line_dist(0, (int)buf.lines.size() - 1);
    int target_line = line_dist(rng);
    int line_len = (int)buf.lines[target_line].data.size();
    std::uniform_int_distribution<int> col_dist(0, line_len);
    int target_col = col_dist(rng);

    BufferCurs pos = {target_line, target_col};
    const std::string &tok = tokens[token_dist(rng)];

    buf.Insert(pos, tok);
    VerifyBufferInvariants(buf);
  }

  // 2. Perform 300 random range removals
  for (int step = 0; step < 300; step++) {
    if (buf.lines.size() == 1 && buf.lines[0].data.size() == 0) break;

    std::uniform_int_distribution<int> line_dist(0, (int)buf.lines.size() - 1);
    int l1 = line_dist(rng);
    int l2 = line_dist(rng);
    int c1 = std::uniform_int_distribution<int>(0, (int)buf.lines[l1].data.size())(rng);
    int c2 = std::uniform_int_distribution<int>(0, (int)buf.lines[l2].data.size())(rng);

    BufferCurs p1 = {l1, c1};
    BufferCurs p2 = {l2, c2};
    if (p1 > p2) std::swap(p1, p2);

    buf.Remove({p1, p2});
    VerifyBufferInvariants(buf);
  }

  // Final check
  VerifyBufferInvariants(buf);
}
REGISTER_TEST(test_buffer_property_fuzzing);

void test_buffer_undo_redo_fidelity()
{
  // Property: Applying a sequence of edits with action log tracking and undoing them
  // must restore the buffer to its exact initial state byte-for-byte.
  Buffer buf;
  buf.Insert({0, 0}, "Initial baseline content\nfor undo/redo verification.\nLine 3.\n");
  std::string initial_content = buf.GetRange(buf.GetWholeRange());

  TxtActionLog log;
  auto apply_action = [&](TxtAction a) {
    if (a.type == TxtAction::Type::INSERT) {
      buf.Insert(a.range.from, a.txt);
    } else {
      buf.Remove(a.range);
    }
  };

  // Record 50 edits
  std::vector<std::string> words = {"alpha", "beta", "gamma", "delta", "epsilon\n", "zeta\n"};
  for (size_t i = 0; i < words.size(); i++) {
    log.NewBatch();
    BufferCurs insert_pos = { (int)(i % buf.lines.size()), 0 };
    std::string text_to_insert = words[i] + " ";
    log.Do(apply_action, TxtAction{TxtAction::Type::INSERT, {insert_pos, insert_pos}, text_to_insert});
    VerifyBufferInvariants(buf);
  }

  assert(buf.GetRange(buf.GetWholeRange()) != initial_content);

  // Undo all operations
  while (!log.actions.empty()) {
    log.Undo(apply_action);
    VerifyBufferInvariants(buf);
  }

  std::string restored_content = buf.GetRange(buf.GetWholeRange());
  assert(restored_content == initial_content && "Undo sequence must restore exact original content");

  // Redo all operations
  while (!log.redo_stack.empty()) {
    log.Redo(apply_action);
    VerifyBufferInvariants(buf);
  }

  assert(buf.GetRange(buf.GetWholeRange()) != initial_content);

  // Undo again
  while (!log.actions.empty()) {
    log.Undo(apply_action);
  }
  assert(buf.GetRange(buf.GetWholeRange()) == initial_content);
}
REGISTER_TEST(test_buffer_undo_redo_fidelity);

void test_treesitter_incremental_fuzzing()
{
  HighlightScopes scopes;
  scopes.Register("editor.scope.keyword", {0xFF0000FF});
  scopes.Register("editor.scope.type", {0x00FF00FF});
  scopes.Register("editor.scope.function", {0x0000FFFF});

  TreeSitter ts(TreeSitter::Language::CPP);

  std::mt19937 rng(42);
  Buffer buf;
  buf.Insert({0, 0}, "int main() {\n    int a = 10;\n    return a;\n}\n");

  ts.Reparse(scopes, buf);
  assert(ts.tree != nullptr);

  // Perform 100 random edits and incremental syncs
  std::vector<std::string> fragments = {
    "int b = 20;\n", "if (a > 5) { return 0; }\n", "/* block */\n",
    "void foo() {}\n", "struct Point { int x; int y; };\n", "\n\n",
    "while (true) break;\n", "auto x = 3.14;\n"
  };

  for (int i = 0; i < 100; i++) {
    std::uniform_int_distribution<int> l_dist(0, (int)buf.lines.size() - 1);
    int l = l_dist(rng);
    int c = std::uniform_int_distribution<int>(0, (int)buf.lines[l].data.size())(rng);
    const std::string &frag = fragments[i % fragments.size()];

    buf.Insert({l, c}, frag);
    ts.Reparse(scopes, buf);
    assert(ts.tree != nullptr && "TreeSitter AST must remain valid after incremental edits");
  }
}
REGISTER_TEST(test_treesitter_incremental_fuzzing);
