#pragma once
#include "RegisterBuiltinCommands.hpp"
#include "RedactorApp.hpp"
#include "RedactorWindow.hpp"

void RegisterWorkbenchCommands(RedactorApp &app)
{
  auto &reg = app.commands;

  // 1. File & Workbench Commands
  reg.Register({
    .id = "workbench.action.newFile",
    .title = "New File",
    .category = "File",
    .default_shortcut = "Ctrl+N",
    .execute = [](CommandContext &ctx) {
      OpenFile(*ctx.window, "");
      return true;
    }
  });

  reg.Register({
    .id = "workbench.action.openFile",
    .title = "Open File...",
    .category = "File",
    .default_shortcut = "Ctrl+O",
    .execute = [](CommandContext &ctx) {
      ctx.window->OpenFileDialog();
      return true;
    }
  });

  reg.Register({
    .id = "workbench.action.openFolder",
    .title = "Open Folder...",
    .category = "File",
    .default_shortcut = "",
    .execute = [](CommandContext &ctx) {
      OpenFolderDialog(*ctx.window);
      return true;
    }
  });

  reg.Register({
    .id = "workbench.action.openFilePicker",
    .title = "Open File (Built-in Picker)...",
    .category = "File",
    .default_shortcut = "",
    .execute = [](CommandContext &ctx) {
      ctx.window->OpenFilePicker(FilePickerMode::OPEN_FILE);
      return true;
    }
  });

  reg.Register({
    .id = "workbench.action.openFolderPicker",
    .title = "Open Folder (Built-in Picker)...",
    .category = "File",
    .default_shortcut = "",
    .execute = [](CommandContext &ctx) {
      ctx.window->OpenFilePicker(FilePickerMode::OPEN_FOLDER);
      return true;
    }
  });

  reg.Register({
    .id = "workbench.action.openHome",
    .title = "Open Home View",
    .category = "View",
    .default_shortcut = "",
    .execute = [](CommandContext &ctx) {
      ctx.window->app->editor_controller.OpenSpecialEditor(*ctx.window->app->lsp_service, ctx.window->app->hl, SpecialEditorKind::HOME);
      auto &editors = ctx.window->app->editor_controller.editors;
      for (int i = 0; i < (int)editors.size(); i++) {
        if (editors[i]->is_home) { EnsureEditorInTabs(*ctx.window, i); break; }
      }
      return true;
    }
  });

  reg.Register({
    .id = "workbench.action.saveSession",
    .title = "Save Workspace Session",
    .category = "Session",
    .default_shortcut = "",
    .execute = [](CommandContext &ctx) {
      if (!ctx.window) return false;
      auto data = CaptureSession(*ctx.window);
      return ctx.window->app->session_storage.SaveSession(data);
    }
  });

  reg.Register({
    .id = "workbench.action.restoreLatestSession",
    .title = "Restore Latest Workspace Session",
    .category = "Session",
    .default_shortcut = "",
    .execute = [](CommandContext &ctx) {
      if (!ctx.window) return false;
      std::string ws_path = "";
      if (ctx.window->file_tree.has_value() && ctx.window->file_tree->GetRoot()) {
        ws_path = ctx.window->file_tree->GetRoot()->path.string();
      }
      auto list = ctx.window->app->session_storage.ListSessions(ws_path, 1);
      if (list.empty()) {
        list = ctx.window->app->session_storage.ListSessions("", 1);
      }
      if (list.empty()) return false;
      auto session = ctx.window->app->session_storage.LoadSession(list[0].id);
      if (!session.has_value()) return false;
      return RestoreSession(*ctx.window, *session);
    }
  });

  reg.Register({
    .id = "workbench.action.openSettings",
    .title = "Open Settings",
    .category = "Preferences",
    .default_shortcut = "",
    .execute = [](CommandContext &ctx) {
      ctx.window->app->editor_controller.OpenSpecialEditor(*ctx.window->app->lsp_service, ctx.window->app->hl, SpecialEditorKind::SETTINGS);
      auto &editors = ctx.window->app->editor_controller.editors;
      for (int i = 0; i < (int)editors.size(); i++) {
        if (editors[i]->is_settings) { EnsureEditorInTabs(*ctx.window, i); break; }
      }
      return true;
    }
  });

  reg.Register({
    .id = "workbench.action.openKeybindings",
    .title = "Open Keyboard Shortcuts",
    .category = "Preferences",
    .default_shortcut = "",
    .execute = [](CommandContext &ctx) {
      ctx.window->app->editor_controller.OpenSpecialEditor(*ctx.window->app->lsp_service, ctx.window->app->hl, SpecialEditorKind::KEYBINDINGS);
      auto &editors = ctx.window->app->editor_controller.editors;
      for (int i = 0; i < (int)editors.size(); i++) {
        if (editors[i]->is_keybindings) { EnsureEditorInTabs(*ctx.window, i); break; }
      }
      return true;
    }
  });

  reg.Register({
    .id = "workbench.action.saveFile",
    .title = "Save File",
    .category = "File",
    .default_shortcut = "Ctrl+S",
    .execute = [](CommandContext &ctx) {
      SaveFile(*ctx.window);
      return true;
    }
  });

  reg.Register({
    .id = "workbench.action.saveFileAs",
    .title = "Save As...",
    .category = "File",
    .default_shortcut = "",
    .execute = [](CommandContext &ctx) {
      SaveFileDialog(*ctx.window);
      return true;
    }
  });

  reg.Register({
    .id = "workbench.action.closeTab",
    .title = "Close Active Tab",
    .category = "View",
    .default_shortcut = "Ctrl+W",
    .execute = [](CommandContext &ctx) {
      auto *leaf = ctx.window->dock.GetActiveLeaf();
      if (leaf && leaf->editor_index >= 0) {
        CloseTab(*ctx.window, leaf->id, leaf->active_tab_index);
      }
      return true;
    }
  });

#ifndef REDACTOR_WEB  // quitting would leave a dead page in a browser
  reg.Register({
    .id = "workbench.action.exit",
    .title = "Exit Redactor",
    .category = "File",
    .default_shortcut = "Ctrl+Q",
    .execute = [](CommandContext &ctx) {
      RequestCloseWindow(*ctx.window);
      return true;
    }
  });
#endif

}
