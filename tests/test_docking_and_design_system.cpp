#include "test_common.hpp"
#include "Redactor/DockTree.hpp"
#include <cassert>
#include <cmath>
#include <vector>

void test_dock_tree_single_leaf()
{
  DockTree tree;
  assert(tree.root != nullptr);
  assert(tree.root->IsLeaf());
  assert(tree.LeafCount() == 1);
  assert(tree.active_leaf_id == 1);

  Rect bounds{0, 0, 1920, 1080};
  tree.Layout(bounds);

  DockNode *active = tree.GetActiveLeaf();
  assert(active != nullptr);
  assert(active->computed_rect.w == 1920);
  assert(active->computed_rect.h == 1080);
}
REGISTER_TEST(test_dock_tree_single_leaf);

void test_dock_tree_horizontal_split()
{
  DockTree tree;
  bool split_ok = tree.Split(tree.active_leaf_id, DockSplitDirection::HORIZONTAL, 0.5f);
  assert(split_ok);
  assert(tree.LeafCount() == 2);
  assert(!tree.root->IsLeaf());
  assert(tree.root->split == DockSplitDirection::HORIZONTAL);

  Rect bounds{0, 0, 1000, 800};
  tree.Layout(bounds);

  auto leaves = tree.GetAllLeaves();
  assert(leaves.size() == 2);
  assert(leaves[0]->computed_rect.w == 500);
  assert(leaves[0]->computed_rect.h == 800);
  assert(leaves[1]->computed_rect.x == 500);
  assert(leaves[1]->computed_rect.w == 500);
  assert(leaves[1]->computed_rect.h == 800);
}
REGISTER_TEST(test_dock_tree_horizontal_split);

void test_dock_tree_nested_splits_and_tabs()
{
  DockTree tree;
  tree.Split(tree.active_leaf_id, DockSplitDirection::HORIZONTAL, 0.6f);

  auto leaves = tree.GetAllLeaves();
  assert(leaves.size() == 2);
  uint64_t left_id = leaves[0]->id;
  uint64_t right_id = leaves[1]->id;

  // Split right pane vertically
  bool vsplit_ok = tree.Split(right_id, DockSplitDirection::VERTICAL, 0.5f);
  assert(vsplit_ok);
  assert(tree.LeafCount() == 3);

  // Add tabs to left pane
  tree.AddTab(left_id, {.id = "tab1", .title = "main.cpp", .file_path = "src/main.cpp"});
  tree.AddTab(left_id, {.id = "tab2", .title = "app.h", .file_path = "src/app.h"});

  DockNode *left_node = tree.FindNode(left_id);
  assert(left_node != nullptr);
  assert(left_node->tabs.size() == 2);
  assert(left_node->active_tab_index == 1); // latest added is active

  tree.SelectTab(left_id, 0);
  assert(left_node->active_tab_index == 0);

  tree.CloseTab(left_id, 0);
  assert(left_node->tabs.size() == 1);
  assert(left_node->tabs[0].title == "app.h");
}
REGISTER_TEST(test_dock_tree_nested_splits_and_tabs);

void test_dock_tree_close_and_merge()
{
  DockTree tree;
  tree.Split(tree.active_leaf_id, DockSplitDirection::HORIZONTAL, 0.5f);
  assert(tree.LeafCount() == 2);

  auto leaves = tree.GetAllLeaves();
  uint64_t leaf_to_close = leaves[1]->id;

  bool closed = tree.CloseLeaf(leaf_to_close);
  assert(closed);
  assert(tree.LeafCount() == 1);
  assert(tree.root->IsLeaf());
}
REGISTER_TEST(test_dock_tree_close_and_merge);

void test_cursor_pulse_animation_invariants()
{
  // Test sinusoidal pulse alpha for various ticks
  for (Uint64 ticks = 0; ticks < 5000; ticks += 50) {
    float pulse = 0.5f + 0.5f * std::sin((float)ticks * 0.007f);
    assert(pulse >= -0.0001f && pulse <= 1.0001f);
    U8 pulse_alpha = (U8)(170.0f + 85.0f * pulse);
    assert(pulse_alpha >= 169 && pulse_alpha <= 255);
  }
}
REGISTER_TEST(test_cursor_pulse_animation_invariants);

void test_dock_tree_divider_hit_test_and_ratio_adjustment()
{
  DockTree tree;
  tree.Split(tree.active_leaf_id, DockSplitDirection::HORIZONTAL, 0.5f);
  Rect bounds{0, 0, 1000, 800};
  tree.Layout(bounds);

  // Split node root computed rect covers bounds
  tree.PropagateRects();

  // Divider is located at x = 500 across y in [0, 800]
  auto hit = tree.FindDividerAt(500.0f, 400.0f, 6.0f);
  assert(hit.has_value());
  assert(hit->direction == DockSplitDirection::HORIZONTAL);

  // Hit test away from divider returns nullopt
  auto miss = tree.FindDividerAt(200.0f, 400.0f, 6.0f);
  assert(!miss.has_value());

  // Dynamically adjust ratio to 0.7f
  DockNode *split_node = tree.FindNode(hit->node_id);
  assert(split_node != nullptr);
  split_node->ratio = 0.7f;
  tree.Layout(bounds);

  auto leaves = tree.GetAllLeaves();
  assert(leaves.size() == 2);
  assert(leaves[0]->computed_rect.w == 700.0f);
  assert(leaves[1]->computed_rect.w == 300.0f);
}
REGISTER_TEST(test_dock_tree_divider_hit_test_and_ratio_adjustment);

