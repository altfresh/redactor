#include "HomeView.hpp"
#include "RedactorWindow.hpp"
#include "RedactorApp.hpp"
#include "TerminalTab.hpp"
#include "Button.hpp"
#include "Basics/FS.hpp"
#include <span>

void HomeView::Draw(RedactorWindow &window, UiBuilder &ui) {
  ui.BeginColumn();
    ui.SetID("home_view_scroll");
    ui.SetDims(ui.DimProp(1.0f), ui.DimProp(1.0f));
    ui.SetOverflow(UiOverflow::CLIP, UiOverflow::SCROLL);
    ui.KeepScroll(); // where it was when its tab is shown again
    ui.SetInteractive(false); // scroll container must not steal hover from child rows
    ui.SetPadding(40, 40);

    ui.MediaText("font.ui", "Redactor", 0xFFFFFFFF);
    ui.InsertGap(0, 30);

    ui.MediaText("font.ui", "Quick Actions", ExactColor{window.app->hl.GetOr(window.app->hl.Map("editor.scope.keyword"), {0x88CCFFFF}).color});
    ui.InsertGap(0, 10);

    ui.BeginRow();
      if (window.app->desktop_mode) {
        if (Button(ui, "New Terminal")) OpenTerminalTab(window);
        ui.InsertGap(10, 0);
      }
      if (Button(ui, "New File")) {
        OpenEmptyFile(window);
      }
      ui.InsertGap(10, 0);
      if (Button(ui, "Open File...")) {
        window.OpenFileDialog();
      }
      ui.InsertGap(10, 0);
      if (Button(ui, "Open Folder...")) {
        OpenFolderDialog(window);
      }
      if (window.app->desktop_mode) {
        // With one more button, a single row doesn't fit a scaled display.
        ui.End();
        ui.InsertGap(0, 10);
        ui.BeginRow();
      } else {
        ui.InsertGap(10, 0);
      }
      if (Button(ui, "Settings")) {
        window.app->editor_controller.OpenSpecialEditor(*window.app->lsp_service, window.app->hl, SpecialEditorKind::SETTINGS);
        for (int i = 0; i < (int)window.app->editor_controller.editors.size(); i++) {
          if (window.app->editor_controller.editors[i]->is_settings) {
            EnsureEditorInTabs(window, i);
            break;
          }
        }
      }
      ui.InsertGap(10, 0);
      if (Button(ui, "Shortcuts")) {
        window.app->editor_controller.OpenSpecialEditor(*window.app->lsp_service, window.app->hl, SpecialEditorKind::KEYBINDINGS);
        for (int i = 0; i < (int)window.app->editor_controller.editors.size(); i++) {
          if (window.app->editor_controller.editors[i]->is_keybindings) {
            EnsureEditorInTabs(window, i);
            break;
          }
        }
      }
      ui.InsertGap(10, 0);
      if (Button(ui, "Roadmap")) {
        window.app->editor_controller.OpenSpecialEditor(*window.app->lsp_service, window.app->hl, SpecialEditorKind::ROADMAP);
        for (int i = 0; i < (int)window.app->editor_controller.editors.size(); i++) {
          if (window.app->editor_controller.editors[i]->is_roadmap) {
            EnsureEditorInTabs(window, i);
            break;
          }
        }
      }
      ui.InsertGap(10, 0);
      if (Button(ui, "Save Session")) {
        auto captured = CaptureSession(window);
        window.app->session_storage.SaveSession(captured);
      }
    ui.End();

    ui.InsertGap(0, 30);
    ui.MediaText("font.ui", "Recent Sessions", ExactColor{window.app->hl.GetOr(window.app->hl.Map("editor.scope.keyword"), {0x88CCFFFF}).color});
    ui.InsertGap(0, 10);

    std::string ws_path = "";
    if (window.file_tree.has_value() && window.file_tree->GetRoot()) {
      ws_path = window.file_tree->GetRoot()->path.string();
    }
    auto sessions = window.app->session_storage.ListSessions(ws_path, 10);
    if (sessions.empty() && !ws_path.empty()) {
      // Also check global / unconstrained sessions if none match exactly
      sessions = window.app->session_storage.ListSessions("", 10);
    }

    if (sessions.empty()) {
      ui.MediaText("font.ui", "No saved sessions.", 0xAAAAAAFF);
    } else {
      for (size_t s_idx = 0; s_idx < sessions.size(); s_idx++) {
        const auto &s = sessions[s_idx];
        ui.BeginRow();
          ui.SetID(TempStringBuf::Fmt("session_item_%zu", s_idx));
          ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
          ui.SetPadding(6, 4);

          std::string label = s.name;
          if (s.tab_count > 0) {
            label += " (" + std::to_string(s.tab_count) + " tabs)";
          }
          if (Button(ui, label.c_str())) {
            auto loaded = window.app->session_storage.LoadSession(s.id);
            if (loaded.has_value()) {
              RestoreSession(window, *loaded);
            }
          }
          ui.InsertGap(10, 0);
          if (Button(ui, "Delete")) {
            window.app->session_storage.DeleteSession(s.id);
          }
        ui.End();
        ui.InsertGap(0, 4);
      }
    }

    ui.InsertGap(0, 30);
    ui.MediaText("font.ui", "Recent Files", ExactColor{window.app->hl.GetOr(window.app->hl.Map("editor.scope.keyword"), {0x88CCFFFF}).color});
    ui.InsertGap(0, 10);

    if (window.file_tree.has_value() && window.file_tree->GetRoot()) {
      auto *root = window.file_tree->GetRoot();
      int count = 0;
      auto *child = window.file_tree->GetChild(*root);
      while (child && count < 10) {
        if (!child->is_directory) {
          std::string path_str = child->path.string();
          std::string file_name = FS::GetFileName(path_str);
          if (Button(ui, file_name)) {
            TryOpenFile(window, path_str);
          }
          ui.InsertGap(0, 5);
          count++;
        }
        child = window.file_tree->GetSibling(*child);
      }
      if (count == 0) {
        ui.MediaText("font.ui", "No recent files found.", 0xAAAAAAFF);
      }
    } else {
      ui.MediaText("font.ui", "No project open.", 0xAAAAAAFF);
    }
  ui.End();
}

