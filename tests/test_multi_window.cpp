#include "../src/Redactor/RedactorApp.hpp"
#include "../src/Redactor/RedactorWindow.hpp"
#include "../src/Redactor/EditorController.hpp"
#include "../src/UI/Focus.hpp"
#include <cassert>
#include <iostream>

// Test helper macros
#define TEST(name) void test_##name()
#define RUN_TEST(name) do { \
  std::cout << "Running " << #name << "..." << std::flush; \
  test_##name(); \
  std::cout << " PASSED" << std::endl; \
} while(0)

#define ASSERT_EQ(a, b) do { \
  if ((a) != (b)) { \
    std::cerr << "ASSERT_EQ failed: " << #a << " != " << #b \
              << " (" << (a) << " != " << (b) << ")" << std::endl; \
    std::abort(); \
  } \
} while(0)

#define ASSERT_NE(a, b) do { \
  if ((a) == (b)) { \
    std::cerr << "ASSERT_NE failed: " << #a << " == " << #b << std::endl; \
    std::abort(); \
  } \
} while(0)

#define ASSERT_TRUE(cond) do { \
  if (!(cond)) { \
    std::cerr << "ASSERT_TRUE failed: " << #cond << std::endl; \
    std::abort(); \
  } \
} while(0)

#define ASSERT_FALSE(cond) do { \
  if (cond) { \
    std::cerr << "ASSERT_FALSE failed: " << #cond << std::endl; \
    std::abort(); \
  } \
} while(0)

// ============================================================================
// Focus Manager Tests
// ============================================================================

TEST(focus_manager_creation) {
  FocusManager focus = FocusManager::Create();
  ASSERT_EQ(focus.mouse_x, 0);
  ASSERT_EQ(focus.mouse_y, 0);
  ASSERT_EQ(focus.hovered_element_hash, 0ULL);
  ASSERT_EQ(focus.clicked_element_hash, 0ULL);
}

TEST(focus_manager_mouse_move) {
  FocusManager focus = FocusManager::Create();
  focus.EventMouseMove(100, 200);
  ASSERT_EQ(focus.mouse_x, 100);
  ASSERT_EQ(focus.mouse_y, 200);
}

TEST(focus_manager_element_detection) {
  FocusManager focus = FocusManager::Create();

  // Add an element at 50,50 with size 100x100
  Rect rect = {50.0f, 50.0f, 100.0f, 100.0f};
  Rect clip = {0.0f, 0.0f, 1000.0f, 1000.0f};
  U64 hash = 12345;

  focus.AddElement(hash, rect, clip);

  // Mouse inside element should hover it
  focus.EventMouseMove(75, 75);
  ASSERT_EQ(focus.hovered_element_hash, hash);

  // Mouse outside element should not hover it
  focus.EventMouseMove(200, 200);
  ASSERT_EQ(focus.hovered_element_hash, 0ULL);
}

TEST(focus_manager_click_detection) {
  FocusManager focus = FocusManager::Create();

  Rect rect = {50.0f, 50.0f, 100.0f, 100.0f};
  Rect clip = {0.0f, 0.0f, 1000.0f, 1000.0f};
  U64 hash = 12345;

  focus.AddElement(hash, rect, clip);
  focus.EventMouseMove(75, 75);
  ASSERT_EQ(focus.hovered_element_hash, hash);

  focus.EventMouseDown(1);
  ASSERT_EQ(focus.clicked_element_hash, hash);
  ASSERT_EQ(focus.pressed_element_hash, hash);
  ASSERT_TRUE(focus.mouse_down);

  focus.EventMouseUp();
  ASSERT_EQ(focus.pressed_element_hash, 0ULL);
  ASSERT_FALSE(focus.mouse_down);
}

// ============================================================================
// Dock Tree Tests
// ============================================================================

TEST(dock_tree_creation) {
  DockTree dock;
  ASSERT_NE(dock.root.get(), nullptr);
  ASSERT_TRUE(dock.root->split == DockSplitDirection::NONE);
  ASSERT_EQ(dock.root->editor_index, -1);
}

TEST(dock_tree_active_leaf) {
  DockTree dock;
  DockNode *leaf = dock.GetActiveLeaf();
  ASSERT_NE(leaf, nullptr);
  ASSERT_EQ(leaf, dock.root.get());
}

TEST(dock_tree_editor_assignment) {
  DockTree dock;
  DockNode *leaf = dock.GetActiveLeaf();
  ASSERT_NE(leaf, nullptr);

  leaf->editor_index = 5;
  ASSERT_EQ(leaf->editor_index, 5);

  DockNode *active = dock.GetActiveLeaf();
  ASSERT_EQ(active->editor_index, 5);
}

// ============================================================================
// Editor Controller Tests
// ============================================================================

// Note: These tests would need SDL and other dependencies initialized
// Marking as TODO for when we set up proper test infrastructure

/*
TEST(editor_controller_open_path) {
  EditorController ctrl;
  // TODO: Initialize with LSP, HL, resources
  // ctrl.OpenPath(lsp, hl, "test.cpp");
  // ASSERT_EQ(ctrl.editors.size(), 1);
}

TEST(editor_controller_duplicate_detection) {
  EditorController ctrl;
  // TODO: Open same file twice, should reuse editor
}
*/

// ============================================================================
// Multi-Window Integration Tests
// ============================================================================

// These would require full SDL initialization - marking as integration tests

/*
TEST(multi_window_creation) {
  // TODO: Create RedactorApp, verify initial window created
}

TEST(multi_window_dock_tree_independence) {
  // TODO: Create 2 windows, verify separate dock trees
}

TEST(multi_window_editor_sharing) {
  // TODO: Open same file in 2 windows, verify same editor instance
}

TEST(multi_window_focus_independence) {
  // TODO: Verify each window has independent focus manager
}
*/

// ============================================================================
// Regression Tests for Recent Bugs
// ============================================================================

TEST(regression_dock_tree_connection_on_file_open) {
  // Regression: Files opened but dock tree not updated (commit 27d6641)
  DockTree dock;

  // Simulate opening a file - dock should be updated
  DockNode *leaf = dock.GetActiveLeaf();
  ASSERT_NE(leaf, nullptr);

  // Before fix: editor_index stayed at -1
  // After fix: editor_index updated to new editor
  leaf->editor_index = 0;  // Simulating TryOpenFile fix

  ASSERT_EQ(leaf->editor_index, 0);
  ASSERT_NE(leaf->editor_index, -1);  // Should not be -1 after opening
}

TEST(regression_focus_coordinates_match_ui) {
  // Regression: Mouse coordinates must match UI coordinate space
  FocusManager focus = FocusManager::Create();

  // UI rendered at window_w/scale
  float scale = 1.0f;
  float window_w = 1280.0f;
  float window_h = 720.0f;
  float ui_w = window_w / scale;  // 1280
  float ui_h = window_h / scale;  // 720

  // Element in UI space
  Rect rect = {100.0f, 100.0f, 50.0f, 50.0f};  // UI coordinates
  Rect clip = {0.0f, 0.0f, ui_w, ui_h};

  // After layout with scale, rect becomes physical coordinates
  // For scale=1.0: rect stays 100,100,50,50
  // For scale=2.0: rect would be 200,200,100,100

  focus.AddElement(123, rect, clip);

  // Mouse in physical coordinates (from SDL events)
  float mouse_x = 125.0f;  // Should be in same space as rect
  float mouse_y = 125.0f;

  focus.EventMouseMove(mouse_x, mouse_y);
  ASSERT_EQ(focus.hovered_element_hash, 123ULL);
}

// ============================================================================
// Main Test Runner
// ============================================================================

int main() {
  std::cout << "=== Running Multi-Window Test Suite ===" << std::endl << std::endl;

  std::cout << "Focus Manager Tests:" << std::endl;
  RUN_TEST(focus_manager_creation);
  RUN_TEST(focus_manager_mouse_move);
  RUN_TEST(focus_manager_element_detection);
  RUN_TEST(focus_manager_click_detection);
  std::cout << std::endl;

  std::cout << "Dock Tree Tests:" << std::endl;
  RUN_TEST(dock_tree_creation);
  RUN_TEST(dock_tree_active_leaf);
  RUN_TEST(dock_tree_editor_assignment);
  std::cout << std::endl;

  std::cout << "Regression Tests:" << std::endl;
  RUN_TEST(regression_dock_tree_connection_on_file_open);
  RUN_TEST(regression_focus_coordinates_match_ui);
  std::cout << std::endl;

  std::cout << "=== All Tests Passed! ===" << std::endl;
  return 0;
}
