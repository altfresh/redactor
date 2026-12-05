#include "test_common.hpp"
#include "UI/Builder.hpp"
#include "UI/Focus.hpp"
#include <cassert>

static UZ Children(UiBuilderElement *e)
{
  UZ n = 0;
  for (UiBuilderElement *c = e->child; c; c = c->next) n++;
  return n;
}

void test_ui_builder_balanced_frame()
{
  FocusManager focus = FocusManager::Create();
  UiBuilder ui = UiBuilder::BeginRoot(&focus, nullptr, 400, 300);
    ui.BeginColumn();
      ui.BeginRow();
      ui.End();
    ui.End();
  ui.End();
  assert(!ui.Unbalanced());
}

void test_ui_builder_missing_end_is_reported()
{
  FocusManager focus = FocusManager::Create();
  UiBuilder ui = UiBuilder::BeginRoot(&focus, nullptr, 400, 300);
    ui.BeginColumn();
      ui.BeginRow();  // never ended
    ui.End();
  ui.End();
  assert(ui.Unbalanced() && ui.open_depth == 1);
}

void test_ui_builder_extra_end_keeps_the_frame()
{
  FocusManager focus = FocusManager::Create();
  UiBuilder ui = UiBuilder::BeginRoot(&focus, nullptr, 400, 300);
  UiBuilderElement *root = ui.result.root;
    ui.BeginColumn();
    ui.End();
    ui.End();  // closes the root early
    ui.End();  // nothing open: ignored
    // Before, this Begin replaced the root and the column was lost.
    ui.BeginRow();
    ui.End();
  ui.End();
  assert(ui.result.root == root);
  assert(Children(root) == 2);
  assert(ui.stray_ends == 1 && ui.reopened_root == 1 && ui.Unbalanced());
}

REGISTER_TEST(test_ui_builder_balanced_frame);
REGISTER_TEST(test_ui_builder_missing_end_is_reported);
REGISTER_TEST(test_ui_builder_extra_end_keeps_the_frame);
