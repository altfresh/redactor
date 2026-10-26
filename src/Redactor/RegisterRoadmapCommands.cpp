#pragma once
#include "RegisterBuiltinCommands.hpp"
#include "RedactorApp.hpp"
#include "RedactorWindow.hpp"
#include "Redactor_Views.hpp"
#include <filesystem>

void RegisterRoadmapCommands(RedactorApp &app)
{
  auto &reg = app.commands;

  reg.Register({
    .id = "workbench.action.openRoadmap",
    .title = "Open Feature Roadmap",
    .category = "Roadmap",
    .default_shortcut = "",
    .execute = [](CommandContext &ctx) {
      ctx.window->app->editor_controller.OpenSpecialEditor(*ctx.window->app->lsp_service, ctx.window->app->hl, SpecialEditorKind::ROADMAP);
      auto &editors = ctx.window->app->editor_controller.editors;
      for (int i = 0; i < (int)editors.size(); i++) {
        if (editors[i]->is_roadmap) { EnsureEditorInTabs(*ctx.window, i); break; }
      }
      return true;
    }
  });

  reg.Register({
    .id = "workbench.view.roadmap",
    .title = "View: Show Roadmap Sidebar",
    .category = "Roadmap",
    .default_shortcut = "",
    .execute = [](CommandContext &ctx) {
      ctx.window->sidebar_view = SidebarViewKind::ROADMAP;
      ctx.window->layout.show_sidebar = true;
      ctx.window->layout.show_sidebar_panel = true;
      return true;
    }
  });

  reg.Register({
    .id = "roadmap.reload",
    .title = "Roadmap: Reload from Disk",
    .category = "Roadmap",
    .default_shortcut = "",
    .execute = [](CommandContext &ctx) {
      ctx.window->roadmap_view.LoadForWorkspace(GetProjectRoot(*ctx.window));
      return true;
    }
  });

  reg.Register({
    .id = "roadmap.openFile",
    .title = "Roadmap: Open .redactor/roadmap.toml",
    .category = "Roadmap",
    .default_shortcut = "",
    .execute = [](CommandContext &ctx) {
      std::string root = GetProjectRoot(*ctx.window);
      if (!ctx.window->roadmap_view.loaded || ctx.window->roadmap_view.workspace_root != root) {
        ctx.window->roadmap_view.LoadForWorkspace(root);
      }
      if (!std::filesystem::exists(ctx.window->roadmap_view.loaded_path)) {
        ctx.window->roadmap_view.SaveToFile();
      }
      TryOpenFile(*ctx.window, ctx.window->roadmap_view.loaded_path);
      return true;
    }
  });

  reg.Register({
    .id = "roadmap.linkCursorToFeature",
    .title = "Roadmap: Link Current Editor Line to Selected Feature",
    .category = "Roadmap",
    .default_shortcut = "",
    .execute = [](CommandContext &ctx) {
      std::string root = GetProjectRoot(*ctx.window);
      if (!ctx.window->roadmap_view.loaded || ctx.window->roadmap_view.workspace_root != root) {
        ctx.window->roadmap_view.LoadForWorkspace(root);
      }
      if (!ctx.window->roadmap_view.selected_feature_id.empty()) {
        LinkActiveEditorCursorToFeature(*ctx.window, ctx.window->roadmap_view.selected_feature_id);
      }
      return true;
    }
  });

  reg.Register({
    .id = "roadmap.viewByMilestone",
    .title = "Roadmap: View By Milestone",
    .category = "Roadmap",
    .default_shortcut = "",
    .execute = [](CommandContext &ctx) {
      ctx.window->roadmap_view.layout_mode = RoadmapLayoutMode::BY_MILESTONE;
      return true;
    }
  });

  reg.Register({
    .id = "roadmap.viewKanban",
    .title = "Roadmap: View Kanban Board",
    .category = "Roadmap",
    .default_shortcut = "",
    .execute = [](CommandContext &ctx) {
      ctx.window->roadmap_view.layout_mode = RoadmapLayoutMode::KANBAN;
      return true;
    }
  });

  reg.Register({
    .id = "roadmap.viewList",
    .title = "Roadmap: View Feature List",
    .category = "Roadmap",
    .default_shortcut = "",
    .execute = [](CommandContext &ctx) {
      ctx.window->roadmap_view.layout_mode = RoadmapLayoutMode::LIST;
      return true;
    }
  });
}
