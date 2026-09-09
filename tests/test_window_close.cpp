#include "test_common.hpp"
#include <vector>
#include <memory>
#include <algorithm>
#include <cassert>

// ============================================================================
// Window Close Behavior Tests
//
// These test the pending_close erase pattern from Boot_Redactor.cpp and
// the CloseWindow quit logic from RedactorApp.cpp without requiring SDL.
// ============================================================================

struct MockWindow {
  int id;
  bool pending_close = false;
};

// Simulate the pending_close erase loop from SDL_AppIterate
static void ProcessPendingCloses(std::vector<std::unique_ptr<MockWindow>> &windows) {
  for (auto it = windows.begin(); it != windows.end(); ) {
    if ((*it)->pending_close) {
      it = windows.erase(it);
    } else {
      ++it;
    }
  }
}

void test_pending_close_erases_only_flagged_window()
{
  std::vector<std::unique_ptr<MockWindow>> windows;
  windows.push_back(std::make_unique<MockWindow>(MockWindow{1}));
  windows.push_back(std::make_unique<MockWindow>(MockWindow{2}));
  windows.push_back(std::make_unique<MockWindow>(MockWindow{3}));

  // Mark only window 2 for closing
  windows[1]->pending_close = true;

  ProcessPendingCloses(windows);

  assert(windows.size() == 2);
  assert(windows[0]->id == 1);
  assert(windows[1]->id == 3);
}
REGISTER_TEST(test_pending_close_erases_only_flagged_window);

void test_pending_close_multiple_windows()
{
  std::vector<std::unique_ptr<MockWindow>> windows;
  windows.push_back(std::make_unique<MockWindow>(MockWindow{1}));
  windows.push_back(std::make_unique<MockWindow>(MockWindow{2}));
  windows.push_back(std::make_unique<MockWindow>(MockWindow{3}));

  // Mark first and last for closing
  windows[0]->pending_close = true;
  windows[2]->pending_close = true;

  ProcessPendingCloses(windows);

  assert(windows.size() == 1);
  assert(windows[0]->id == 2);
}
REGISTER_TEST(test_pending_close_multiple_windows);

void test_pending_close_last_window_empties_vector()
{
  std::vector<std::unique_ptr<MockWindow>> windows;
  windows.push_back(std::make_unique<MockWindow>(MockWindow{1}));

  windows[0]->pending_close = true;

  ProcessPendingCloses(windows);

  assert(windows.empty());
}
REGISTER_TEST(test_pending_close_last_window_empties_vector);

void test_pending_close_no_flags_keeps_all()
{
  std::vector<std::unique_ptr<MockWindow>> windows;
  windows.push_back(std::make_unique<MockWindow>(MockWindow{1}));
  windows.push_back(std::make_unique<MockWindow>(MockWindow{2}));

  ProcessPendingCloses(windows);

  assert(windows.size() == 2);
}
REGISTER_TEST(test_pending_close_no_flags_keeps_all);

void test_close_window_only_quits_when_last()
{
  // Simulate RedactorApp::CloseWindow logic
  struct MockApp {
    std::vector<int> window_ids;
    bool quit = false;

    void CloseWindow(int id) {
      window_ids.erase(
        std::remove(window_ids.begin(), window_ids.end(), id),
        window_ids.end());
      if (window_ids.empty()) quit = true;
    }
  };

  MockApp app;
  app.window_ids = {1, 2, 3};

  // Close first window - should NOT quit
  app.CloseWindow(1);
  assert(!app.quit);
  assert(app.window_ids.size() == 2);

  // Close second window - should NOT quit
  app.CloseWindow(2);
  assert(!app.quit);
  assert(app.window_ids.size() == 1);

  // Close last window - SHOULD quit
  app.CloseWindow(3);
  assert(app.quit);
  assert(app.window_ids.empty());
}
REGISTER_TEST(test_close_window_only_quits_when_last);

void test_unsaved_prompt_only_on_last_window()
{
  // The unsaved prompt should only appear when closing the last window
  // and there are dirty editors. Matches the condition:
  //   if (app->windows.size() <= 1 && app->editor_controller.IsDirty())

  auto should_prompt = [](int window_count, bool is_dirty) {
    return window_count <= 1 && is_dirty;
  };

  // Multiple windows: no prompt regardless of dirty state
  assert(!should_prompt(3, true));
  assert(!should_prompt(2, true));
  assert(!should_prompt(3, false));

  // Last window + dirty: prompt
  assert(should_prompt(1, true));

  // Last window + clean: no prompt
  assert(!should_prompt(1, false));
}
REGISTER_TEST(test_unsaved_prompt_only_on_last_window);

void test_app_iterate_continues_after_close()
{
  // After erasing closed windows, SDL_AppIterate should return
  // SDL_APP_SUCCESS only when ALL windows are gone.
  // Simulates the logic from Boot_Redactor.cpp.

  std::vector<std::unique_ptr<MockWindow>> windows;
  windows.push_back(std::make_unique<MockWindow>(MockWindow{1}));
  windows.push_back(std::make_unique<MockWindow>(MockWindow{2}));

  // Close one window
  windows[0]->pending_close = true;
  ProcessPendingCloses(windows);

  // Should continue (one window remains)
  assert(!windows.empty());

  // Close the remaining window
  windows[0]->pending_close = true;
  ProcessPendingCloses(windows);

  // Now should quit
  assert(windows.empty());
}
REGISTER_TEST(test_app_iterate_continues_after_close);
