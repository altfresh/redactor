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

#include "UI/Builder.hpp"
#include "UI/Layout.hpp"
#include "UI/Focus.hpp"

void test_tab_view_overflow_scroll()
{
  FocusManager focus = FocusManager::Create();

  struct FrameResult {
    UiBuilderResult ui_res;
    LayoutResult layout_res;
  };

  auto build_frame = [&](FocusManager &f) -> FrameResult {
    UiBuilder ui = UiBuilder::BeginRoot(&f, nullptr, 500.0f, 40.0f);
    ui.BeginRow();
      ui.SetID("titlebar");
      ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());

      // Left buttons (logo, open, etc.)
      ui.BeginRow();
        ui.SetID("logo");
        ui.SetDims(ui.DimPx(30.0f), ui.DimPx(30.0f));
      ui.End();
      ui.BeginRow();
        ui.SetID("btn_open");
        ui.SetDims(ui.DimPx(30.0f), ui.DimPx(30.0f));
      ui.End();

      ui.BeginRow();
        ui.SetID("tab_view");
        ui.SetInteractive(false);
        ui.SetOverflow(UiOverflow::SCROLL, UiOverflow::CLIP);
        ui.SetDims(ui.DimProp(1.0f), ui.DimProp(1.0f));

        for (int i = 0; i < 10; i++) {
          ui.BeginRow();
            ui.SetID(i);
            ui.SetDims(ui.DimAuto(), ui.DimProp(1.0f));
            ui.BeginRow();
              ui.SetDims(ui.DimPx(100.0f), ui.DimPx(30.0f));
            ui.End();
          ui.End();
        }
      ui.End();

      // Right buttons (sidebar, term, min, max, close)
      ui.BeginRow();
        ui.SetID("btn_sidebar");
        ui.SetDims(ui.DimPx(30.0f), ui.DimPx(30.0f));
      ui.End();
      ui.BeginRow();
        ui.SetID("btn_close");
        ui.SetDims(ui.DimPx(30.0f), ui.DimPx(30.0f));
      ui.End();
    ui.End();
    ui.End(); // End root

    UiBuilderResult ui_res = ui.Leak();
    LayoutResult layout_res = Layout(&ui_res, &f, 1.0f);
    for (UZ i = 0; i < layout_res.count; i++) {
      LayoutResultObj *obj = &layout_res.results[i];
      if (obj->element->hash != 0) {
        f.AddElement(obj->element->hash, obj->rect, obj->clip_rect);
      }
    }
    return {std::move(ui_res), std::move(layout_res)};
  };

  // Frame 1
  FrameResult fr1 = build_frame(focus);

  // Mouse over tab_view (at x=250, y=20)
  focus.EventMouseMove(250, 20);
  focus.EventMouseWheel(-1.0f); // scroll down (should scroll right by 20px)

  // Frame 2
  focus.Clear();
  FrameResult fr2 = build_frame(focus);
  LayoutResult &lr2 = fr2.layout_res;

  LayoutResultObj *tab_view_obj = nullptr;
  for (UZ i = 0; i < lr2.count; i++) {
    if (lr2.results[i].element->id == "tab_view") {
      tab_view_obj = &lr2.results[i];
      break;
    }
  }
  assert(tab_view_obj != nullptr);

  FocusElement *fe = focus.Get(tab_view_obj->element->hash);
  assert(fe != nullptr);
  LayoutResultObj *first_tab = tab_view_obj->child;
  assert(first_tab != nullptr);

  // Scroll down with vertical wheel shifted tabs left by 20px (from x=60 to x=40)
  assert(fe->scroll.x == -20.0f);
  assert(first_tab->rect.x == 40.0f);

  // Test touchpad / horizontal scroll (delta_x = -2.0f, delta_y = 0)
  focus.EventMouseMove(250, 20);
  focus.EventMouseWheel(0.0f, -2.0f); // -2 * 20 = -40 additional scroll

  // Frame 3
  focus.Clear();
  FrameResult fr3 = build_frame(focus);
  LayoutResultObj *tab_view_obj3 = nullptr;
  for (UZ i = 0; i < fr3.layout_res.count; i++) {
    if (fr3.layout_res.results[i].element->id == "tab_view") {
      tab_view_obj3 = &fr3.layout_res.results[i];
      break;
    }
  }
  assert(tab_view_obj3 != nullptr);
  FocusElement *fe3 = focus.Get(tab_view_obj3->element->hash);
  assert(fe3 != nullptr);
  assert(fe3->scroll.x == -60.0f);
  assert(tab_view_obj3->child->rect.x == 0.0f);
}
REGISTER_TEST(test_tab_view_overflow_scroll);


