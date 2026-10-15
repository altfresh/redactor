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

void test_agent_panel_drop_file_routing()
{
  struct Rect { float x = 0, y = 0, w = 0, h = 0; };
  struct MockLayout {
    bool show_sidebar = true;
    bool show_sidebar_panel = true;
    Rect sidebar_panel_rect = {40.0f, 0.0f, 360.0f, 800.0f};
    float sidebar_edge_x = 400.0f;
  };

  enum class MockSidebarView { AGENT, FILE_TREE, OUTLINE };

  auto is_over_agent = [](bool agent_only, int win_w, int win_h, const MockLayout &layout, MockSidebarView view, const std::string &sidebar_side, float x, float y) -> bool {
    if (agent_only) {
      return x >= 0 && x <= (float)win_w && y >= 0 && y <= (float)win_h;
    }
    if (!layout.show_sidebar || !layout.show_sidebar_panel || view != MockSidebarView::AGENT) {
      return false;
    }
    if (layout.sidebar_panel_rect.w > 0 && layout.sidebar_panel_rect.h > 0) {
      return x >= layout.sidebar_panel_rect.x &&
             x <= layout.sidebar_panel_rect.x + layout.sidebar_panel_rect.w &&
             y >= layout.sidebar_panel_rect.y &&
             y <= layout.sidebar_panel_rect.y + layout.sidebar_panel_rect.h;
    }
    if (sidebar_side == "right") {
      return x >= layout.sidebar_edge_x;
    } else {
      return x <= layout.sidebar_edge_x;
    }
  };

  MockLayout layout;
  // 1. Sidebar is Agent, drop inside sidebar panel
  assert(is_over_agent(false, 1200, 800, layout, MockSidebarView::AGENT, "left", 100.0f, 200.0f));
  // 2. Drop in editor area outside sidebar
  assert(!is_over_agent(false, 1200, 800, layout, MockSidebarView::AGENT, "left", 500.0f, 200.0f));
  // 3. Drop when sidebar is File Tree instead of Agent
  assert(!is_over_agent(false, 1200, 800, layout, MockSidebarView::FILE_TREE, "left", 100.0f, 200.0f));
  // 4. Drop when sidebar panel is hidden
  layout.show_sidebar_panel = false;
  assert(!is_over_agent(false, 1200, 800, layout, MockSidebarView::AGENT, "left", 100.0f, 200.0f));
  layout.show_sidebar_panel = true;
  // 5. Standalone agent mode (--agent) covers whole window
  assert(is_over_agent(true, 1200, 800, layout, MockSidebarView::AGENT, "left", 500.0f, 200.0f));
  assert(!is_over_agent(true, 1200, 800, layout, MockSidebarView::AGENT, "left", 1500.0f, 200.0f));

  // 6. Path clean logic (stripping file:// and whitespace/newlines)
  auto clean_path = [](std::string path) -> std::string {
    if (path.starts_with("file://")) path = path.substr(7);
    while (!path.empty() && (path.back() == '\r' || path.back() == '\n')) {
      path.pop_back();
    }
    return path;
  };
  assert(clean_path("file:///home/user/test.png\r\n") == "/home/user/test.png");
  assert(clean_path("/home/user/test.cpp") == "/home/user/test.cpp");
}
REGISTER_TEST(test_agent_panel_drop_file_routing);

void test_agent_panel_image_attachments_and_chips()
{
  // 1. Thumbnail aspect-ratio calculation
  static constexpr float THUMBNAIL = 48.0f;
  auto calc_thumb_w = [](float w, float h) -> float {
    if (w <= 0 || h <= 0) return THUMBNAIL;
    return w >= h ? THUMBNAIL : THUMBNAIL * w / h;
  };

  assert(calc_thumb_w(1920.0f, 1080.0f) == 48.0f);
  assert(calc_thumb_w(400.0f, 800.0f) == 24.0f);
  assert(calc_thumb_w(500.0f, 500.0f) == 48.0f);

  // 2. Image MIME detection
  auto get_mime = [](std::string_view path) -> const char * {
    std::string s(path);
    auto dot = s.rfind('.');
    if (dot == std::string::npos) return nullptr;
    std::string ext = s.substr(dot);
    for (char &c : ext) c = (char)tolower((unsigned char)c);
    if (ext == ".png") return "image/png";
    if (ext == ".jpg" || ext == ".jpeg") return "image/jpeg";
    if (ext == ".gif") return "image/gif";
    if (ext == ".webp") return "image/webp";
    return nullptr;
  };

  assert(std::string(get_mime("foo/bar.png")) == "image/png");
  assert(std::string(get_mime("foo/BAR.JPG")) == "image/jpeg");
  assert(std::string(get_mime("photo.webp")) == "image/webp");
  assert(get_mime("code.cpp") == nullptr);

  // 3. Temporary attachment file creation
  std::error_code ec;
  auto tmp_dir = std::filesystem::temp_directory_path(ec);
  assert(!ec);
  auto test_path = tmp_dir / "redactor_test_pasted.png";
  const char dummy_png[] = "\x89PNG\r\n\x1a\n\x00\x00\x00\rIHDR";
  std::ofstream out(test_path, std::ios::binary);
  out.write(dummy_png, sizeof(dummy_png) - 1);
  out.close();

  assert(std::filesystem::exists(test_path, ec));
  assert(std::filesystem::file_size(test_path, ec) == sizeof(dummy_png) - 1);
  std::filesystem::remove(test_path, ec);
}
REGISTER_TEST(test_agent_panel_image_attachments_and_chips);


