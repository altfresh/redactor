#include "test_common.hpp"
#include "Redactor/Button.hpp"
#include "Redactor/DockTree.hpp"
#include <cassert>
#include <cmath>
#include <vector>

void test_dock_tree_single_leaf()
{
  DockTree tree;
  assert(tree.root);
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
  tree.AddTab(left_id, 0);
  tree.AddTab(left_id, 1);

  DockNode *left_node = tree.FindNode(left_id);
  assert(left_node != nullptr);
  assert(left_node->tabs.size() == 2);
  assert(left_node->active_tab_index == 1); // latest added is active

  tree.SelectTab(left_id, 0);
  assert(left_node->active_tab_index == 0);

  tree.CloseTab(left_id, 0);
  assert(left_node->tabs.size() == 1);
  assert(left_node->tabs[0] == 1);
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

void test_dock_tree_reorder_tab_same_leaf_keeps_dragged_tab_active()
{
  // Regression test: reordering tabs within one leaf used to move the
  // right tab but activate the wrong one — it reused the old
  // active_tab_index as a raw array index after the reorder had already
  // shifted everything else's position, so it silently pointed at
  // whatever tab landed there instead of the one actually dragged.
  DockTree tree;
  uint64_t leaf_id = tree.active_leaf_id;
  tree.AddTab(leaf_id, 0); // A
  tree.AddTab(leaf_id, 1); // B — AddTab makes the newest tab active

  DockNode *leaf = tree.FindNode(leaf_id);
  assert(leaf->tabs.size() == 2);
  assert(leaf->active_tab_index == 1);
  assert(leaf->editor_index == 1); // B

  // Drag B (position 1) to before A (position 0).
  assert(tree.ReorderTab(leaf_id, 1, leaf_id, 0));

  assert(leaf->tabs.size() == 2);
  assert(leaf->tabs[0] == 1); // B
  assert(leaf->tabs[1] == 0); // A
  assert(leaf->active_tab_index == 0);
  assert(leaf->editor_index == 1); // still B, not A
}
REGISTER_TEST(test_dock_tree_reorder_tab_same_leaf_keeps_dragged_tab_active);

void test_dock_tree_reorder_tab_cross_leaf_moves_and_activates()
{
  DockTree tree;
  tree.Split(tree.active_leaf_id, DockSplitDirection::HORIZONTAL, 0.5f);
  auto leaves = tree.GetAllLeaves();
  uint64_t left_id = leaves[0]->id;
  uint64_t right_id = leaves[1]->id;

  tree.AddTab(left_id, 0);
  tree.AddTab(left_id, 1);
  tree.AddTab(right_id, 2);

  DockNode *left = tree.FindNode(left_id);
  DockNode *right = tree.FindNode(right_id);

  bool from_emptied = true; // sentinel — must come back false
  assert(tree.ReorderTab(left_id, 0, right_id, (int)right->tabs.size(), &from_emptied));
  assert(!from_emptied);

  assert(left->tabs.size() == 1);
  assert(left->tabs[0] == 1);
  assert(right->tabs.size() == 2);
  assert(right->tabs[1] == 0);
  assert(right->active_tab_index == 1);
  assert(right->editor_index == 0);
}
REGISTER_TEST(test_dock_tree_reorder_tab_cross_leaf_moves_and_activates);

void test_dock_tree_reorder_tab_reports_source_leaf_emptied()
{
  // Dragging a leaf's last tab elsewhere leaves it an empty leaf, which
  // DockTree itself won't auto-close (it can't tell "the last leaf" from
  // "one of several" without seeing the rest of the tree) — but it does
  // report the emptying so a caller who can see the whole tree/window
  // knows to clean it up.
  DockTree tree;
  tree.Split(tree.active_leaf_id, DockSplitDirection::HORIZONTAL, 0.5f);
  auto leaves = tree.GetAllLeaves();
  uint64_t left_id = leaves[0]->id;
  uint64_t right_id = leaves[1]->id;

  tree.AddTab(left_id, 0); // left's only tab
  tree.AddTab(right_id, 1);

  bool from_emptied = false;
  assert(tree.ReorderTab(left_id, 0, right_id, 0, &from_emptied));
  assert(from_emptied);

  DockNode *left = tree.FindNode(left_id);
  assert(left->tabs.empty());
  assert(left->editor_index == -1);
}
REGISTER_TEST(test_dock_tree_reorder_tab_reports_source_leaf_emptied);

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
#include "Redactor/DropdownMenu.hpp"
#include "Services/CommandRegistry.hpp"
#include "Redactor/Keymap.hpp"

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
    LayoutResult layout_res;
    Layout(&ui_res, &f, 1.0f, &layout_res);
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

void test_menu_bar_keyboard_navigation()
{
  MenuBarState mb;
  DropdownSection file_sec;
  file_sec.title = "File";
  file_sec.items = {
    DropdownItem::Action("New File", "workbench.action.newFile", "Ctrl+N", true),
    DropdownItem::Separator(),
    DropdownItem::Action("Disabled Item", "noop", "", false),
    DropdownItem::Action("Save", "workbench.action.saveFile", "Ctrl+S", true),
  };

  DropdownSection edit_sec;
  edit_sec.title = "Edit";
  edit_sec.items = {
    DropdownItem::Action("Undo", "editor.action.undo", "Ctrl+Z", true),
    DropdownItem::Action("Redo", "editor.action.redo", "Ctrl+Shift+Z", true),
  };

  mb.sections = {file_sec, edit_sec};
  assert(!mb.IsOpen());

  // Open File menu without initial selection
  mb.OpenMenu(0, false);
  assert(mb.IsOpen());
  assert(mb.active_menu == 0);
  assert(mb.selected_item == -1);
  assert(mb.GetSelectedItem() == nullptr);

  // Down arrow selects first enabled item ("New File" at 0)
  mb.NextItem();
  assert(mb.selected_item == 0);
  assert(mb.GetSelectedItem() != nullptr);
  assert(mb.GetSelectedItem()->label == "New File");

  // Down arrow skips separator (1) and disabled item (2), landing on "Save" (3)
  mb.NextItem();
  assert(mb.selected_item == 3);
  assert(mb.GetSelectedItem()->label == "Save");

  // Down arrow wraps back to 0
  mb.NextItem();
  assert(mb.selected_item == 0);

  // Up arrow wraps back to 3
  mb.PrevItem();
  assert(mb.selected_item == 3);

  // Right arrow switches to Edit menu and selects its first enabled item ("Undo" at 0)
  mb.NextMenu();
  assert(mb.active_menu == 1);
  assert(mb.selected_item == 0);
  assert(mb.GetSelectedItem()->label == "Undo");

  // Left arrow wraps back to File menu
  mb.PrevMenu();
  assert(mb.active_menu == 0);
  assert(mb.selected_item == 0);

  // Close resets state
  mb.Close();
  assert(!mb.IsOpen());
  assert(mb.active_menu == -1);
  assert(mb.selected_item == -1);
}
REGISTER_TEST(test_menu_bar_keyboard_navigation);

void test_dropdown_menu_over_background()
{
  FocusManager focus = FocusManager::Create();
  int selected = -1;
  bool item_clicked = false;
  bool bg_button_clicked = false;

  auto build_frame = [&](FocusManager &f) {
    UiBuilder ui = UiBuilder::BeginRoot(&f, nullptr, 600.0f, 400.0f);
    ui.BeginScreen();
    ui.SetDims(ui.DimProp(1.0f), ui.DimProp(1.0f));

    // Background screen with a small 20x20 button at (50, 50)
    ui.BeginScreen();
      ui.SetDims(ui.DimProp(1.0f), ui.DimProp(1.0f));
      ui.SetPadding(50.0f, 50.0f);
      ui.BeginRow();
        ui.SetID("tiny_bg_close_btn");
        ui.SetDims(ui.DimPx(20.0f), ui.DimPx(20.0f));
        ui.SetPointerCursor();
        if (ui.IsClicked()) bg_button_clicked = true;
      ui.End();
    ui.End();

    // Overlay screen with DropdownMenu at (40, 34) overlapping (50, 50)
    ui.BeginScreen();
      ui.SetDims(ui.DimProp(1.0f), ui.DimProp(1.0f));
      ui.SetPadding(40.0f, 34.0f);
      {
        DropdownMenu dropdown(ui, nullptr, 240.0f);
        if (dropdown.AddItem(DropdownItem::Action("New File", "workbench.action.newFile", "Ctrl+N", true), 0, selected)) {
          item_clicked = true;
        }
        dropdown.AddSeparator();
        dropdown.AddItem(DropdownItem::Action("Save", "workbench.action.saveFile", "Ctrl+S", true), 2, selected);
      }
    ui.End();

    ui.End(); // End outer screen
    ui.End(); // End root

    UiBuilderResult ui_res = ui.Leak();
    LayoutResult layout_res;
    Layout(&ui_res, &f, 1.0f, &layout_res);
    for (UZ i = 0; i < layout_res.count; i++) {
      LayoutResultObj *obj = &layout_res.results[i];
      if (obj->element->hash != 0) {
        f.AddElement(obj->element->hash, obj->rect, obj->clip_rect, i); // in draw order, as the app does
      }
    }
  };

  // Frame 1: register rects
  build_frame(focus);

  // Move mouse to (55, 52), which is inside both tiny_bg_close_btn (50..70, 50..70)
  // and the first dropdown menu item (40..280, 38..64).
  // The dropdown is drawn after the button, so it is on top and wins even though it is larger.
  focus.EventMouseMove(55, 52);
  focus.EventMouseDown(1);
  focus.EventMouseUp();

  // Frame 2: resolve hover and click
  focus.Clear();
  build_frame(focus);

  assert(selected == 0);
  assert(item_clicked);
  assert(!bg_button_clicked);
}
REGISTER_TEST(test_dropdown_menu_over_background);

// A row wider than the panel's minimum widens the panel instead of overflowing it.
void test_dropdown_menu_fits_wide_items()
{
  FocusManager focus = FocusManager::Create();
  int selected = -1;

  UiBuilder ui = UiBuilder::BeginRoot(&focus, nullptr, 1000.0f, 400.0f);
  ui.BeginScreen();
    ui.SetDims(ui.DimProp(1.0f), ui.DimProp(1.0f));
    ui.SetPadding(40.0f, 34.0f);
    {
      DropdownMenu dropdown(ui, nullptr, 280.0f);
      dropdown.AddItem(DropdownItem::Action("Short", "a", "Ctrl+N", true), 0, selected);
      dropdown.AddItem(DropdownItem::Action("Start / Continue Debugging Session", "b", "Ctrl+Shift+Alt+F5", true), 1, selected);
    }
  ui.End();
  ui.End(); // End root

  UiBuilderResult ui_res = ui.Leak();
  LayoutResult layout_res;
  Layout(&ui_res, &focus, 1.0f, &layout_res);

  LayoutResultObj *panel = nullptr;
  for (UZ i = 0; i < layout_res.count; i++) {
    if (layout_res.results[i].element->id == "dropdown_menu") panel = &layout_res.results[i];
  }
  assert(panel != nullptr);
  F32 widest_row = 0.0f;
  for (LayoutResultObj *row = panel->child; row; row = row->next) {
    F32 row_right = row->rect.x + row->rect.w;
    assert(row_right <= panel->rect.x + panel->rect.w);
    widest_row = Math::Max(widest_row, row->rect.w);
    // Each row's shortcut (its last child) ends inside the row.
    LayoutResultObj *last = row->child;
    while (last && last->next) last = last->next;
    if (last) assert(last->rect.x + last->rect.w <= row_right);
  }
  assert(panel->rect.w > 280.0f);
  // Rows still stretch to the panel's width, so their highlights line up.
  for (LayoutResultObj *row = panel->child; row; row = row->next) {
    if (row->element->id.starts_with("dropdown_item_")) assert(row->rect.w == widest_row);
  }

  // A narrow menu keeps the minimum width.
  UiBuilder ui2 = UiBuilder::BeginRoot(&focus, nullptr, 1000.0f, 400.0f);
  ui2.BeginScreen();
    ui2.SetDims(ui2.DimProp(1.0f), ui2.DimProp(1.0f));
    {
      DropdownMenu dropdown(ui2, nullptr, 280.0f);
      dropdown.AddItem(DropdownItem::Action("Short", "a", "Ctrl+N", true), 0, selected);
    }
  ui2.End();
  ui2.End(); // End root
  UiBuilderResult ui_res2 = ui2.Leak();
  LayoutResult layout_res2;
  Layout(&ui_res2, &focus, 1.0f, &layout_res2);
  for (UZ i = 0; i < layout_res2.count; i++) {
    if (layout_res2.results[i].element->id == "dropdown_menu") assert(layout_res2.results[i].rect.w == 280.0f);
  }
}
REGISTER_TEST(test_dropdown_menu_fits_wide_items);

void test_default_menu_bar_shortcuts_and_commands()
{
  CommandRegistry reg;
  reg.Register({
    .id = "workbench.action.newFile",
    .title = "New File",
    .category = "File",
    .default_shortcut = "Ctrl+N",
    .execute = [](CommandContext &) { return true; }
  });
  reg.Register({
    .id = "workbench.action.saveFile",
    .title = "Save File",
    .category = "File",
    .default_shortcut = "Ctrl+S",
    .execute = [](CommandContext &) { return true; },
    .is_enabled = [](const CommandContext &) { return false; }
  });

  Keymap keys;
  keys.Build(reg.GetAll(), {{"workbench.action.newFile", "Ctrl+Alt+N"}});

  CommandContext ctx;
  auto sections = BuildDefaultMenuBar(reg, keys, ctx, 2);
  assert(sections.size() == 6);
  assert(sections[0].title == "File");
  assert(sections[1].title == "Edit");
  assert(sections[2].title == "View");
  assert(sections[3].title == "Go");
  assert(sections[4].title == "Terminal");
  assert(sections[5].title == "Help");

  // Verify custom keybinding override is reflected in File -> New File
  assert(!sections[0].items.empty());
  assert(sections[0].items[0].command_id == "workbench.action.newFile");
  assert(sections[0].items[0].shortcut == "Ctrl+Alt+N");
  assert(sections[0].items[0].enabled == true);

  // Verify disabled state from Command::is_enabled is reflected in File -> Save
  bool found_save = false;
  for (const auto &it : sections[0].items) {
    if (it.command_id == "workbench.action.saveFile") {
      found_save = true;
      assert(it.shortcut == "Ctrl+S");
      assert(it.enabled == false);
    }
  }
  assert(found_save);

  // Not registered here: shown disabled, Copy with the key the editor handles itself
  for (const auto &it : sections[1].items) {
    if (it.command_id == "editor.action.copy") {
      assert(it.enabled == false);
      assert(it.shortcut == "Ctrl+C");
    }
  }
}
REGISTER_TEST(test_default_menu_bar_shortcuts_and_commands);




// A scrolling column with a fixed height scrolls through all its children
// (it used to count only its own height as content, and couldn't scroll).
void test_layout_fixed_height_scroll()
{
  FocusManager focus = FocusManager::Create();
  auto frame = [&]() {
    UiBuilder ui = UiBuilder::BeginRoot(&focus, nullptr, 400.0f, 400.0f);
    ui.BeginColumn();
      ui.SetID("box");
      ui.SetDims(ui.DimPx(200.0f), ui.DimPx(100.0f));
      ui.SetPadding(5, 5);
      ui.SetOverflow(UiOverflow::CLIP, UiOverflow::SCROLL);
      ui.BeginColumn(); // one auto-height child holding the rows
        ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
        for (int i = 0; i < 10; i++) {
          ui.BeginRow();
            ui.SetDims(ui.DimPx(50.0f), ui.DimPx(30.0f));
          ui.End();
        }
      ui.End();
    ui.End();
    ui.End();
    UiBuilderResult ui_res = ui.Leak();
    LayoutResult layout_res;
    Layout(&ui_res, &focus, 1.0f, &layout_res);
    for (UZ i = 0; i < layout_res.count; i++) {
      LayoutResultObj *obj = &layout_res.results[i];
      if (obj->element->hash != 0) focus.AddElement(obj->element->hash, obj->rect, obj->clip_rect);
    }
    U64 hash = 0;
    for (UZ i = 0; i < layout_res.count; i++) {
      if (layout_res.results[i].element->id == "box") hash = layout_res.results[i].element->hash;
    }
    return hash;
  };
  U64 box = frame();
  FocusElement *el = focus.Get(box);
  assert(el);
  // 10 rows of 30 in 90 (100 less the padding).
  assert(el->scroll_max.y == 300.0f - 90.0f);
}
REGISTER_TEST(test_layout_fixed_height_scroll);

// A clipping element wholly outside its parent's clip (a text input scrolled out
// of a panel) clips its children to nothing, not to its own rect: they used to
// draw outside the panel.
void test_layout_nested_clip_outside_parent()
{
  FocusManager focus = FocusManager::Create();
  UiBuilder ui = UiBuilder::BeginRoot(&focus, nullptr, 400.0f, 400.0f);
  ui.BeginColumn();
    ui.SetDims(ui.DimPx(200.0f), ui.DimPx(100.0f));
    ui.SetOverflow(UiOverflow::CLIP, UiOverflow::CLIP);
    ui.BeginRow();
      ui.SetDims(ui.DimPx(50.0f), ui.DimPx(300.0f));
    ui.End();
    ui.BeginRow();
      ui.SetDims(ui.DimPx(100.0f), ui.DimPx(30.0f));
      ui.SetOverflow(UiOverflow::SCROLL, UiOverflow::CLIP);
      ui.BeginRow();
        ui.SetID("inner_text");
        ui.SetDims(ui.DimPx(80.0f), ui.DimPx(20.0f));
      ui.End();
    ui.End();
  ui.End();
  ui.End();
  UiBuilderResult ui_res = ui.Leak();
  LayoutResult layout_res;
  Layout(&ui_res, &focus, 1.0f, &layout_res);
  bool found = false;
  for (UZ i = 0; i < layout_res.count; i++) {
    LayoutResultObj *obj = &layout_res.results[i];
    if (obj->element->id != "inner_text") continue;
    found = true;
    assert(obj->clipped);
    assert(obj->clip_rect.w <= 0.0f || obj->clip_rect.h <= 0.0f);
  }
  assert(found);
}
REGISTER_TEST(test_layout_nested_clip_outside_parent);

// Hover goes to the smallest interactive element under the mouse (a button
// over the panel it sits in); a click focuses and presses what's hovered,
// and letting go releases it. Mouse and element rects share pixel space.
void test_focus_hover_and_click()
{
  FocusManager focus = FocusManager::Create();
  Rect clip = {0, 0, 1000, 1000};
  U64 panel = 1, button = 2, overlay = 3;
  focus.AddElement(panel, {0, 0, 400, 400}, clip);
  focus.AddElement(button, {50, 50, 100, 40}, clip);
  focus.AddElement(overlay, {60, 60, 10, 10}, clip);
  focus.SetInteractive(overlay, false); // drawn on top, but not for the mouse

  focus.EventMouseMove(65, 65);
  assert(focus.mouse_x == 65 && focus.mouse_y == 65);
  assert(focus.IsHovered(button)); // not the panel around it, nor the overlay
  focus.EventMouseMove(300, 300);
  assert(focus.IsHovered(panel));
  focus.EventMouseMove(700, 700);
  assert(focus.hovered_element_hash == 0);

  focus.EventMouseMove(100, 70);
  focus.EventMouseDown(2);
  assert(focus.IsClicked(button) && focus.IsPressed(button) && focus.IsFocused(button));
  assert(focus.click_count == 2 && focus.mouse_down);
  focus.EventMouseUp();
  assert(!focus.IsPressed(button) && focus.IsFocused(button));

  // Clipped: only the visible part of an element is under the mouse.
  focus.AddElement(4, {900, 900, 200, 200}, {0, 0, 950, 950});
  focus.EventMouseMove(940, 940);
  assert(focus.IsHovered(4));
  focus.EventMouseMove(990, 990);
  assert(!focus.IsHovered(4));
}
REGISTER_TEST(test_focus_hover_and_click);

// A page in a hidden tab isn't drawn, so its focus element goes after a few
// frames; marked keep_scroll, it comes back scrolled where it was. Others
// (a popup reopened on new content) start at the top.
void test_focus_keep_scroll()
{
  FocusManager focus = FocusManager::Create();
  U64 page = 1, popup = 2;
  focus.GetOrCreate(page).keep_scroll = true;
  focus.GetOrCreate(page).scroll.y = -300;
  focus.GetOrCreate(popup).scroll.y = -50;

  for (int frame = 0; frame < 5; frame++) focus.Clear(); // neither drawn
  assert(focus.Get(page) == nullptr && focus.Get(popup) == nullptr);

  assert(focus.GetOrCreate(page).scroll.y == -300);
  assert(focus.GetOrCreate(page).keep_scroll); // and keeps it next time
  assert(focus.GetOrCreate(popup).scroll.y == 0);
  assert(focus.kept_scroll.empty());
}
REGISTER_TEST(test_focus_keep_scroll);

// A view drawn twice in a frame (Settings in the sidebar and in a tab) gets
// other IDs for the copy drawn under a UiIdScope: before, a click on one
// copy's toggle counted in both, and the two scrolled together.
void test_ui_id_scope()
{
  FocusManager focus = FocusManager::Create();
  UiBuilder ui = UiBuilder::BeginRoot(&focus, nullptr, 500.0f, 400.0f);
  // A toggle, inside an unnamed row (whose children's IDs start afresh),
  // and a named child of it (which chains from its parent's).
  auto put_view = [&](U64 &toggle, U64 &knob) {
    ui.BeginRow();
      ui.BeginRow();
        ui.SetID("toggle_word_wrap");
        toggle = ui.current->hash;
        ui.BeginRow();
          ui.SetID("knob");
          knob = ui.current->hash;
        ui.End();
      ui.End();
    ui.End();
  };
  U64 tab_toggle, tab_knob, side_toggle, side_knob, after_toggle, after_knob;
  put_view(tab_toggle, tab_knob);
  {
    UiIdScope scope(ui, "sidebar");
    put_view(side_toggle, side_knob);
  }
  put_view(after_toggle, after_knob);

  assert(tab_toggle == Fnv64::HashStr(Fnv64::HashInit(), "toggle_word_wrap")); // unscoped IDs unchanged
  assert(side_toggle != tab_toggle && side_knob != tab_knob);
  assert(after_toggle == tab_toggle && after_knob == tab_knob); // the scope ended
  assert(ui.id_scope == 0);
  ui.End(); // the root
  UiBuilderResult result = ui.Leak();
  (void)result;
}
REGISTER_TEST(test_ui_id_scope);

void test_button_overload_resolution()
{
  assert(TTF_Init());
  ResLoader loader = ResLoader::Create();
  loader.AddFont("font.ui", "assets/uifont.ttf", 20);
  loader.AddFont("font.sidebar", "assets/uifont.ttf", 20);
  loader.AddFont("font.git", "assets/uifont.ttf", 20);
  loader.Load(nullptr);
  ResourcePack &res_pack = loader.pack;

  FocusManager focus = FocusManager::Create();
  UiArena arena;
  UiBuilder ui = UiBuilder::BeginRoot(&focus, &res_pack, 400.0f, 300.0f, &arena);

  // 1. Single argument (id only)
  Button(ui, "Save");
  // 2. id + bool highlighted
  Button(ui, "HighlightBtn", true);
  // 3. id + bool highlighted + custom font
  Button(ui, "CustomFontBtn", false, "font.sidebar");
  // 4. Issue #365: id + label (string literal)
  Button(ui, "btn_compare_id", "Compare Files");
  // 5. id + label + highlighted
  Button(ui, "btn_merge_id", "Merge PR", true);
  // 6. id + label + highlighted + custom font
  Button(ui, "btn_fetch_id", "Fetch Remote", false, "font.git");

  ui.End();
  UiBuilderResult res = ui.Leak();

  assert(res.root != nullptr);
  UiBuilderElement *btn1 = res.root->child;
  assert(btn1 != nullptr);
  assert(btn1->id == "Save");
  assert(btn1->child != nullptr);
  assert(btn1->child->text == "Save");
  assert(btn1->child->resource == "font.ui");
  assert(btn1->color_top == Th(0x444444FF));

  UiBuilderElement *btn2 = btn1->next;
  assert(btn2 != nullptr);
  assert(btn2->id == "HighlightBtn");
  assert(btn2->child != nullptr);
  assert(btn2->child->text == "HighlightBtn");
  assert(btn2->color_top == Th(0x6688CCFF));

  UiBuilderElement *btn3 = btn2->next;
  assert(btn3 != nullptr);
  assert(btn3->id == "CustomFontBtn");
  assert(btn3->child != nullptr);
  assert(btn3->child->text == "CustomFontBtn");
  assert(btn3->child->resource == "font.sidebar");
  assert(btn3->color_top == Th(0x444444FF));

  // Issue #365 check: previously this had id="btn_compare_id", text="btn_compare_id", color_top=Th(0x6688CCFF)
  UiBuilderElement *btn4 = btn3->next;
  assert(btn4 != nullptr);
  assert(btn4->id == "btn_compare_id");
  assert(btn4->child != nullptr);
  assert(btn4->child->text == "Compare Files");
  assert(btn4->child->resource == "font.ui");
  assert(btn4->color_top == Th(0x444444FF));

  UiBuilderElement *btn5 = btn4->next;
  assert(btn5 != nullptr);
  assert(btn5->id == "btn_merge_id");
  assert(btn5->child != nullptr);
  assert(btn5->child->text == "Merge PR");
  assert(btn5->color_top == Th(0x6688CCFF));

  UiBuilderElement *btn6 = btn5->next;
  assert(btn6 != nullptr);
  assert(btn6->id == "btn_fetch_id");
  assert(btn6->child != nullptr);
  assert(btn6->child->text == "Fetch Remote");
  assert(btn6->child->resource == "font.git");
  assert(btn6->color_top == Th(0x444444FF));

  loader.Destroy();
}
REGISTER_TEST(test_button_overload_resolution);
