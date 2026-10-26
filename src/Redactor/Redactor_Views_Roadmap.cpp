#pragma once
// The roadmap's sidebar and full tab view (RoadmapView holds the data).
#include "Redactor_Views.hpp"
#include "RoadmapView.hpp"

static void EnsureRoadmapLoaded(RedactorWindow &window)
{
  std::string root = GetProjectRoot(window);
  if (!window.roadmap_view.loaded || window.roadmap_view.workspace_root != root) {
    window.roadmap_view.LoadForWorkspace(root);
  }
  window.roadmap_view.ReloadIfChangedOnDisk(SDL_GetTicks());
}

// Why the roadmap didn't load or save, if it didn't.
static void PutRoadmapError(UiBuilder &ui, const RoadmapView &rv)
{
  if (rv.last_error.empty()) return;
  ui.BeginColumn();
    ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
    ui.SetPadding(8, 6);
    ui.SetColor(0x3A2228FF);
    ui.SetBorder(0xF7768EFF);
    ui.WrapText("font.ui", rv.last_error, 0xF7768EFF);
  ui.End();
}

static void OpenRoadmapTab(RedactorWindow &window)
{
  window.app->editor_controller.OpenSpecialEditor(
    *window.app->lsp_service, window.app->hl, SpecialEditorKind::ROADMAP);
  auto &editors = window.app->editor_controller.editors;
  for (int i = 0; i < (int)editors.size(); i++) {
    if (editors[i]->is_roadmap) {
      EnsureEditorInTabs(window, i);
      break;
    }
  }
}

static void OpenRoadmapTomlFile(RedactorWindow &window)
{
  EnsureRoadmapLoaded(window);
  if (!std::filesystem::exists(window.roadmap_view.loaded_path)) {
    window.roadmap_view.SaveToFile();
  }
  TryOpenFile(window, window.roadmap_view.loaded_path);
}

static void NavigateToSourceLink(RedactorWindow &window, const SourceLink &link)
{
  if (link.file.empty()) return;
  std::filesystem::path target(link.file);
  if (target.is_relative()) {
    std::string root = GetProjectRoot(window);
    if (!root.empty()) {
      target = std::filesystem::path(root) / target;
    }
  }
  window.roadmap_view.UnfocusAllInputs();
  TryOpenFile(window, target.string());
  if (Editor *ed = window.GetEditor()) {
    int line0 = std::max(0, link.line - 1);
    ed->cursor_a = {line0, 0};
    ed->cursor_b = {line0, 0};
    ed->CenterScrollToCursor();
    ed->Focus();
  }
}

bool LinkActiveEditorCursorToFeature(RedactorWindow &window, std::string_view feature_id)
{
  Editor *ed = window.GetEditor();
  if (!ed || !ed->file_target.is_file || ed->file_target.filename.empty()) {
    // Search all open leaves for a real file editor
    for (DockNode *leaf : window.dock.GetAllLeaves()) {
      Editor *cand = window.app->editor_controller.GetEditorAt(leaf->editor_index);
      if (cand && cand->file_target.is_file && !cand->file_target.filename.empty()) {
        ed = cand;
        break;
      }
    }
  }
  if (!ed || !ed->file_target.is_file || ed->file_target.filename.empty()) return false;

  std::string rel_path = ed->file_target.filename;
  std::error_code ec;
  std::filesystem::path root_path = std::filesystem::absolute(GetProjectRoot(window), ec);
  std::filesystem::path file_path = std::filesystem::absolute(rel_path, ec);
  if (!ec) {
    auto rel = file_path.lexically_relative(root_path);
    if (!rel.empty() && !rel.string().starts_with("..")) {
      rel_path = rel.generic_string();
    }
  }
  int line1 = ed->cursor_a.line + 1;
  if (window.roadmap_view.AddSourceLink(feature_id, rel_path, line1)) {
    window.roadmap_view.SaveToFile();
    return true;
  }
  return false;
}

static void PutRoadmapProgressBar(UiBuilder &ui, const MilestoneProgress &prog, F32 height = 8.0f)
{
  ui.BeginRow();
    ui.SetDims(ui.DimProp(1.0f), ui.DimPx(height));
    ui.SetColor(0x222222FF);
    ui.SetBorder(0x444444FF);
    if (prog.total > 0) {
      F32 done_ratio = (F32)prog.complete / (F32)prog.total;
      F32 wip_ratio  = (F32)prog.in_progress / (F32)prog.total;
      F32 rem_ratio  = std::max(0.0f, 1.0f - done_ratio - wip_ratio);
      if (done_ratio > 0.0f) {
        ui.BeginRow();
          ui.SetDims(ui.DimProp(done_ratio), ui.DimProp(1.0f));
          ui.SetColor(0x9ECE6AFF);
        ui.End();
      }
      if (wip_ratio > 0.0f) {
        ui.BeginRow();
          ui.SetDims(ui.DimProp(wip_ratio), ui.DimProp(1.0f));
          ui.SetColor(0xE0AF68FF);
        ui.End();
      }
      if (rem_ratio > 0.0f) {
        ui.BeginRow();
          ui.SetDims(ui.DimProp(rem_ratio), ui.DimProp(1.0f));
        ui.End();
      }
    }
  ui.End();
}

static bool PutPillBtn(UiBuilder &ui, std::string_view label, std::string_view id,
                       bool active, Rgba text_color = 0xCCCCCCFF, Rgba active_bg = 0x3D59A1FF)
{
  bool clicked = false;
  ui.BeginRow();
    ui.SetID(id);
    ui.SetPointerCursor();
    ui.SetPadding(6, 3);
    if (active) {
      ui.SetColor(active_bg);
      ui.SetBorder(0x7AA2F7FF);
    } else if (ui.IsHovered()) {
      ui.SetColor(0x444444FF);
      ui.SetBorder(0x666666FF);
    } else {
      ui.SetColor(0x2A2A2AFF);
      ui.SetBorder(0x444444FF);
    }
    if (ui.IsClicked()) clicked = true;
    ui.MediaText("font.ui", label, active ? 0xFFFFFFFF : text_color);
  ui.End();
  return clicked;
}

void PutRoadmapSidebar(RedactorWindow &window, UiBuilder &ui)
{
  EnsureRoadmapLoaded(window);
  RoadmapView &rv = window.roadmap_view;
  MilestoneProgress overall = rv.ComputeOverallProgress();

  ui.BeginColumn();
    ui.SetDims(ui.DimProp(1.0f), ui.DimProp(1.0f));
    ui.SetID("roadmap_sidebar_root");

    // Top Action Toolbar
    ui.BeginRow();
      ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
      ui.SetPadding(6, 6);
      ui.SetColor(0x282828FF);
      if (PutTextBtn(ui, "Open Full View", "rm_sb_open_tab")) {
        OpenRoadmapTab(window);
      }
      ui.InsertGap(4, 0);
      if (PutTextBtn(ui, "Edit TOML", "rm_sb_open_toml")) {
        OpenRoadmapTomlFile(window);
      }
      ui.InsertGap(4, 0);
      if (PutTextBtn(ui, "Reload", "rm_sb_reload")) {
        rv.LoadForWorkspace(GetProjectRoot(window));
      }
    ui.End();
    PutRoadmapError(ui, rv);

    // Overall Progress Summary
    ui.BeginColumn();
      ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
      ui.SetPadding(8, 6);
      ui.BeginRow();
        ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
        ui.MediaText("font.ui", rv.doc.title, 0xFFFFFFFF);
        ui.Spring(1.0f);
        std::string pct_str = std::to_string(overall.complete) + "/" +
                              std::to_string(overall.total) + " (" +
                              std::to_string(overall.completion_percent) + "%)";
        ui.MediaText("font.ui", pct_str, 0x9ECE6AFF);
      ui.End();
      ui.InsertGap(0, 4);
      PutRoadmapProgressBar(ui, overall, 6.0f);
    ui.End();

    // Search Input
    ui.BeginRow();
      ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
      ui.SetPadding(6, 4);
      if (rv.filter_input.Render(ui, "Filter features, tags, files...", true)) {
        rv.new_feature_input.focused = false;
      }
    ui.End();

    // Quick Status Filter Pills
    ui.BeginRow();
      ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
      ui.SetPadding(6, 2);
      if (PutPillBtn(ui, "All", "rm_sb_st_all", !rv.status_filter.has_value())) {
        rv.status_filter = std::nullopt;
      }
      ui.InsertGap(3, 0);
      if (PutPillBtn(ui, "Plan", "rm_sb_st_plan", rv.status_filter == FeatureStatus::PLANNED,
                     RoadmapView::StatusColor(FeatureStatus::PLANNED))) {
        rv.status_filter = (rv.status_filter == FeatureStatus::PLANNED)
          ? std::nullopt : std::optional(FeatureStatus::PLANNED);
      }
      ui.InsertGap(3, 0);
      if (PutPillBtn(ui, "WIP", "rm_sb_st_wip", rv.status_filter == FeatureStatus::IN_PROGRESS,
                     RoadmapView::StatusColor(FeatureStatus::IN_PROGRESS))) {
        rv.status_filter = (rv.status_filter == FeatureStatus::IN_PROGRESS)
          ? std::nullopt : std::optional(FeatureStatus::IN_PROGRESS);
      }
      ui.InsertGap(3, 0);
      if (PutPillBtn(ui, "Done", "rm_sb_st_done", rv.status_filter == FeatureStatus::COMPLETE,
                     RoadmapView::StatusColor(FeatureStatus::COMPLETE))) {
        rv.status_filter = (rv.status_filter == FeatureStatus::COMPLETE)
          ? std::nullopt : std::optional(FeatureStatus::COMPLETE);
      }
      ui.InsertGap(3, 0);
      if (PutPillBtn(ui, "Block", "rm_sb_st_blk", rv.status_filter == FeatureStatus::BLOCKED,
                     RoadmapView::StatusColor(FeatureStatus::BLOCKED))) {
        rv.status_filter = (rv.status_filter == FeatureStatus::BLOCKED)
          ? std::nullopt : std::optional(FeatureStatus::BLOCKED);
      }
    ui.End();

    // Quick New Feature Row
    ui.BeginRow();
      ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
      ui.SetPadding(6, 4);
      if (rv.new_feature_input.Render(ui, "New feature title...", true)) {
        rv.filter_input.focused = false;
      }
      ui.InsertGap(4, 0);
      if (PutTextBtn(ui, "+ Add", "rm_sb_add_feat")) {
        if (!rv.new_feature_input.buf.empty()) {
          std::string ms_id = (rv.milestone_filter == "__unassigned__") ? "" : rv.milestone_filter;
          rv.AddFeature(rv.new_feature_input.buf, ms_id);
          rv.new_feature_input.buf.clear();
          rv.new_feature_input.cursor = 0;
          rv.SaveToFile();
        }
      }
    ui.End();

    // Scrollable Content: Milestones + Features
    ui.BeginColumn();
      ui.SetDims(ui.DimProp(1.0f), ui.DimProp(1.0f));
      ui.SetID("roadmap_sidebar_scroll");
      ui.SetOverflow(UiOverflow::CLIP, UiOverflow::SCROLL);
      ui.SetInteractive(false);
      ui.SetPadding(6, 6);

      // Milestones Filter Section
      if (!rv.doc.milestones.empty()) {
        ui.BeginRow();
          ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
          ui.MediaText("font.ui", "MILESTONES", 0x88CCFFFF);
          ui.Spring(1.0f);
          if (!rv.milestone_filter.empty()) {
            if (PutPillBtn(ui, "Show All", "rm_sb_ms_clear", false)) {
              rv.milestone_filter.clear();
            }
          }
        ui.End();
        ui.InsertGap(0, 4);

        for (size_t m = 0; m < rv.doc.milestones.size(); m++) {
          const auto &ms = rv.doc.milestones[m];
          MilestoneProgress mp = rv.ComputeMilestoneProgress(ms.id);
          bool is_ms_selected = (rv.milestone_filter == ms.id);

          ui.BeginColumn();
            ui.SetID(TempStringBuf::Fmt("rm_sb_ms_%zu", m));
            ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
            ui.SetPadding(6, 5);
            ui.SetPointerCursor();
            if (is_ms_selected) {
              ui.SetColor(0x2D3B55FF);
              ui.SetBorder(0x7AA2F7FF);
            } else if (ui.IsHovered()) {
              ui.SetColor(0x3C3C3CFF);
              ui.SetBorder(0x555555FF);
            } else {
              ui.SetColor(0x2A2A2AFF);
              ui.SetBorder(0x404040FF);
            }
            if (ui.IsClicked()) {
              rv.milestone_filter = is_ms_selected ? "" : ms.id;
            }

            ui.BeginRow();
              ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
              ui.MediaText("font.ui", ms.title, 0xFFFFFFFF);
              ui.Spring(1.0f);
              std::string ms_stat = std::to_string(mp.complete) + "/" + std::to_string(mp.total);
              ui.MediaText("font.ui", ms_stat, 0x9ECE6AFF);
            ui.End();
            if (!ms.target_version.empty() || !ms.target_date.empty()) {
              std::string sub = ms.target_version;
              if (!ms.target_date.empty()) {
                if (!sub.empty()) sub += " • ";
                sub += ms.target_date;
              }
              ui.MediaText("font.ui", sub, 0x999999FF);
            }
            ui.InsertGap(0, 3);
            PutRoadmapProgressBar(ui, mp, 5.0f);
          ui.End();
          ui.InsertGap(0, 4);
        }
        ui.InsertGap(0, 8);
      }

      // Features List
      std::vector<int> filtered = rv.GetFilteredFeatureIndices();
      ui.BeginRow();
        ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
        std::string feat_hdr = "FEATURES (" + std::to_string(filtered.size()) + ")";
        ui.MediaText("font.ui", feat_hdr, 0x88CCFFFF);
      ui.End();
      ui.InsertGap(0, 4);

      if (filtered.empty()) {
        ui.MediaText("font.ui", "No matching features.", 0x888888FF);
      }

      for (int idx : filtered) {
        const RoadmapFeature &feat = rv.doc.features[idx];
        bool is_sel = (rv.selected_feature_id == feat.id);
        std::vector<std::string> unmet = rv.GetUnmetDependencies(feat.id);

        ui.BeginColumn();
          ui.SetID(TempStringBuf::Fmt("rm_sb_feat_%d", idx));
          ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
          ui.SetPadding(6, 6);
          ui.SetPointerCursor();
          if (is_sel) {
            ui.SetColor(0x2C3444FF);
            ui.SetBorder(0x7AA2F7FF);
          } else if (ui.IsHovered()) {
            ui.SetColor(0x3A3A3AFF);
            ui.SetBorder(0x555555FF);
          } else {
            ui.SetColor(0x282828FF);
            ui.SetBorder(0x3D3D3DFF);
          }
          if (ui.IsClicked()) {
            rv.selected_feature_id = feat.id;
          }

          // Row 1: Status Pill (click cycles) + Priority Pill (click cycles)
          ui.BeginRow();
            ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
            if (PutPillBtn(ui, RoadmapView::StatusDisplayName(feat.status),
                           TempStringBuf::Fmt("rm_sb_f_st_%d", idx),
                           false, RoadmapView::StatusColor(feat.status))) {
              rv.CycleFeatureStatus(feat.id);
              rv.SaveToFile();
            }
            ui.InsertGap(4, 0);
            if (PutPillBtn(ui, RoadmapView::PriorityDisplayName(feat.priority),
                           TempStringBuf::Fmt("rm_sb_f_pr_%d", idx),
                           false, RoadmapView::PriorityColor(feat.priority))) {
              rv.CycleFeaturePriority(feat.id);
              rv.SaveToFile();
            }
            if (!unmet.empty()) {
              ui.InsertGap(4, 0);
              std::string dep_warn = "Deps: " + std::to_string(unmet.size()) + " unmet";
              ui.MediaText("font.ui", dep_warn, 0xF7768EFF);
            }
          ui.End();

          ui.InsertGap(0, 4);
          ui.MediaText("font.ui", feat.title, 0xFFFFFFFF);

          // Expanded details when selected
          if (is_sel) {
            if (!feat.description.empty()) {
              ui.InsertGap(0, 3);
              ui.MediaText("font.ui", feat.description, 0xAAAAAAFF);
            }
            if (!feat.links.empty()) {
              ui.InsertGap(0, 4);
              for (size_t l = 0; l < feat.links.size(); l++) {
                std::string link_str = "-> " + feat.links[l].Format();
                if (PutPillBtn(ui, link_str, TempStringBuf::Fmt("rm_sb_link_%d_%zu", idx, l),
                               false, 0x7DCFFFFF)) {
                  NavigateToSourceLink(window, feat.links[l]);
                }
                ui.InsertGap(0, 2);
              }
            }
            ui.InsertGap(0, 4);
            ui.BeginRow();
              if (PutTextBtn(ui, "+ Link Cursor", TempStringBuf::Fmt("rm_sb_link_cur_%d", idx))) {
                LinkActiveEditorCursorToFeature(window, feat.id);
              }
              ui.InsertGap(4, 0);
              if (PutTextBtn(ui, "Inspect", TempStringBuf::Fmt("rm_sb_inspect_%d", idx))) {
                OpenRoadmapTab(window);
              }
            ui.End();
          }
        ui.End();
        ui.InsertGap(0, 4);
      }
    ui.End();
  ui.End();
}

static void PutRoadmapFeatureCard(RedactorWindow &window, UiBuilder &ui, int idx, const char *id_prefix)
{
  RoadmapView &rv = window.roadmap_view;
  const RoadmapFeature &feat = rv.doc.features[idx];
  bool is_sel = (rv.selected_feature_id == feat.id);
  std::vector<std::string> unmet = rv.GetUnmetDependencies(feat.id);

  ui.BeginColumn();
    ui.SetID(TempStringBuf::Fmt("%s_card_%d", id_prefix, idx));
    ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
    ui.SetOverflow(UiOverflow::CLIP, UiOverflow::NONE);
    ui.SetPadding(10, 8);
    ui.SetPointerCursor();
    if (is_sel) {
      ui.SetColor(0x283246FF);
      ui.SetBorder(0x7AA2F7FF);
    } else if (ui.IsHovered()) {
      ui.SetColor(0x363636FF);
      ui.SetBorder(0x555555FF);
    } else {
      ui.SetColor(0x262626FF);
      ui.SetBorder(0x3A3A3AFF);
    }
    if (ui.IsClicked()) {
      rv.selected_feature_id = feat.id;
    }

    // Header row: Status badge + Priority badge + Title + ID
    ui.BeginRow();
      ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
      ui.SetAlign(0.0f, 0.5f);
      if (PutPillBtn(ui, RoadmapView::StatusDisplayName(feat.status),
                     TempStringBuf::Fmt("%s_st_%d", id_prefix, idx),
                     false, RoadmapView::StatusColor(feat.status))) {
        rv.CycleFeatureStatus(feat.id);
        rv.SaveToFile();
      }
      ui.InsertGap(6, 0);
      if (PutPillBtn(ui, RoadmapView::PriorityDisplayName(feat.priority),
                     TempStringBuf::Fmt("%s_pr_%d", id_prefix, idx),
                     false, RoadmapView::PriorityColor(feat.priority))) {
        rv.CycleFeaturePriority(feat.id);
        rv.SaveToFile();
      }
      ui.Spring(1.0f);
      ui.MediaText("font.code", feat.id, 0x777777FF);
    ui.End();

    // Wrapped, so a long title or a narrow column (Kanban) doesn't cut it off.
    ui.InsertGap(0, 4);
    ui.WrapText("font.ui", feat.title, 0xFFFFFFFF);
    if (!feat.description.empty()) {
      ui.InsertGap(0, 4);
      ui.WrapText("font.ui", feat.description, 0xBBBBBBFF);
    }

    // Metadata row: Tags, Dependencies, Source Links
    if (!feat.tags.empty() || !feat.depends_on.empty() || !feat.links.empty()) {
      ui.InsertGap(0, 6);
      ui.BeginRow();
        ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
        ui.SetAlign(0.0f, 0.5f);

        for (size_t t = 0; t < feat.tags.size(); t++) {
          std::string tag_lbl = "#" + feat.tags[t];
          if (PutPillBtn(ui, tag_lbl, TempStringBuf::Fmt("%s_tag_%d_%zu", id_prefix, idx, t),
                         rv.tag_filter == feat.tags[t], 0xBB9AF7FF)) {
            rv.tag_filter = (rv.tag_filter == feat.tags[t]) ? "" : feat.tags[t];
          }
          ui.InsertGap(4, 0);
        }

        if (!feat.depends_on.empty()) {
          std::string dep_lbl = unmet.empty()
            ? ("Deps: " + std::to_string(feat.depends_on.size()) + " ready")
            : ("Deps: " + std::to_string(unmet.size()) + "/" + std::to_string(feat.depends_on.size()) + " unmet");
          Rgba dep_col = unmet.empty() ? 0x9ECE6AFF : 0xF7768EFF;
          ui.MediaText("font.ui", dep_lbl, dep_col);
          ui.InsertGap(8, 0);
        }

        for (size_t l = 0; l < feat.links.size(); l++) {
          std::string link_lbl = feat.links[l].Format();
          if (PutPillBtn(ui, link_lbl, TempStringBuf::Fmt("%s_lnk_%d_%zu", id_prefix, idx, l),
                         false, 0x7DCFFFFF)) {
            NavigateToSourceLink(window, feat.links[l]);
          }
          ui.InsertGap(4, 0);
        }
      ui.End();
    }
  ui.End();
}

void PutRoadmapTabView(RedactorWindow &window, UiBuilder &ui)
{
  EnsureRoadmapLoaded(window);
  RoadmapView &rv = window.roadmap_view;
  MilestoneProgress overall = rv.ComputeOverallProgress();

  ui.BeginColumn();
    ui.SetID("roadmap_tab_root");
    ui.SetDims(ui.DimProp(1.0f), ui.DimProp(1.0f));
    ui.SetColor(0x1E1E1EFF);

    // 1. Top Header Bar
    ui.BeginColumn();
      ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
      ui.SetPadding(16, 12);
      ui.SetColor(0x252526FF);
      ui.SetBorder(0, 0x3C3C3CFF, 0, 0);

      ui.BeginRow();
        ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
        ui.SetAlign(0.0f, 0.5f);
        std::string header_title = rv.doc.title + " (v" + rv.doc.version + ")";
        ui.MediaText("font.ui", header_title, 0xFFFFFFFF);
        ui.Spring(1.0f);
        if (PutTextBtn(ui, "Reload", "rm_tab_reload")) {
          rv.LoadForWorkspace(GetProjectRoot(window));
        }
        ui.InsertGap(4, 0);
        if (PutTextBtn(ui, "Open TOML", "rm_tab_open_toml")) {
          OpenRoadmapTomlFile(window);
        }
      ui.End();

      // Layout modes, on their own row: with the title they don't fit a tab.
      ui.InsertGap(0, 8);
      ui.BeginRow();
        ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
        ui.SetAlign(0.0f, 0.5f);
        if (PutPillBtn(ui, "By Milestone", "rm_mode_ms", rv.layout_mode == RoadmapLayoutMode::BY_MILESTONE)) {
          rv.layout_mode = RoadmapLayoutMode::BY_MILESTONE;
        }
        ui.InsertGap(4, 0);
        if (PutPillBtn(ui, "Kanban", "rm_mode_kb", rv.layout_mode == RoadmapLayoutMode::KANBAN)) {
          rv.layout_mode = RoadmapLayoutMode::KANBAN;
        }
        ui.InsertGap(4, 0);
        if (PutPillBtn(ui, "List", "rm_mode_list", rv.layout_mode == RoadmapLayoutMode::LIST)) {
          rv.layout_mode = RoadmapLayoutMode::LIST;
        }
        ui.InsertGap(10, 0);

        if (PutPillBtn(ui, "+ Milestone", "rm_toggle_new_ms", rv.show_new_milestone_form)) {
          rv.show_new_milestone_form = !rv.show_new_milestone_form;
        }
      ui.End();

      ui.InsertGap(0, 6);
      ui.BeginRow();
        ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
        std::string summary = std::to_string(overall.complete) + "/" + std::to_string(overall.total) +
                              " Complete (" + std::to_string(overall.completion_percent) + "%)  •  " +
                              std::to_string(overall.in_progress) + " In Progress  •  " +
                              std::to_string(overall.planned) + " Planned  •  " +
                              std::to_string(overall.blocked) + " Blocked";
        ui.WrapText("font.ui", summary, 0x9ECE6AFF);
      ui.End();

      ui.InsertGap(0, 6);
      PutRoadmapProgressBar(ui, overall, 8.0f);

      if (!rv.last_error.empty()) {
        ui.InsertGap(0, 6);
        PutRoadmapError(ui, rv);
      }

      if (rv.HasDependencyCycle()) {
        ui.InsertGap(0, 6);
        ui.MediaText("font.ui", "Warning: Circular dependency detected in feature graph!", 0xF7768EFF);
      }

      // Optional New Milestone Creation Bar
      if (rv.show_new_milestone_form) {
        ui.InsertGap(0, 8);
        ui.BeginRow();
          ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
          ui.SetAlign(0.0f, 0.5f);
          ui.SetPadding(8, 6);
          ui.SetColor(0x1E2430FF);
          ui.SetBorder(0x445577FF);
          ui.MediaText("font.ui", "New Milestone:", 0x88CCFFFF);
          ui.InsertGap(8, 0);
          rv.new_milestone_title_input.Render(ui, "Milestone Title...", false);
          ui.InsertGap(6, 0);
          rv.new_milestone_version_input.Render(ui, "Version (e.g. v1.2)...", false);
          ui.InsertGap(6, 0);
          rv.new_milestone_date_input.Render(ui, "Target Date (YYYY-MM-DD)...", false);
          ui.InsertGap(8, 0);
          if (PutTextBtn(ui, "Create Milestone", "rm_create_ms_btn")) {
            if (!rv.new_milestone_title_input.buf.empty()) {
              rv.AddMilestone(rv.new_milestone_title_input.buf,
                              rv.new_milestone_version_input.buf,
                              rv.new_milestone_date_input.buf);
              rv.new_milestone_title_input.buf.clear();
              rv.new_milestone_title_input.cursor = 0;
              rv.new_milestone_version_input.buf.clear();
              rv.new_milestone_version_input.cursor = 0;
              rv.new_milestone_date_input.buf.clear();
              rv.new_milestone_date_input.cursor = 0;
              rv.show_new_milestone_form = false;
              rv.SaveToFile();
            }
          }
        ui.End();
      }
    ui.End();

    // 2. Filter & Search Toolbar: one row each, as together they're wider than a tab
    ui.BeginColumn();
      ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
      ui.SetPadding(16, 8);
      ui.SetColor(0x222222FF);
      ui.SetBorder(0, 0x333333FF, 0, 0);

      ui.BeginRow();
        ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
        rv.filter_input.Render(ui, "Search features, tags, files...", true);
      ui.End();
      ui.InsertGap(0, 6);

    ui.BeginRow();
      ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
      ui.SetAlign(0.0f, 0.5f);
      ui.MediaText("font.ui", "Status:", 0x888888FF);
      ui.InsertGap(4, 0);
      if (PutPillBtn(ui, "All", "rm_flt_st_all", !rv.status_filter.has_value())) {
        rv.status_filter = std::nullopt;
      }
      ui.InsertGap(3, 0);
      FeatureStatus all_statuses[] = {
        FeatureStatus::PLANNED, FeatureStatus::IN_PROGRESS,
        FeatureStatus::COMPLETE, FeatureStatus::BLOCKED
      };
      for (int s = 0; s < 4; s++) {
        FeatureStatus st = all_statuses[s];
        if (PutPillBtn(ui, RoadmapView::StatusDisplayName(st),
                       TempStringBuf::Fmt("rm_flt_st_%d", s),
                       rv.status_filter == st, RoadmapView::StatusColor(st))) {
          rv.status_filter = (rv.status_filter == st) ? std::nullopt : std::optional(st);
        }
        ui.InsertGap(3, 0);
      }

    ui.End();
    ui.InsertGap(0, 4);

    ui.BeginRow();
      ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
      ui.SetAlign(0.0f, 0.5f);
      ui.MediaText("font.ui", "Priority:", 0x888888FF);
      ui.InsertGap(4, 0);
      if (PutPillBtn(ui, "All", "rm_flt_pr_all", !rv.priority_filter.has_value())) {
        rv.priority_filter = std::nullopt;
      }
      ui.InsertGap(3, 0);
      FeaturePriority all_priorities[] = {
        FeaturePriority::LOW, FeaturePriority::MEDIUM,
        FeaturePriority::HIGH, FeaturePriority::CRITICAL
      };
      for (int p = 0; p < 4; p++) {
        FeaturePriority pr = all_priorities[p];
        if (PutPillBtn(ui, RoadmapView::PriorityDisplayName(pr),
                       TempStringBuf::Fmt("rm_flt_pr_%d", p),
                       rv.priority_filter == pr, RoadmapView::PriorityColor(pr))) {
          rv.priority_filter = (rv.priority_filter == pr) ? std::nullopt : std::optional(pr);
        }
        ui.InsertGap(3, 0);
      }

      if (!rv.filter_input.buf.empty() || rv.status_filter.has_value() ||
          rv.priority_filter.has_value() || !rv.milestone_filter.empty() || !rv.tag_filter.empty()) {
        ui.InsertGap(8, 0);
        if (PutTextBtn(ui, "Clear Filters", "rm_flt_clear_all")) {
          rv.ClearFilters();
        }
      }
    ui.End();
    ui.End();

    // 3. Main Split Body: Left (Milestones & Features) | Right (Feature Inspector)
    ui.BeginRow();
      ui.SetDims(ui.DimProp(1.0f), ui.DimProp(1.0f));

      // LEFT MAIN AREA (65%)
      ui.BeginColumn();
        ui.SetID("roadmap_tab_main_scroll");
        // The board's four columns need the whole width; elsewhere the
        // inspector takes 35%. Exactly that share: else wide content grows it.
        bool show_inspector = rv.layout_mode != RoadmapLayoutMode::KANBAN;
        ui.SetDims(ui.DimProp(show_inspector ? 0.65f : 1.0f), ui.DimProp(1.0f));
        ui.IgnoreContentSize();
        ui.SetOverflow(UiOverflow::CLIP, UiOverflow::SCROLL);
        ui.SetInteractive(false);
        ui.SetPadding(16, 14);
        ui.SetBorder(0, 0, 0, 0x333333FF);

        // Quick Add Feature Bar
        ui.BeginRow();
          ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
          ui.SetAlign(0.0f, 0.5f);
          rv.new_feature_input.Render(ui, "Add new feature to roadmap...", true);
          ui.InsertGap(8, 0);
          if (PutTextBtn(ui, "+ Add Feature", "rm_tab_add_feat")) {
            if (!rv.new_feature_input.buf.empty()) {
              std::string ms_id = (rv.milestone_filter == "__unassigned__") ? "" : rv.milestone_filter;
              rv.AddFeature(rv.new_feature_input.buf, ms_id);
              rv.new_feature_input.buf.clear();
              rv.new_feature_input.cursor = 0;
              rv.SaveToFile();
            }
          }
        ui.End();
        ui.InsertGap(0, 14);

        std::vector<int> filtered = rv.GetFilteredFeatureIndices();

        if (rv.layout_mode == RoadmapLayoutMode::BY_MILESTONE) {
          for (size_t m = 0; m < rv.doc.milestones.size(); m++) {
            const RoadmapMilestone &ms = rv.doc.milestones[m];
            if (!rv.milestone_filter.empty() && rv.milestone_filter != ms.id) continue;

            MilestoneProgress mp = rv.ComputeMilestoneProgress(ms.id);

            ui.BeginColumn();
              ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
              ui.SetPadding(12, 10);
              ui.SetColor(0x252529FF);
              ui.SetBorder(0x3B4252FF);

              ui.BeginRow();
                ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
                ui.SetAlign(0.0f, 0.5f);
                ui.MediaText("font.ui", ms.title, 0x88CCFFFF);
                if (!ms.target_version.empty()) {
                  ui.InsertGap(8, 0);
                  ui.MediaText("font.code", "[" + ms.target_version + "]", 0xBB9AF7FF);
                }
                if (!ms.target_date.empty()) {
                  ui.InsertGap(8, 0);
                  ui.MediaText("font.ui", "Target: " + ms.target_date, 0x999999FF);
                }
                ui.Spring(1.0f);
                std::string ms_prog_txt = std::to_string(mp.complete) + "/" + std::to_string(mp.total) +
                                          " (" + std::to_string(mp.completion_percent) + "%)";
                ui.MediaText("font.ui", ms_prog_txt, 0x9ECE6AFF);
                ui.InsertGap(8, 0);
                if (PutPillBtn(ui, (rv.milestone_filter == ms.id) ? "Filtered" : "Filter",
                               TempStringBuf::Fmt("rm_ms_hdr_flt_%zu", m),
                               rv.milestone_filter == ms.id)) {
                  rv.milestone_filter = (rv.milestone_filter == ms.id) ? "" : ms.id;
                }
              ui.End();

              if (!ms.description.empty()) {
                ui.InsertGap(0, 4);
                ui.MediaText("font.ui", ms.description, 0xAAAAAAFF);
              }
              ui.InsertGap(0, 6);
              PutRoadmapProgressBar(ui, mp, 6.0f);
              ui.InsertGap(0, 10);

              int ms_shown = 0;
              for (int idx : filtered) {
                if (rv.doc.features[idx].milestone_id == ms.id) {
                  PutRoadmapFeatureCard(window, ui, idx, "rm_ms");
                  ui.InsertGap(0, 6);
                  ms_shown++;
                }
              }
              if (ms_shown == 0) {
                ui.MediaText("font.ui", "No matching features in this milestone.", 0x777777FF);
              }
            ui.End();
            ui.InsertGap(0, 14);
          }

          // Unassigned Features Group
          std::vector<int> unassigned;
          for (int idx : filtered) {
            if (rv.doc.features[idx].milestone_id.empty() ||
                rv.FindMilestone(rv.doc.features[idx].milestone_id) == nullptr) {
              unassigned.push_back(idx);
            }
          }
          if (!unassigned.empty()) {
            ui.BeginColumn();
              ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
              ui.SetPadding(12, 10);
              ui.SetColor(0x232323FF);
              ui.SetBorder(0x3A3A3AFF);
              ui.MediaText("font.ui", "Unassigned / Backlog Features", 0xE0AF68FF);
              ui.InsertGap(0, 8);
              for (int idx : unassigned) {
                PutRoadmapFeatureCard(window, ui, idx, "rm_un");
                ui.InsertGap(0, 6);
              }
            ui.End();
          }
        } else if (rv.layout_mode == RoadmapLayoutMode::KANBAN) {
          FeatureStatus cols[] = {
            FeatureStatus::PLANNED,
            FeatureStatus::IN_PROGRESS,
            FeatureStatus::COMPLETE,
            FeatureStatus::BLOCKED
          };
          ui.BeginRow();
            ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
            for (int c = 0; c < 4; c++) {
              FeatureStatus col_st = cols[c];
              ui.BeginColumn();
                ui.SetDims(ui.DimProp(0.25f), ui.DimAuto());
                ui.IgnoreContentSize(); // equal columns, however long their cards' text
                ui.SetOverflow(UiOverflow::CLIP, UiOverflow::NONE);
                ui.SetPadding(6, 6);
                ui.SetColor(0x232326FF);
                ui.SetBorder(0x383838FF);

                ui.MediaText("font.ui", RoadmapView::StatusDisplayName(col_st),
                             RoadmapView::StatusColor(col_st));
                ui.InsertGap(0, 8);

                for (int idx : filtered) {
                  if (rv.doc.features[idx].status == col_st) {
                    PutRoadmapFeatureCard(window, ui, idx, TempStringBuf::Fmt("rm_kb_%d", c).data);
                    ui.InsertGap(0, 6);
                  }
                }
              ui.End();
              if (c < 3) ui.InsertGap(6, 0);
            }
          ui.End();
        } else {
          // Flat List View
          for (int idx : filtered) {
            PutRoadmapFeatureCard(window, ui, idx, "rm_lst");
            ui.InsertGap(0, 6);
          }
        }
      ui.End();

      // RIGHT INSPECTOR PANEL (35%)
      if (show_inspector) {
      ui.BeginColumn();
        ui.SetID("roadmap_tab_inspector_scroll");
        ui.SetDims(ui.DimProp(0.35f), ui.DimProp(1.0f));
        ui.IgnoreContentSize();
        ui.SetOverflow(UiOverflow::CLIP, UiOverflow::SCROLL);
        ui.SetInteractive(false);
        ui.SetPadding(16, 14);
        ui.SetColor(0x222327FF);

        RoadmapFeature *sel = rv.FindFeature(rv.selected_feature_id);
        if (!sel) {
          ui.MediaText("font.ui", "Select a feature to inspect details, dependencies, and source links.", 0x888888FF);
        } else {
          std::string sel_id = sel->id;

          ui.MediaText("font.ui", "FEATURE INSPECTOR", 0x88CCFFFF);

          if (sel) {
            ui.InsertGap(0, 8);
            ui.WrapText("font.ui", sel->title, 0xFFFFFFFF);
            ui.InsertGap(0, 2);
            ui.MediaText("font.code", "ID: " + sel->id, 0x888888FF);
            if (!sel->description.empty()) {
              ui.InsertGap(0, 6);
              ui.WrapText("font.ui", sel->description, 0xCCCCCCFF);
            }

            // Status Selector
            ui.InsertGap(0, 14);
            ui.MediaText("font.ui", "STATUS", 0x88CCFFFF);
            ui.InsertGap(0, 4);
            ui.BeginRow();
              ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
              FeatureStatus sts[] = {
                FeatureStatus::PLANNED, FeatureStatus::IN_PROGRESS,
                FeatureStatus::COMPLETE, FeatureStatus::BLOCKED
              };
              for (int s = 0; s < 4; s++) {
                if (PutPillBtn(ui, RoadmapView::StatusDisplayName(sts[s]),
                               TempStringBuf::Fmt("rm_insp_st_%d", s),
                               sel->status == sts[s], RoadmapView::StatusColor(sts[s]))) {
                  rv.SetFeatureStatus(sel_id, sts[s]);
                  rv.SaveToFile();
                }
                ui.InsertGap(4, 0);
              }
            ui.End();

            // Priority Selector
            ui.InsertGap(0, 12);
            ui.MediaText("font.ui", "PRIORITY", 0x88CCFFFF);
            ui.InsertGap(0, 4);
            ui.BeginRow();
              ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
              FeaturePriority prs[] = {
                FeaturePriority::LOW, FeaturePriority::MEDIUM,
                FeaturePriority::HIGH, FeaturePriority::CRITICAL
              };
              for (int p = 0; p < 4; p++) {
                if (PutPillBtn(ui, RoadmapView::PriorityDisplayName(prs[p]),
                               TempStringBuf::Fmt("rm_insp_pr_%d", p),
                               sel->priority == prs[p], RoadmapView::PriorityColor(prs[p]))) {
                  rv.SetFeaturePriority(sel_id, prs[p]);
                  rv.SaveToFile();
                }
                ui.InsertGap(4, 0);
              }
            ui.End();

            // Milestone Assignment
            ui.InsertGap(0, 12);
            ui.MediaText("font.ui", "MILESTONE", 0x88CCFFFF);
            ui.InsertGap(0, 4);
            ui.BeginColumn();
              ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
              if (PutPillBtn(ui, "Unassigned", "rm_insp_ms_none", sel->milestone_id.empty())) {
                sel->milestone_id.clear();
                rv.dirty = true;
                rv.SaveToFile();
              }
              ui.InsertGap(0, 3);
              for (size_t m = 0; m < rv.doc.milestones.size(); m++) {
                const auto &ms = rv.doc.milestones[m];
                if (PutPillBtn(ui, ms.title, TempStringBuf::Fmt("rm_insp_ms_%zu", m),
                               sel->milestone_id == ms.id)) {
                  sel->milestone_id = ms.id;
                  rv.dirty = true;
                  rv.SaveToFile();
                }
                ui.InsertGap(0, 3);
              }
            ui.End();

            // Tags Section
            ui.InsertGap(0, 12);
            ui.MediaText("font.ui", "TAGS", 0x88CCFFFF);
            ui.InsertGap(0, 4);
            ui.BeginRow();
              ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
              for (size_t t = 0; t < sel->tags.size(); t++) {
                std::string t_lbl = "#" + sel->tags[t] + " [x]";
                if (PutPillBtn(ui, t_lbl, TempStringBuf::Fmt("rm_insp_rmtag_%zu", t), false, 0xBB9AF7FF)) {
                  rv.RemoveTag(sel_id, sel->tags[t]);
                  rv.SaveToFile();
                  break;
                }
                ui.InsertGap(4, 0);
              }
            ui.End();
            ui.InsertGap(0, 4);
            ui.BeginRow();
              ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
              rv.new_tag_input.Render(ui, "Add tag...", true);
              ui.InsertGap(4, 0);
              if (PutTextBtn(ui, "+ Tag", "rm_insp_add_tag")) {
                if (!rv.new_tag_input.buf.empty()) {
                  rv.AddTag(sel_id, rv.new_tag_input.buf);
                  rv.new_tag_input.buf.clear();
                  rv.new_tag_input.cursor = 0;
                  rv.SaveToFile();
                }
              }
            ui.End();

            // Dependencies Section
            ui.InsertGap(0, 14);
            ui.MediaText("font.ui", "DEPENDENCIES (DEPENDS ON)", 0x88CCFFFF);
            ui.InsertGap(0, 4);
            if (sel->depends_on.empty()) {
              ui.MediaText("font.ui", "No dependencies.", 0x777777FF);
            } else {
              for (size_t d = 0; d < sel->depends_on.size(); d++) {
                std::string dep_id = sel->depends_on[d];
                const RoadmapFeature *dep_feat = rv.FindFeature(dep_id);
                bool dep_done = (dep_feat && dep_feat->status == FeatureStatus::COMPLETE);
                std::string dep_title = dep_feat ? dep_feat->title : dep_id;
                std::string dep_txt = (dep_done ? "[DONE] " : "[UNMET] ") + dep_title;

                ui.BeginRow();
                  ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
                  ui.SetAlign(0.0f, 0.5f);
                  if (PutPillBtn(ui, dep_txt, TempStringBuf::Fmt("rm_insp_dep_go_%zu", d),
                                 false, dep_done ? 0x9ECE6AFF : 0xF7768EFF)) {
                    rv.selected_feature_id = dep_id;
                  }
                  ui.InsertGap(4, 0);
                  if (PutTextBtn(ui, "x", TempStringBuf::Fmt("rm_insp_dep_rm_%zu", d))) {
                    rv.RemoveDependency(sel_id, dep_id);
                    rv.SaveToFile();
                    break;
                  }
                ui.End();
                ui.InsertGap(0, 3);
              }
            }

            // Add Dependency Selector (cycle-safe)
            ui.InsertGap(0, 6);
            ui.MediaText("font.ui", "Add Dependency:", 0x999999FF);
            ui.InsertGap(0, 4);
            for (size_t f = 0; f < rv.doc.features.size(); f++) {
              const auto &cand = rv.doc.features[f];
              if (cand.id == sel_id) continue;
              if (std::find(sel->depends_on.begin(), sel->depends_on.end(), cand.id) != sel->depends_on.end()) continue;
              if (rv.WouldCreateCycle(sel_id, cand.id)) continue;

              std::string add_dep_lbl = "+ " + cand.title;
              if (PutPillBtn(ui, add_dep_lbl, TempStringBuf::Fmt("rm_insp_add_dep_%zu", f), false, 0xAAAAAAFF)) {
                rv.AddDependency(sel_id, cand.id);
                rv.SaveToFile();
                break;
              }
              ui.InsertGap(0, 2);
            }

            // Source File Links Section
            ui.InsertGap(0, 14);
            ui.MediaText("font.ui", "SOURCE LINKS", 0x88CCFFFF);
            ui.InsertGap(0, 4);
            for (size_t l = 0; l < sel->links.size(); l++) {
              SourceLink link_copy = sel->links[l];
              ui.BeginRow();
                ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
                ui.SetAlign(0.0f, 0.5f);
                if (PutPillBtn(ui, "Open " + link_copy.Format(),
                               TempStringBuf::Fmt("rm_insp_lnk_open_%zu", l),
                               false, 0x7DCFFFFF)) {
                  NavigateToSourceLink(window, link_copy);
                }
                ui.InsertGap(4, 0);
                if (PutTextBtn(ui, "x", TempStringBuf::Fmt("rm_insp_lnk_rm_%zu", l))) {
                  rv.RemoveSourceLink(sel_id, l);
                  rv.SaveToFile();
                  break;
                }
              ui.End();
              ui.InsertGap(0, 3);
            }

            ui.InsertGap(0, 4);
            if (PutTextBtn(ui, "+ Link Active Editor Cursor", "rm_insp_link_cursor")) {
              LinkActiveEditorCursorToFeature(window, sel_id);
            }
            ui.InsertGap(0, 4);
            ui.BeginRow();
              ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
              rv.new_link_input.Render(ui, "path/to/file.cpp:42", true);
              ui.InsertGap(4, 0);
              if (PutTextBtn(ui, "+ Link", "rm_insp_add_link")) {
                if (!rv.new_link_input.buf.empty()) {
                  SourceLink sl = SourceLink::Parse(rv.new_link_input.buf);
                  if (!sl.file.empty()) {
                    rv.AddSourceLink(sel_id, sl.file, sl.line);
                    rv.new_link_input.buf.clear();
                    rv.new_link_input.cursor = 0;
                    rv.SaveToFile();
                  }
                }
              }
            ui.End();

            // Last, away from the controls used often.
            ui.InsertGap(0, 18);
            if (PutPillBtn(ui, "Delete Feature", "rm_insp_del_feat", false, 0xF7768EFF)) {
              rv.RemoveFeature(sel_id);
              rv.SaveToFile();
            }
          }
        }
      ui.End();
      }
    ui.End();
  ui.End();
}
