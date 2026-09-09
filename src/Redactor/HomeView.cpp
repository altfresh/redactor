#include "HomeView.hpp"
#include "Redactor.hpp"
#include "RedactorWindow.hpp"
#include "RedactorApp.hpp"
#include "Button.hpp"
#include "Basics/FS.hpp"
#include <span>

void HomeView::Draw(Redactor &redactor, UiBuilder &ui) {
  ui.BeginColumn();
    ui.SetID("home_view_scroll");
    ui.SetDims(ui.DimProp(1.0f), ui.DimProp(1.0f));
    ui.SetOverflow(UiOverflow::CLIP, UiOverflow::SCROLL);
    ui.SetInteractive(false); // scroll container must not steal hover from child rows
    ui.SetPadding(40, 40);

    ui.MediaText("font.ui", "Redactor", redactor.hl.GetOr(redactor.hl.Map("ui.text"), {0xFFFFFFFF}).color);
    ui.InsertGap(0, 30);

    ui.MediaText("font.ui", "Quick Actions", redactor.hl.GetOr(redactor.hl.Map("editor.scope.keyword"), {0x88CCFFFF}).color);
    ui.InsertGap(0, 10);
    
    ui.BeginRow();
      // Disabled during Redactor -> RedactorWindow transition
      // if (Button(ui, "New File")) {
      //   OpenFile(redactor, "");
      // }
      // ui.InsertGap(10, 0);
      // if (Button(ui, "Open File...")) {
      //   redactor.OpenFileDialog();
      // }
      // ui.InsertGap(10, 0);
      // if (Button(ui, "Open Folder...")) {
      //   OpenFolderDialog(redactor);
      // }
      // ui.InsertGap(10, 0);
      // if (Button(ui, "Settings")) {
      //   redactor.editor_controller.OpenSettings(*redactor.lsp_service, redactor.hl);
      // }
    ui.End();

    ui.InsertGap(0, 30);
    ui.MediaText("font.ui", "Recent Files", redactor.hl.GetOr(redactor.hl.Map("editor.scope.keyword"), {0x88CCFFFF}).color);
    ui.InsertGap(0, 10);

    if (redactor.file_tree.has_value() && redactor.file_tree->GetRoot()) {
      auto *root = redactor.file_tree->GetRoot();
      int count = 0;
      auto *child = redactor.file_tree->GetChild(*root);
      while (child && count < 10) {
        if (!child->is_directory) {
          std::string path_str = child->path.string();
          std::string file_name = FS::GetFileName(path_str);
          // Disabled during Redactor -> RedactorWindow transition
          // if (Button(ui, file_name)) {
          //   OpenFile(redactor, path_str);
          // }
          ui.InsertGap(0, 5);
          count++;
        }
        child = redactor.file_tree->GetSibling(*child);
      }
      if (count == 0) {
        ui.MediaText("font.ui", "No recent files found.", 0xAAAAAAFF);
      }
    } else {
      ui.MediaText("font.ui", "No project open.", 0xAAAAAAFF);
    }
  ui.End();
}

void HomeView::Draw(RedactorWindow &window, UiBuilder &ui) {
  ui.BeginColumn();
    ui.SetID("home_view_scroll");
    ui.SetDims(ui.DimProp(1.0f), ui.DimProp(1.0f));
    ui.SetOverflow(UiOverflow::CLIP, UiOverflow::SCROLL);
    ui.SetInteractive(false); // scroll container must not steal hover from child rows
    ui.SetPadding(40, 40);

    ui.MediaText("font.ui", "Redactor", window.app->hl.GetOr(window.app->hl.Map("ui.text"), {0xFFFFFFFF}).color);
    ui.InsertGap(0, 30);

    ui.MediaText("font.ui", "Quick Actions", window.app->hl.GetOr(window.app->hl.Map("editor.scope.keyword"), {0x88CCFFFF}).color);
    ui.InsertGap(0, 10);

    ui.BeginRow();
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
      ui.InsertGap(10, 0);
      if (Button(ui, "Settings")) {
        window.app->editor_controller.OpenSettings(*window.app->lsp_service, window.app->hl);
        for (int i = 0; i < (int)window.app->editor_controller.editors.size(); i++) {
          if (window.app->editor_controller.editors[i]->is_settings) {
            EnsureEditorInTabs(window, i);
            break;
          }
        }
      }
    ui.End();

    ui.InsertGap(0, 30);
    ui.MediaText("font.ui", "Recent Files", window.app->hl.GetOr(window.app->hl.Map("editor.scope.keyword"), {0x88CCFFFF}).color);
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
