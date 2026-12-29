#pragma once
#include "Button.hpp"
#include "Redactor_Views.hpp"

#include "FileIcons.hpp"
#include "ContextMenu.hpp"
#include "ActionMenu.hpp"
#include "Popup.hpp"
#include "Terminal/TerminalUI.hpp"
#include "FileTree.hpp"
#include "DockTree.hpp"
#include <cmath>
#include <filesystem>
#include "Basics/Clipboard.hpp"
#include "Basics/StringSearch.hpp"
#include "Ext/UmkaHostApi.hpp"
#include "Ext/UmkaRunner.hpp"
#include "Doctor/Doctor.hpp"

// Source Control is the Git extension's panel ("git/git", see extensions/git/plugin.toml).
// SidebarViewKind::GIT stays as its name in saved sessions and settings; it is
// resolved to that panel here. Empty when the extension is missing or disabled.
static std::string GitPanelKey(RedactorWindow &window)
{
  auto it = window.app->ext_host.panels.find("git/git");
  if (it == window.app->ext_host.panels.end() || !window.app->ext_host.IsPluginEnabled(it->second.plugin)) {
    return "";
  }
  return it->first;
}

bool SelectGitPanel(RedactorWindow &window)
{
  std::string key = GitPanelKey(window);
  if (key.empty()) return false;
  window.sidebar_view = SidebarViewKind::PLUGIN_PANEL;
  window.plugin_panel = key;
  return true;
}

// SQLite Explorer is the SQLite extension's panel ("sqlite/explorer", see extensions/sqlite/plugin.toml).
// SidebarViewKind::SQLITE resolves to this panel when the extension is active.
static std::string SqlitePanelKey(RedactorWindow &window)
{
  auto it = window.app->ext_host.panels.find("sqlite/explorer");
  if (it == window.app->ext_host.panels.end() || !window.app->ext_host.IsPluginEnabled(it->second.plugin)) {
    return "";
  }
  return it->first;
}

bool SelectSqlitePanel(RedactorWindow &window)
{
  std::string key = SqlitePanelKey(window);
  if (key.empty()) return false;
  window.sidebar_view = SidebarViewKind::PLUGIN_PANEL;
  window.plugin_panel = key;
  return true;
}

bool OpenSqliteDatabase(RedactorWindow &window, const std::string &path)
{
  window.layout.show_sidebar = true;
  window.layout.show_sidebar_panel = true;

  // Try the full-featured SQLite extension first
  if (SelectSqlitePanel(window)) {
    auto runner = ScriptHost::GetUmkaRunner("sqlite");
    if (runner && runner->IsAlive() && window.app) {
      window.app->ext_host.CallUmkaOnWindow(&window, runner, [&]() {
        if (!path.empty() && runner->HasEntry("connect")) {
          runner->CallEntryWithStrArgs("connect", {path});
        }
        // Focus existing scratch editor or open a new query editor
        bool has_scratch = false;
        if (window.app) {
          for (size_t i = 0; i < window.app->editor_controller.editors.size(); i++) {
            auto &ed = window.app->editor_controller.editors[i];
            if (ed->is_sql_scratch) {
              ed->Focus();
              EnsureEditorInTabs(window, (int)i);
              has_scratch = true;
              break;
            }
          }
        }
        if (!has_scratch && runner->HasEntry("newQueryEditor")) {
          runner->CallEntry("newQueryEditor");
          if (window.app && !window.app->editor_controller.editors.empty()) {
            auto *ed = window.app->editor_controller.editors.back().get();
            if (ed) {
              ed->is_sql_scratch = true;
              ed->file_target.filename = "query.sql";
              ed->file_target.is_file = true;
            }
          }
        }
      });
      ExtHost::MarkPanelsStale(window.app->ext_host.panels, "sqlite");

      if (!path.empty() && !FS::IsDir(path)) {
        SDL_SetWindowTitle(window.sdl_window, ("Redactor SQLite - " + FS::GetFileName(path)).c_str());
      } else {
        SDL_SetWindowTitle(window.sdl_window, "Redactor SQLite Explorer");
      }
      return true;
    }
  }

  Doctor::LogWarning("SQLite extension is unavailable or disabled");
  return false;
}

std::vector<SidebarEntry> SidebarEntries(RedactorWindow &window)
{
  struct Builtin { SidebarViewKind kind; const char *title; const char *icon; };
  static constexpr Builtin builtins[] = {
    {SidebarViewKind::OUTLINE,  "Outline",            "img.icons.outline"},
    {SidebarViewKind::GIT,      "Source Control",     "img.icons.git"},
    {SidebarViewKind::SEARCH,   "Search",             "img.icons.search"},
    {SidebarViewKind::AGENT,    "Agent",              "img.icons.agent"},
    {SidebarViewKind::DOCTOR,   "Diagnostics",        "img.icons.doctor"},
    {SidebarViewKind::SQLITE,   "SQLite",             "img.icons.sqlite"},
    {SidebarViewKind::DEBUGGER, "Debugger",           "img.icons.debugger"},
    {SidebarViewKind::PULLS,    "Pull Requests",      "img.icons.pull_request"},
    {SidebarViewKind::ROADMAP,  "Roadmap & Features", "img.icons.roadmap"},
  };
  const std::string git_key = GitPanelKey(window);
  const std::string sqlite_key = SqlitePanelKey(window);

  std::vector<SidebarEntry> entries;
  for (const Builtin &b : builtins) {
    SidebarEntry entry{SidebarKindToString(b.kind), b.title, b.icon, b.kind, ""};
    // Source Control and SQLite are their extensions' panels: none without them.
    if (b.kind == SidebarViewKind::GIT) {
      if (git_key.empty()) continue;
      entry.panel = git_key;
    } else if (b.kind == SidebarViewKind::SQLITE) {
      if (sqlite_key.empty()) continue;
      entry.panel = sqlite_key;
    }
    entries.push_back(std::move(entry));
  }
  // Plugin panels (see Ext/Extension.hpp), in key order
  for (auto &[key, panel] : window.app->ext_host.panels) {
    if (!window.app->ext_host.IsPluginEnabled(panel.plugin)) continue;
    if (key == git_key || key == sqlite_key) continue;
    std::string icon = "img.icons." + (panel.decl.icon.empty() ? std::string("panel") : panel.decl.icon);
    if (!window.res.pack.GetImage(icon)) icon = "img.icons.panel";
    entries.push_back({key, panel.decl.title, icon, SidebarViewKind::PLUGIN_PANEL, key});
  }

  // The configured order first, then the rest in the order above.
  const std::vector<std::string> &order = window.app->config.sidebar_order;
  std::stable_sort(entries.begin(), entries.end(), [&](const SidebarEntry &a, const SidebarEntry &b) {
    auto ia = std::find(order.begin(), order.end(), a.id);
    auto ib = std::find(order.begin(), order.end(), b.id);
    return ia < ib;
  });
  return entries;
}

bool SidebarEntryShown(const RedactorApp &app, const std::string &id)
{
  if (id == SidebarKindToString(SidebarViewKind::AGENT) && !AgentEnabled(app)) return false;
  const auto &hidden = app.config.sidebar_hidden;
  return std::find(hidden.begin(), hidden.end(), id) == hidden.end();
}

void SetSidebarEntryShown(RedactorWindow &window, const std::string &id, bool shown)
{
  Config &config = window.app->config;
  auto &hidden = config.sidebar_hidden;
  hidden.erase(std::remove(hidden.begin(), hidden.end(), id), hidden.end());
  if (id == SidebarKindToString(SidebarViewKind::AGENT)) {
    // Not just hidden: off stops the agents and removes the panel and its commands.
    config.agent_enabled = shown;
    AgentApplyEnabled(*window.app);
  } else if (!shown) {
    hidden.push_back(id);
  }
  window.app->SaveConfig();
}

void MoveSidebarEntry(RedactorWindow &window, const std::string &id, int delta)
{
  std::vector<SidebarEntry> entries = SidebarEntries(window);
  auto it = std::find_if(entries.begin(), entries.end(), [&](const SidebarEntry &e) { return e.id == id; });
  if (it == entries.end()) return;
  ptrdiff_t from = it - entries.begin(), to = from + delta;
  if (to < 0 || to >= (ptrdiff_t)entries.size()) return;
  std::swap(entries[from], entries[to]);

  // Keep the places of entries missing now (a disabled extension's panels) after the ones shown.
  std::vector<std::string> order;
  for (const SidebarEntry &e : entries) order.push_back(e.id);
  for (const std::string &old : window.app->config.sidebar_order) {
    if (std::find(order.begin(), order.end(), old) == order.end()) order.push_back(old);
  }
  window.app->config.sidebar_order = std::move(order);
  window.app->SaveConfig();
}

static bool SidebarEntryActive(RedactorWindow &window, const SidebarEntry &entry)
{
  if (!entry.panel.empty()) {
    return window.sidebar_view == SidebarViewKind::PLUGIN_PANEL && window.plugin_panel == entry.panel;
  }
  return window.sidebar_view == entry.kind;
}

// RedactorWindow overload for PutSidebar
void PutSidebar(RedactorWindow &window, UiBuilder &ui, SidebarViewKind view)
{
  if (!window.layout.show_sidebar) {
    return;
  }

  // A saved session can still say GIT: show the Git panel, or the file tree without the extension.
  if (window.sidebar_view == SidebarViewKind::GIT && !SelectGitPanel(window)) {
    window.sidebar_view = SidebarViewKind::FILE_TREE;
  }
  // A saved session or action can say SQLITE: route to the SQLite extension panel, or file tree if disabled.
  if (window.sidebar_view == SidebarViewKind::SQLITE && !SelectSqlitePanel(window)) {
    window.sidebar_view = SidebarViewKind::FILE_TREE;
  }
  view = window.sidebar_view;

  // The side setting decides which side of the editor each part goes on.
  bool right_side = window.app->config.sidebar_side == "right";
  // The separator sits between the panel and the editor, and between the panel and the activity bar.
  Rgba separator_side_border = 0x444444FF;

  // Vertical activity bar — one icon per view, stacked top to bottom
  // instead of squeezed into the header row alongside the title.
  auto put_activity_bar = [&]() {
    ui.BeginColumn();
      ui.SetDims(ui.DimAuto(), ui.DimProp(1));
      ui.SetColor(0x2A2A2AFF);
      if (right_side) {
        ui.SetBorder(0, 0, separator_side_border, 0);
      } else {
        ui.SetBorder(0, 0, 0, separator_side_border);
      }
      ui.SetPadding(4, 6);

      // Clicking the open view's icon folds the panel; any other icon opens its view.
      auto put_button = [&](const SidebarEntry &entry) {
        bool is_active = SidebarEntryActive(window, entry);
        if (PutIconButton(ui, entry.icon.c_str(), 21, entry.id.c_str(),
                          is_active && window.layout.show_sidebar_panel, entry.title.c_str())) {
          if (is_active) {
            window.layout.show_sidebar_panel = !window.layout.show_sidebar_panel;
          } else {
            window.sidebar_view = entry.panel.empty() ? entry.kind : SidebarViewKind::PLUGIN_PANEL;
            window.plugin_panel = entry.panel;
            window.layout.show_sidebar_panel = true;
          }
        }
      };

      // The File Tree, Extensions and Settings are always there; the rest
      // are configured in Settings (or hidden from their icon's context menu).
      // Kept on the window: the tooltips point into it until the frame ends.
      std::vector<SidebarEntry> &bar = window.activity_bar;
      bar = {{"file_tree", "File Tree", "img.icons.file_tree", SidebarViewKind::FILE_TREE, ""}};
      for (SidebarEntry &entry : SidebarEntries(window)) {
        if (SidebarEntryShown(*window.app, entry.id)) bar.push_back(std::move(entry));
      }
      size_t bottom = bar.size();
      bar.push_back({"extensions", "Extensions", "img.icons.extensions", SidebarViewKind::EXTENSIONS, ""});
      bar.push_back({"settings", "Settings", "img.icons.settings", SidebarViewKind::SETTINGS, ""});

      for (size_t i = 0; i < bar.size(); i++) {
        if (i == bottom) {
          // Push extensions, settings and terminal to the bottom of the activity bar
          ui.BeginColumn();
            ui.SetDims(ui.DimAuto(), ui.DimProp(1));
          ui.End();
        }
        put_button(bar[i]);
        if (i > 0 && i < bottom) {
          window.RegisterContextZone({.zone = RedactorWindow::ContextZone::ACTIVITY_BAR,
                                      .hash = ui.current->last_child->hash, .target_path = bar[i].id});
        }
        ui.InsertGap(0, 4);
      }
      if (PutIconButton(ui, "img.icons.term", 21, "termbtn", window.layout.show_term, "Toggle Terminal")) {
        window.layout.show_term = !window.layout.show_term;
        if (window.terminal_ui) {
          window.terminal_ui->is_focused = window.layout.show_term;
        }
        if (window.GetEditor()) {
          window.GetEditor()->is_focused = !window.layout.show_term;
        }
      }
    ui.End();
  };

  auto put_panel = [&]() {
    if (window.layout.show_sidebar_panel) {
      ui.BeginColumn();
        ui.SetDims(ui.DimPx(window.layout.sidebar_width), ui.DimProp(1));
        ui.SetID("sidebar_panel");
        ui.SetColor(0x333333FF);
        if (right_side) {
          ui.SetBorder(0, 0, separator_side_border, 0);
        } else {
          ui.SetBorder(0, 0, 0, separator_side_border);
        }

        ui.BeginRow();
          ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
          ui.SetPadding(6, 6);
          Rgba header_text_color = 0xFFFFFFFF;
          switch (view) {
          case SidebarViewKind::HOME:
            ui.MediaText("font.ui", "Home", header_text_color);
            break;
          case SidebarViewKind::FILE_TREE:
            ui.MediaText("font.ui", "File Tree", header_text_color);
            break;
          case SidebarViewKind::OUTLINE:
            ui.MediaText("font.ui", "Outline", header_text_color);
            break;
          case SidebarViewKind::REFERENCES:
            ui.MediaText("font.ui", "References", header_text_color);
            break;
          case SidebarViewKind::GIT: // resolved to the Git panel above
            break;
          case SidebarViewKind::DOCTOR:
            ui.MediaText("font.ui", "Doctor", header_text_color);
            break;
          case SidebarViewKind::EXTENSIONS:
            ui.MediaText("font.ui", "Extensions", header_text_color);
            break;
          case SidebarViewKind::SEARCH:
            ui.MediaText("font.ui", "Search", header_text_color);
            break;
          case SidebarViewKind::SQLITE:
            ui.MediaText("font.ui", "SQLite", header_text_color);
            break;
          case SidebarViewKind::DEBUGGER:
            ui.MediaText("font.ui", "Debugger", header_text_color);
            break;
          case SidebarViewKind::AGENT:
            ui.MediaText("font.ui", "Agent", header_text_color);
            break;
          case SidebarViewKind::PULLS:
            ui.MediaText("font.ui", "Pull Requests", header_text_color);
            break;
          case SidebarViewKind::ROADMAP:
            ui.MediaText("font.ui", "Roadmap", header_text_color);
            break;
          case SidebarViewKind::SETTINGS:
            ui.MediaText("font.ui", "Settings", header_text_color);
            break;
          case SidebarViewKind::PLUGIN_PANEL: {
            auto it = window.app->ext_host.panels.find(window.plugin_panel);
            bool enabled = (it != window.app->ext_host.panels.end() && window.app->ext_host.IsPluginEnabled(it->second.plugin));
            ui.MediaText("font.ui", enabled ? it->second.decl.title : std::string("Plugin"), header_text_color);
            break;
          }
          }
          ui.SetBorder(0, 0x444444FF, 0, 0);
        ui.End();

        ui.BeginColumn();
          ui.SetDims(ui.DimProp(1.0f), ui.DimProp(1.0f));
          PutSidebarView(window, ui, view);
        ui.End();
      ui.End();
    }
  };

  ui.BeginRow();
    ui.SetDims(ui.DimAuto(), ui.DimProp(1));
    if (right_side) {
      put_panel();
      put_activity_bar();
    } else {
      put_activity_bar();
      put_panel();
    }
  ui.End();
}

// Helper button for sidebar views
static bool PutTextBtn(UiBuilder &ui, std::string_view label, std::string_view id)
{
  bool clicked = false;
  ui.BeginRow();
    ui.SetID(id);
    ui.SetPointerCursor();
    ui.SetPadding(6, 4);
    if (ui.IsHovered()) {
      ui.SetColor(0x444444FF);
    } else {
      ui.SetColor(0x333333FF);
    }
    ui.SetBorder(0x555555FF);
    if (ui.IsClicked()) {
      clicked = true;
    }
    const char *btn_font = ui.res->GetFont("font.sidebar") ? "font.sidebar" : "font.ui";
    ui.MediaText(btn_font, label, 0xCCCCCCFF);
  ui.End();
  return clicked;
}

// RedactorWindow overload for PutSidebarView
void PutSidebarView(RedactorWindow &window, UiBuilder &ui, SidebarViewKind view)
{
  const char *sfont = window.res.pack.GetFont("font.sidebar") ? "font.sidebar" : "font.ui";
  switch (view) {
  case SidebarViewKind::HOME: {
    ExactColor home_heading{window.app->hl.GetOr(window.app->hl.Map("editor.scope.keyword"), {0x88CCFFFF}).color};
    ui.SetPadding(10, 10);
    ui.BeginColumn();
      ui.SetDims(ui.DimProp(1), ui.DimProp(1));
      ui.SetID("home_sidebar_scroll");
      ui.SetOverflow(UiOverflow::CLIP, UiOverflow::SCROLL);
      ui.SetInteractive(false);

      ui.MediaText(sfont, "Quick Actions", home_heading);
      ui.InsertGap(0, 8);
      if (Button(ui, "New File", false, sfont)) {
        OpenEmptyFile(window);
      }
      ui.InsertGap(0, 4);
      if (Button(ui, "Open File...", false, sfont)) {
        window.OpenFileDialog();
      }
      ui.InsertGap(0, 4);
      if (Button(ui, "Open Folder...", false, sfont)) {
        OpenFolderDialog(window);
      }
      ui.InsertGap(0, 4);
      if (Button(ui, "Save Session", false, sfont)) {
        auto captured = CaptureSession(window);
        window.app->session_storage.SaveSession(captured);
      }

      ui.InsertGap(0, 16);
      ui.MediaText(sfont, "Recent Files", home_heading);
      ui.InsertGap(0, 8);

      if (window.file_tree.has_value() && window.file_tree->GetRoot()) {
        int count = 0;
        auto *child = window.file_tree->GetChild(*window.file_tree->GetRoot());
        while (child && count < 15) {
          if (!child->is_directory) {
            std::string path_str = child->path.string();
            std::string file_name = FS::GetFileName(path_str);
            ui.BeginRow();
              ui.SetID(TempStringBuf::Fmt("home_file_%d", count));
              ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
              ui.SetPadding(6, 3);
              ui.SetPointerCursor();
              if (ui.IsHovered()) ui.SetColor(0x444444FF);
              if (ui.IsClicked()) {
                TryOpenFile(window, path_str);
              }
              ui.MediaImage("img.icons.open_file", 14, 0xAAAAAAFF);
              ui.InsertGap(6, 0);
              ui.MediaText(sfont, file_name, 0xCCCCCCFF);
            ui.End();
            count++;
          }
          child = window.file_tree->GetSibling(*child);
        }
        if (count == 0) {
          ui.MediaText(sfont, "No files found.", 0xAAAAAAFF);
        }
      } else {
        ui.MediaText(sfont, "No project open.", 0xAAAAAAFF);
      }
    ui.End();
    break;
  }
  case SidebarViewKind::FILE_TREE:
    ui.SetPadding(10, 10);
    if (window.file_tree.has_value()) {
      ui.BeginColumn();
        ui.SetDims(ui.DimProp(1), ui.DimProp(1));
        ui.SetID("FileTree");
        ui.SetOverflow(UiOverflow::CLIP, UiOverflow::SCROLL);
        ui.SetInteractive(false); // scroll container must not steal hover from child rows
        window.file_tree_drag.shown_target = std::move(window.file_tree_drag.drop_target);
        window.file_tree_drag.drop_target.clear();
        window.file_tree_drag.over_row = false;
        // Empty space in the tree is the root's menu (Create File, Paste);
        // registered before the rows, which sit on top of it.
        window.RegisterContextZone({.zone = RedactorWindow::ContextZone::FILE_TREE, .hash = ui.current->hash,
                                    .target_path = window.file_tree->GetRoot()->path.string()});
        PutFileTree(window, ui, *window.file_tree, *window.file_tree->GetRoot());
        // Empty space below the rows is the project root: how things get
        // moved out of folders without hunting for the root row.
        if (window.file_tree_drag.is_dragging && !window.file_tree_drag.over_row) {
          FocusElement *fe = window.focus.Get(ui.current->hash);
          SDL_FPoint mp = {(F32)window.focus.mouse_x, (F32)window.focus.mouse_y};
          std::string root = window.file_tree->GetRoot()->path.string();
          if (fe && SDL_PointInRectFloat(&mp, &fe->rect) && FileTree::CanMove(window.file_tree_drag.drag_path, root)) {
            window.file_tree_drag.drop_target = root;
          }
        }
      ui.End();
    } else {
      ui.BeginRow();
        ui.SetDims(ui.DimProp(1), ui.DimAuto());
        ui.MediaText(sfont, "No project is open", 0xFFFFFFFF);
        ui.Spring(1);
        if (Button(ui, "Open something", false, sfont)) {
          OpenFolderDialog(window);
        }
      ui.End();
    }
    break;
  case SidebarViewKind::DOCTOR: {
    ui.SetPadding(10, 10);
    ui.BeginColumn();
      ui.SetDims(ui.DimProp(1), ui.DimProp(1));
      ui.SetID("Doctor");
      ui.SetOverflow(UiOverflow::CLIP, UiOverflow::SCROLL);

      const auto *diags = window.GetEditor() ? window.GetEditor()->GetDiagnostics() : nullptr;
      // print diagnostics
      if (!diags || diags->empty()) {
        ui.MediaText(sfont, "No diagnostics available", 0xFFFFFFFF);
      } else {
        for (const auto & diag : *diags) {
          char diagnostic[1024];
          snprintf(diagnostic, sizeof(diagnostic), "(%zu-%zu): %s%s%s",
          diag.line_start + 1, diag.line_end + 1,
          diag.source.empty() ? "" : ("[" + diag.source + "] ").c_str(),
          diag.msg.c_str(),
          diag.code.empty() ? "" : (" (" + diag.code + ")").c_str());
          ui.MediaText(sfont, diagnostic, 0xFFFFFFFF);
        }
      }

      ui.MediaText(sfont, "Profiling", 0x999999FF);
      Doctor::IterProfileStats([&](const Doctor::ProfileStat &stat) {
        char line[256];
        snprintf(line, sizeof(line), "%s: last %.2fms avg %.2fms max %.2fms (n=%zu)",
                 stat.name.c_str(), stat.last_us/1000.0, stat.avg_us/1000.0,
                 stat.max_us/1000.0, stat.count);
        ui.MediaText(sfont, line, 0xFFFFFFFF);
      });
    ui.End();
    break;
  }
  case SidebarViewKind::EXTENSIONS:
    if (window.app->ext_host.extensions.size() == 0) {
      ui.SetPadding(10, 10);
      ui.MediaText(sfont, "No extensions found", 0xFFFFFFFF);
    }

    for (Ext &ext : window.app->ext_host.extensions) {
      ui.BeginRow();
        ui.SetID("ext_" + ext.name);
        ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
        ui.SetPadding(10, 10);
        ui.SetInteractive(true);
        if (ui.IsHovered()) {
          ui.SetColor(0x333333FF);
        }
        if (ui.IsClicked()) {
          auto &editors = window.app->editor_controller.editors;
          window.app->editor_controller.OpenSpecialEditor(*window.app->lsp_service, window.app->hl, SpecialEditorKind::EXTENSION_DETAIL, ext.name);
          for (int i = 0; i < (int)editors.size(); i++) {
            if (editors[i]->is_extension_detail && editors[i]->extension_name == ext.name) {
              EnsureEditorInTabs(window, i);
              break;
            }
          }
        }
        
        ui.BeginColumn();
          ui.SetPadding(20, 10);
          ui.MediaImage("img.icons.extensions", 32, ext.is_enabled ? 0xFFFFFFFF : 0x777777FF);
        ui.End();
        ui.BeginColumn();
          ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
          ui.MediaText(sfont, ext.name, ext.is_enabled ? 0xFFFFFFFF : 0x777777FF);
          ui.Spring(1.0f);
          ui.MediaText(sfont, ext.path, 0x999999FF);
        ui.End();
        ui.SetBorder(0, 0x444444FF, 0, 0);
      ui.End();
    }
    break;
  case SidebarViewKind::GIT:
    // Source Control is the Git extension's panel now (see PutSidebar).
    break;
  case SidebarViewKind::SEARCH: {
    ui.SetPadding(10, 10);
    SearchView &sv = window.search_view;

    // Search Mode Switcher: Text vs AI Semantic
    ui.BeginRow();
      ui.SetDims(ui.DimProp(1), ui.DimAuto());
      ui.SetPadding(2, 2);
      if (PutTextBtn(ui, "Text", "btn_search_text")) {
        sv.kind = SearchKind::TEXT;
        Buffer *buf = window.GetEditor() ? &window.GetEditor()->buffer : nullptr;
        sv.Execute(buf);
      }
      ui.InsertGap(6, 0);
      if (PutTextBtn(ui, "AI Semantic", "btn_search_semantic")) {
        sv.kind = SearchKind::SEMANTIC;
        sv.ExecuteSemantic(window.app->llm_service.retriever);
      }
      ui.InsertGap(8, 0);
      if (sv.kind == SearchKind::SEMANTIC) {
        std::string stats = std::string(TempStringBuf::Fmt("%zu chunks", window.app->llm_service.retriever.GetChunkCount()).data);
        ui.MediaText(sfont, stats, 0x9ECE6AFF);
      }
    ui.End();

    ui.InsertGap(0, 6);

    // Search query input row
    {
      const char *hint = (sv.kind == SearchKind::SEMANTIC) ? "Describe what to find..." : "Type to search...";
      if (sv.query_input.Render(ui, hint, true)) {
        sv.path_input.focused = false;
      }
    }

    ui.InsertGap(0, 4);

    if (sv.kind == SearchKind::TEXT) {
    // Path input row — shows project root when set, placeholder when file-only search
    if (sv.path_input.Render(ui, "Current file (click for project)", true)) {
      sv.query_input.focused = false;
      // If path is empty and we have a project, fill it with the project root
      if (sv.path_input.buf.empty() && window.file_tree.has_value()) {
        sv.path_input.buf = window.file_tree->GetRoot()->path.string();
        sv.path_input.cursor = sv.path_input.buf.size();
      }
    }

    // Clear path button — lets user go back to current-file search
    if (!sv.path_input.buf.empty()) {
      ui.InsertGap(0, 2);
      ui.BeginRow();
        ui.SetDims(ui.DimProp(1), ui.DimAuto());
        ui.SetID("search_clear_path");
        ui.SetPointerCursor();
        ui.SetPadding(8, 2);
        if (ui.IsHovered()) {
          ui.SetColor(0x444444FF);
        }
        if (ui.IsClicked()) {
          sv.path_input.buf.clear();
          sv.path_input.cursor = 0;
          sv.Supersede();
          sv.truncated = false;
          sv.results.clear();
          sv.selected_result = -1;
        }
        ui.MediaText(sfont, "Clear path (search current file)", 0x888888FF);
      ui.End();
    }
    }

    // Replace in files: with a project folder searched, the replace field, and
    // a preview of what it would do that is applied or dropped.
    if (sv.kind == SearchKind::TEXT && !sv.path_input.buf.empty()) {
      auto editor_for = [&window](const std::string &path) -> Editor * {
        std::filesystem::path wanted = std::filesystem::path(path).lexically_normal();
        for (auto &editor : window.app->editor_controller.editors) {
          if (editor->file_target.is_file && std::filesystem::path(editor->file_target.filename).lexically_normal() == wanted) {
            return editor.get();
          }
        }
        return nullptr;
      };
      // The text of the open editors as of now: the preview reads the files on
      // a worker, which must not reach into the editors.
      struct OpenSnapshot {
        struct Doc { std::filesystem::path path; std::string text; U64 revision; };
        std::vector<Doc> docs;
      };
      auto make_open_text = [&window]() -> OpenTextFn {
        RefCnt<OpenSnapshot> snapshot = RefCnt<OpenSnapshot>::Make();
        for (auto &editor : window.app->editor_controller.editors) {
          if (!editor->file_target.is_file) continue;
          snapshot->docs.push_back({std::filesystem::path(editor->file_target.filename).lexically_normal(),
                                    editor->buffer.GetRange(editor->buffer.GetWholeRange()), editor->buffer.revision});
        }
        return [snapshot](const std::string &path, std::string &text, U64 &revision) {
          std::filesystem::path wanted = std::filesystem::path(path).lexically_normal();
          for (const OpenSnapshot::Doc &doc : snapshot->docs) {
            if (doc.path != wanted) continue;
            text = doc.text;
            revision = doc.revision;
            return true;
          }
          return false;
        };
      };
      // A preview is for the query, folder and replacement it was made with.
      if ((sv.previewing || sv.preview_pending) &&
          (sv.query_input.buf != sv.preview_query || sv.path_input.buf != sv.preview_path ||
           sv.replace_input.buf != sv.preview_replacement)) {
        sv.CancelPreview();
      }

      ui.InsertGap(0, 4);
      if (sv.replace_input.Render(ui, "Replace with...", true)) {
        sv.query_input.focused = false;
        sv.path_input.focused = false;
      }
      ui.InsertGap(0, 4);
      ui.BeginRow();
        ui.SetDims(ui.DimProp(1), ui.DimAuto());
        ui.SetPadding(2, 2);
        if (sv.preview_pending) {
          ui.MediaText(sfont, "Planning the replacement...", 0x9ECE6AFF);
        } else if (!sv.previewing) {
          if (PutTextBtn(ui, "Preview Replace", "btn_replace_preview")) {
            sv.PreviewReplace(make_open_text());
          }
        } else {
          size_t files = sv.replace_plan.files.size();
          if (PutTextBtn(ui, "Apply", "btn_replace_apply")) {
            Buffer *buf = window.GetEditor() ? &window.GetEditor()->buffer : nullptr;
            sv.ApplyReplace(editor_for, buf);
          }
          ui.InsertGap(6, 0);
          if (PutTextBtn(ui, "Cancel", "btn_replace_cancel")) {
            sv.CancelPreview();
          }
          ui.InsertGap(8, 0);
          TempStringBuf summary;
          snprintf(summary.data, sizeof(summary.data), "%zu matches in %zu files%s", sv.replace_plan.matches, files,
                   sv.replace_plan.truncated ? " (more not shown)" : "");
          ui.MediaText(sfont, summary.data, 0x9ECE6AFF);
        }
      ui.End();
      if (!sv.replace_status.empty()) {
        ui.BeginRow();
          ui.SetDims(ui.DimProp(1), ui.DimAuto());
          ui.SetPadding(4, 2);
          ui.MediaText(sfont, sv.replace_status, 0x9ECE6AFF);
        ui.End();
      }
    }

    ui.InsertGap(0, 8);

    // Results count
    {
      std::string count_text = sv.ResultsSummary();
      ui.BeginRow();
        ui.SetDims(ui.DimProp(1), ui.DimAuto());
        ui.SetPadding(4, 2);
        ui.MediaText(sfont, count_text, 0x999999FF);
      ui.End();
    }

    ui.InsertGap(0, 4);

    // Results list
    ui.BeginColumn();
      ui.SetDims(ui.DimProp(1), ui.DimProp(1));
      ui.SetID("search_results");
      ui.SetOverflow(UiOverflow::CLIP, UiOverflow::SCROLL);
      ui.SetInteractive(false); // scroll container must not steal hover from child items

      // The preview: every changed line, as it is and as it would be.
      int preview_rows = 0;
      for (const FileReplace &file : sv.replace_plan.files) {
        if (!sv.previewing) break;
        std::string_view shown = file.path;
        if (shown.substr(0, sv.path_input.buf.size()) == sv.path_input.buf) shown.remove_prefix(sv.path_input.buf.size());
        while (!shown.empty() && shown[0] == '/') shown.remove_prefix(1);
        for (const ReplacePreviewLine &line : file.preview) {
          if (preview_rows >= 100) break;
          TempStringBuf before_text, after_text, id;
          snprintf(before_text.data, sizeof(before_text.data), "%.*s:%d: %s", (int)shown.size(), shown.data(), line.line, line.before.c_str());
          snprintf(after_text.data, sizeof(after_text.data), "   -> %s", line.after.c_str());
          snprintf(id.data, sizeof(id.data), "sp_%d", preview_rows++);
          ui.BeginColumn();
            ui.SetDims(ui.DimProp(1), ui.DimAuto());
            ui.SetID(id.data);
            ui.SetPadding(4, 2);
            ui.MediaText(sfont, before_text.data, 0x999999FF);
            ui.MediaText(sfont, after_text.data, 0x9ECE6AFF);
          ui.End();
        }
      }

      int max_display = sv.previewing ? 0 : Math::Min((int)sv.results.size(), 100);
      for (int i = 0; i < max_display; i++) {
        SearchResult &result = sv.results[i];
        
        TempStringBuf result_text;
        if (result.file.empty()) {
          snprintf(result_text.data, sizeof(result_text.data), "%d: %s", result.line, result.text.c_str());
        } else {
          // Show path relative to search root
          std::string_view display_file = result.file;
          if (!sv.path_input.buf.empty() && display_file.substr(0, sv.path_input.buf.size()) == sv.path_input.buf) {
            display_file.remove_prefix(sv.path_input.buf.size());
            if (!display_file.empty() && display_file[0] == '/') {
              display_file.remove_prefix(1);
            }
          }
          snprintf(result_text.data, sizeof(result_text.data), "%.*s:%d: %s",
                   (int)display_file.size(), display_file.data(), result.line, result.text.c_str());
        }

        TempStringBuf item_id;
        snprintf(item_id.data, sizeof(item_id.data), "sr_%d", i);
        if (i == sv.selected_result) {
            if (auto *elem = window.focus.Get(ui.current->hash)) {
                // approximate scroll to make it visible
                float target_y = i * 28.0f;
                float viewport = elem->rect.h > 0 ? elem->rect.h : 800;
                if (-elem->scroll.y > target_y) elem->scroll.y = -target_y;
                else if (-elem->scroll.y + viewport < target_y + 30) elem->scroll.y = -(target_y + 30 - viewport);
            }
        }
        ui.BeginRow();
          ui.SetDims(ui.DimProp(1), ui.DimAuto());
          ui.SetID(item_id.data);
          ui.SetPointerCursor();
          ui.SetPadding(4, 2);
          if (ui.IsHovered() || i == sv.selected_result) {
            ui.SetColor(0x444444FF);
          }
          if (ui.IsClicked()) {
            sv.selected_result = i;
            // Unfocus search inputs so editor gets keyboard events
            sv.query_input.focused = false;
            sv.path_input.focused = false;
            if (!result.file.empty()) {
              TryOpenFile(window, result.file);
            }
            Editor *editor = window.GetEditor();
            if (editor) {
              int line0 = result.line - 1;  // convert to 0-based
              editor->cursor_a = {line0, result.column};
              editor->cursor_b = {line0, result.column + (int)sv.query_input.buf.size()};
              // Scroll so the match is visible and centered
              editor->CenterScrollToCursor();
              editor->Focus();
            }
          }
          ui.MediaText(sfont, result_text.data, 0xCCCCCCFF);
        ui.End();
      }
    ui.End();
    break;
  }
  case SidebarViewKind::SQLITE: {
    if (SelectSqlitePanel(window)) {
      auto it = window.app->ext_host.panels.find(window.plugin_panel);
      if (it != window.app->ext_host.panels.end() && window.app->ext_host.IsPluginEnabled(it->second.plugin) && it->second.has_root) {
        ui.BeginColumn();
          ui.SetDims(ui.DimProp(1), ui.DimProp(1));
          ui.SetID(window.plugin_panel.c_str());
          ui.SetOverflow(UiOverflow::CLIP, UiOverflow::SCROLL);
          ExtHost::CallScope scope(window.app->ext_host, &window);
          DeclarativeUiRenderer::Render(ui, it->second.root, &it->second.ui_state);
        ui.End();
        break;
      }
    }
    window.sidebar_view = SidebarViewKind::FILE_TREE;
    break;
  }
  case SidebarViewKind::AGENT:
    DrawAgentPanel(window, ui);
    break;
  case SidebarViewKind::PULLS:
    window.pr_view.Draw(window, ui);
    break;
  case SidebarViewKind::PLUGIN_PANEL: {
    auto it = window.app->ext_host.panels.find(window.plugin_panel);
    if (it != window.app->ext_host.panels.end() && window.app->ext_host.IsPluginEnabled(it->second.plugin) && it->second.has_root) {
      ui.BeginColumn();
        ui.SetDims(ui.DimProp(1), ui.DimProp(1));
        ui.SetID(window.plugin_panel.c_str());
        ui.SetOverflow(UiOverflow::CLIP, UiOverflow::SCROLL);
        // A button's own closure runs during the draw: as a call on this window.
        ExtHost::CallScope scope(window.app->ext_host, &window);
        DeclarativeUiRenderer::Render(ui, it->second.root, &it->second.ui_state);
      ui.End();
    }
    break;
  }
  case SidebarViewKind::DEBUGGER: {
    ui.BeginColumn();
      ui.SetDims(ui.DimProp(1), ui.DimProp(1));
      ui.SetID("Debugger");
      ui.SetOverflow(UiOverflow::CLIP, UiOverflow::SCROLL);

    // Debug target: path to a compiled binary, used for C/C++/Rust
    // debugging since lldb-dap can't execute the open source file directly.
    ui.BeginRow();
      ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
      ui.SetPadding(6, 2);
      ui.MediaText(sfont, "Target (compiled langs):", 0x999999FF);
    ui.End();
    ui.BeginRow();
      ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
      ui.SetPadding(4, 4);
      if (window.dap_target_input.Render(ui, "Path to compiled binary (C/C++/Rust)...", true)) {
        window.dap_repl_input.focused = false;
      }
    ui.End();

    // Debug Controls Toolbar
    ui.BeginRow();
      ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
      ui.SetPadding(4, 4);
      ui.SetColor(0x282828FF);

      if (window.app->dap.state == DapSessionState::PAUSED) {
        if (PutTextBtn(ui, "Continue", "btn_dap_continue")) {
          window.app->dap.Continue();
        }
      } else if (window.app->dap.state == DapSessionState::RUNNING) {
        if (PutTextBtn(ui, "Pause", "btn_dap_pause")) {
          window.app->dap.Pause();
        }
      } else {
        if (PutTextBtn(ui, "Start", "btn_dap_start")) {
          auto *ed = window.GetEditor();
          if (ed && ed->file_target.is_file) {
            window.app->dap.StartDebuggingForFile(ed->file_target.filename);
          }
        }
      }

      if (window.app->dap.state == DapSessionState::PAUSED) {
        if (PutTextBtn(ui, "Next", "btn_dap_next")) {
          window.app->dap.StepOver();
        }
        if (PutTextBtn(ui, "In", "btn_dap_in")) {
          window.app->dap.StepInto();
        }
        if (PutTextBtn(ui, "Out", "btn_dap_out")) {
          window.app->dap.StepOut();
        }
      }

      if (window.app->dap.state == DapSessionState::RUNNING || window.app->dap.state == DapSessionState::PAUSED) {
        if (PutTextBtn(ui, "Restart", "btn_dap_restart")) {
          window.app->dap.RestartDebugging();
        }
        if (PutTextBtn(ui, "Stop", "btn_dap_stop")) {
          window.app->dap.StopDebugging();
        }
      }
    ui.End();

    // Session State Status Banner
    ui.BeginRow();
      ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
      ui.SetPadding(6, 4);
      std::string st_str = "Status: ";
      U32 st_col = 0x888888FF;
      switch (window.app->dap.state) {
        case DapSessionState::IDLE: st_str += "Idle"; st_col = 0x888888FF; break;
        case DapSessionState::INITIALIZING: st_str += "Starting..."; st_col = 0xE0AF68FF; break;
        case DapSessionState::RUNNING: st_str += "Running"; st_col = 0x73DACAFF; break;
        case DapSessionState::PAUSED:
          st_str += "Paused (" + window.app->dap.stopped_reason + ") Line " + std::to_string(window.app->dap.stopped_line);
          st_col = 0xFF9E64FF;
          break;
        case DapSessionState::STOPPED: st_str += "Stopped"; st_col = 0xF7768EFF; break;
      }
      ui.MediaText(sfont, st_str, st_col);
    ui.End();

    // Call Stack Section
    if (!window.app->dap.stack_frames.empty()) {
      ui.BeginRow();
        ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
        ui.SetPadding(6, 2);
        ui.MediaText(sfont, "CALL STACK", 0xAAAAAAFF);
      ui.End();
      int f_idx = 0;
      for (const auto &frame : window.app->dap.stack_frames) {
        ui.BeginRow();
          ui.SetID(TempStringBuf::Fmt("dap_frame_%d", f_idx++));
          ui.SetInteractive(true);
          ui.SetPointerCursor();
          ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
          ui.SetPadding(8, 2);
          if (ui.IsHovered()) ui.SetColor(0x334466FF);
          if (ui.IsClicked()) {
            window.app->dap.SelectStackFrame(frame.id);
            if (!frame.file.empty()) {
              window.app->editor_controller.OpenPath(*window.app->lsp_service, window.app->hl, frame.file);
              if (auto *ed = window.GetEditor()) {
                ed->cursor_a = {std::max(0, frame.line - 1), std::max(0, frame.column - 1)};
                ed->cursor_b = ed->cursor_a;
                ed->CenterScrollToCursor();
              }
            }
          }
          std::string f_text = frame.name + " (" + FS::GetFileName(frame.file) + ":" + std::to_string(frame.line) + ")";
          U32 f_color = (frame.id == window.app->dap.active_frame_id) ? 0x7AA2F7FF : 0xCCCCCCFF;
          ui.MediaText(sfont, f_text, f_color);
        ui.End();
      }
    }

    // Variables Section
    if (!window.app->dap.variables.empty()) {
      ui.BeginRow();
        ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
        ui.SetPadding(6, 2);
        ui.MediaText(sfont, "VARIABLES", 0xAAAAAAFF);
      ui.End();
      int toggle_var = -1;
      for (UZ vi = 0; vi < window.app->dap.variables.size(); vi++) {
        const DapVariable &var = window.app->dap.variables[vi];
        bool has_children = var.variables_reference > 0;
        ui.BeginRow();
          ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
          ui.SetPadding(8 + 12 * var.depth, 2);
          if (has_children) {
            ui.SetID(TempStringBuf::Fmt("dap_var_%d", (int)vi));
            ui.SetInteractive(true);
            ui.SetPointerCursor();
            if (ui.IsHovered()) ui.SetColor(0x334466FF);
            if (ui.IsClicked()) toggle_var = (int)vi;  // applied after the loop: it changes the list
          }
          std::string v_text = std::string(has_children ? (var.expanded ? "v " : "> ") : "  ") + var.name + " = " + var.value;
          if (!var.type.empty()) v_text += " (" + var.type + ")";
          ui.MediaText(sfont, v_text, 0x9ECE6AFF);
        ui.End();
      }
      if (toggle_var >= 0) window.app->dap.ToggleVariable((UZ)toggle_var);
    }

    // Breakpoints Section
    ui.BeginRow();
      ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
      ui.SetPadding(6, 2);
      ui.MediaText(sfont, "BREAKPOINTS", 0xAAAAAAFF);
    ui.End();
    int bp_idx = 0;
    for (const auto &[file, bps] : window.app->dap.breakpoints) {
      for (const auto &bp : bps) {
        ui.BeginRow();
          ui.SetID(TempStringBuf::Fmt("dap_bp_%d", bp_idx++));
          ui.SetInteractive(true);
          ui.SetPointerCursor();
          ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
          ui.SetPadding(8, 2);
          if (ui.IsHovered()) ui.SetColor(0x334466FF);
          if (ui.IsClicked()) {
            window.app->editor_controller.OpenPath(*window.app->lsp_service, window.app->hl, file);
            if (auto *ed = window.GetEditor()) {
              ed->cursor_a = {std::max(0, bp.line - 1), 0};
              ed->cursor_b = ed->cursor_a;
              ed->CenterScrollToCursor();
            }
          }
          std::string bp_text = "● " + FS::GetFileName(file) + ":" + std::to_string(bp.line);
          ui.MediaText(sfont, bp_text, 0xF7768EFF);
        ui.End();
      }
    }

    // Debug Console / REPL Section
    ui.BeginRow();
      ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
      ui.SetPadding(6, 4);
      ui.MediaText(sfont, "DEBUG CONSOLE / REPL", 0xAAAAAAFF);
      ui.InsertGap(10, 0);
      if (PutTextBtn(ui, "Clear", "btn_dap_clear_console")) {
        window.app->dap.console_output.clear();
      }
    ui.End();

    // Output Log Area
    int out_start = std::max(0, (int)window.app->dap.console_output.size() - 25);
    for (size_t i = out_start; i < window.app->dap.console_output.size(); i++) {
      const auto &line = window.app->dap.console_output[i];
      ui.BeginRow();
        ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
        ui.SetPadding(6, 1);
        U32 line_col = 0xCCCCCCFF;
        if (line.rfind(">", 0) == 0) line_col = 0x7AA2F7FF;
        else if (line.rfind("=", 0) == 0) line_col = 0x9ECE6AFF;
        else if (line.rfind("[stderr]", 0) == 0 || line.find("Error") != std::string::npos) line_col = 0xF7768EFF;
        else if (line.rfind("[DAP]", 0) == 0) line_col = 0xE0AF68FF;
        ui.MediaText("font.code", line, line_col);
      ui.End();
    }

    // REPL Expression Input
    ui.BeginRow();
      ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
      ui.SetPadding(4, 4);
      ui.SetColor(0x1F232BFF);
      ui.MediaText("font.code", "> ", 0x7AA2F7FF);
      window.dap_repl_input.Render(ui, "Evaluate expression (e.g. x + 1)...", true);
      if (PutTextBtn(ui, "Eval", "btn_dap_eval_btn")) {
        if (!window.dap_repl_input.buf.empty()) {
          std::string expr = window.dap_repl_input.buf;
          window.dap_repl_input.buf.clear();
          window.dap_repl_input.cursor = 0;
          window.app->dap.console_output.push_back("> " + expr);
          if (window.app->dap.state == DapSessionState::PAUSED) {
            window.app->dap.EvaluateExpression(expr, [&window](const std::string &res) {
              window.app->dap.console_output.push_back("= " + res);
            });
          } else {
            window.app->dap.console_output.push_back("[DAP] Cannot evaluate: debugger is not paused.");
          }
        }
      }
    ui.End();
    ui.End();
    break;
  }
  case SidebarViewKind::ROADMAP:
    PutRoadmapSidebar(window, ui);
    break;
  case SidebarViewKind::SETTINGS: {
    // Settings can be open in a tab at the same time.
    UiIdScope scope(ui, "sidebar");
    window.settings_view.Draw(window, ui);
    break;
  }
  case SidebarViewKind::OUTLINE: {
    PutOutlineView(window, ui);
    break;
  }
  case SidebarViewKind::REFERENCES: {
    PutReferencesView(window, ui);
    break;
  }
  }
}

// Stub implementations for RedactorWindow overloads
// These are temporary stubs during the Redactor -> RedactorWindow transition
// TODO: Implement these properly by adapting from Redactor versions


void PutOutlineView(RedactorWindow &window, UiBuilder &ui)
{
  F32 zoom = window.GetSidebarZoom(SidebarViewKind::OUTLINE);
  const char *sfont = window.res.pack.GetFont("font.sidebar") ? "font.sidebar" : "font.ui";
  const char *sfont_small = window.res.pack.GetFont("font.sidebar.small") ? "font.sidebar.small" : "font.ui.small";

  ui.SetPadding(8, 8);
  ui.BeginColumn();
    ui.SetDims(ui.DimProp(1), ui.DimProp(1));
    ui.SetID("outline_sidebar_scroll");
    ui.SetOverflow(UiOverflow::CLIP, UiOverflow::SCROLL);
    ui.SetInteractive(false);

    window.outline.filter.Render(ui, "Filter symbols...", true);
    ui.InsertGap(0, 6.0f * zoom);

    auto *ed = window.GetEditor();
    std::string cur_path = (ed && ed->file_target.is_file) ? ed->file_target.filename : "";

    if (cur_path.empty()) {
      ui.MediaText(sfont, "No active file", 0x888888FF);
      ui.End();
      return;
    }

    if (!window.outline.has_server) {
      ui.MediaText(sfont, "No language server for this file", 0x888888FF);
      ui.End();
      return;
    }

    if (window.outline.loading && window.outline.symbols.empty()) {
      ui.MediaText(sfont, "Loading symbols...", 0x888888FF);
      ui.End();
      return;
    }

    if (window.outline.symbols.empty()) {
      ui.MediaText(sfont, "No symbols found in file", 0x888888FF);
      ui.End();
      return;
    }

    std::string filter_str = window.outline.filter.buf;
    for (char &c : filter_str) c = (char)std::tolower((unsigned char)c);

    auto get_symbol_color = [](int kind) -> Rgba {
      switch (kind) {
        case 5:  // Class
        case 11: // Interface
        case 23: // Struct
        case 26: // TypeParameter
          return 0xE5C07BFF; // Yellow / Gold
        case 6:  // Method
        case 9:  // Constructor
        case 12: // Function
          return 0x61AFEFFF; // Blue
        case 7:  // Property
        case 8:  // Field
        case 13: // Variable
        case 14: // Constant
          return 0x98C379FF; // Green
        case 10: // Enum
        case 22: // EnumMember
          return 0xC678DDFF; // Purple
        case 2:  // Module
        case 3:  // Namespace
        case 4:  // Package
          return 0x56B6C2FF; // Cyan
        default:
          return 0xCCCCCCFF;
      }
    };

    const auto &symbols = window.outline.symbols;
    size_t count = symbols.size();
    size_t rendered_count = 0;

    for (size_t i = 0; i < count; i++) {
      const auto &sym = symbols[i];

      bool has_children = (i + 1 < count && symbols[i + 1].depth > sym.depth);
      std::string key = sym.container + "::" + sym.name + ":" + std::to_string(sym.line);
      bool is_collapsed = window.outline.collapsed.count(key) > 0;

      if (!filter_str.empty()) {
        if (!FuzzyMatch(filter_str, sym.name)) {
          continue;
        }
      }

      rendered_count++;

      ui.BeginRow();
        ui.SetID(TempStringBuf::Fmt("outl_row_%zu", i).data);
        ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
        ui.SetPadding(4.0f * zoom, 3.0f * zoom);
        ui.SetPointerCursor();
        if (ui.IsHovered()) {
          ui.SetColor(0x444444FF);
        }

        F32 indent = (filter_str.empty() ? (sym.depth * 14.0f) : 0.0f) * zoom;
        if (indent > 0) {
          ui.InsertGap(indent, 0);
        }

        bool toggle_clicked = false;
        if (has_children && filter_str.empty()) {
          const char *chevron = is_collapsed ? "img.icons.expand" : "img.icons.collapse";
          ui.BeginRow();
            ui.SetID(TempStringBuf::Fmt("outl_ch_%zu", i).data);
            ui.SetPointerCursor();
            ui.SetPadding(2, 2);
            ui.MediaImage(chevron, 10.0f * zoom, 0xAAAAAAFF);
            if (ui.IsClicked()) {
              toggle_clicked = true;
              if (is_collapsed) window.outline.collapsed.erase(key);
              else window.outline.collapsed.insert(key);
            }
          ui.End();
          ui.InsertGap(4.0f * zoom, 0);
        } else if (filter_str.empty()) {
          ui.InsertGap(14.0f * zoom, 0);
        }

        ui.MediaImage("img.icons.autocomplete", 12.0f * zoom, get_symbol_color(sym.kind));
        ui.InsertGap(6.0f * zoom, 0);

        ui.MediaText(sfont, sym.name, 0xFFFFFFFF);

        if (!sym.detail.empty()) {
          ui.InsertGap(6.0f * zoom, 0);
          ui.MediaText(sfont_small, sym.detail, 0x888888FF);
        }

        ui.Spring(1.0f);

        ui.MediaText(sfont_small, ":" + std::to_string(sym.line + 1), 0x777777FF);

        if (ui.IsClicked() && !toggle_clicked) {
          window.outline.pending_jump = sym;
        }
      ui.End();

      if (is_collapsed && filter_str.empty()) {
        while (i + 1 < count && symbols[i + 1].depth > sym.depth) {
          i++;
        }
      }
    }

    if (rendered_count == 0 && !filter_str.empty()) {
      ui.MediaText(sfont, "No matching symbols", 0x888888FF);
    }

  ui.End();
}

void PutReferencesView(RedactorWindow &window, UiBuilder &ui)
{
  F32 zoom = window.GetSidebarZoom(SidebarViewKind::REFERENCES);
  const char *sfont = window.res.pack.GetFont("font.sidebar") ? "font.sidebar" : "font.ui";
  const char *sfont_small = window.res.pack.GetFont("font.sidebar.small") ? "font.sidebar.small" : "font.ui.small";
  auto &rv = window.references_view;

  auto base_name = [](const std::string &p) -> std::string {
    std::string::size_type pos = p.find_last_of("/\\");
    return pos == std::string::npos ? p : p.substr(pos + 1);
  };
  std::string root = GetProjectRoot(window);
  auto rel_dir = [&](const std::string &p) -> std::string {
    std::string::size_type pos = p.find_last_of("/\\");
    std::string dir = (pos == std::string::npos) ? "" : p.substr(0, pos);
    if (!root.empty() && dir.rfind(root, 0) == 0) {
      dir = dir.substr(root.size());
      while (!dir.empty() && (dir.front() == '/' || dir.front() == '\\')) dir.erase(dir.begin());
    }
    return dir;
  };

  ui.SetPadding(8, 8);
  ui.BeginColumn();
    ui.SetDims(ui.DimProp(1), ui.DimProp(1));
    ui.SetID("references_sidebar_scroll");
    ui.SetOverflow(UiOverflow::CLIP, UiOverflow::SCROLL);
    ui.SetInteractive(false);

    if (rv.hits.empty()) {
      ui.MediaText(sfont, "No references", 0x888888FF);
      ui.End();
      return;
    }

    // Summary: "N references to `symbol`" (files counted distinctly).
    size_t file_count = 0;
    for (size_t i = 0; i < rv.hits.size(); i++) {
      if (i == 0 || rv.hits[i].path != rv.hits[i - 1].path) file_count++;
    }
    std::string summary = std::to_string(rv.hits.size()) + (rv.hits.size() == 1 ? " reference" : " references");
    if (!rv.symbol.empty()) summary += " to " + rv.symbol;
    summary += " · " + std::to_string(file_count) + (file_count == 1 ? " file" : " files");
    ui.MediaText(sfont_small, summary, 0x9CDCFEFF);
    ui.InsertGap(0, 6.0f * zoom);

    const F32 approx_row_h = 24.0f * zoom;  // for keyboard scroll-to-selected
    int visual_row = 0;
    for (size_t i = 0; i < rv.hits.size();) {
      const std::string &path = rv.hits[i].path;
      // Count the run of hits in this file.
      size_t j = i;
      while (j < rv.hits.size() && rv.hits[j].path == path) j++;
      bool collapsed = rv.collapsed.count(path) > 0;

      // File header row: chevron + basename + dim relative dir + count.
      ui.BeginRow();
        ui.SetID(TempStringBuf::Fmt("ref_file_%zu", i).data);
        ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
        ui.SetPadding(4.0f * zoom, 3.0f * zoom);
        ui.SetPointerCursor();
        if (ui.IsHovered()) ui.SetColor(0x444444FF);
        ui.MediaImage(collapsed ? "img.icons.expand" : "img.icons.collapse", 10.0f * zoom, 0xAAAAAAFF);
        ui.InsertGap(4.0f * zoom, 0);
        ui.MediaText(sfont, base_name(path), 0xFFFFFFFF);
        std::string dir = rel_dir(path);
        if (!dir.empty()) {
          ui.InsertGap(6.0f * zoom, 0);
          ui.MediaText(sfont_small, dir, 0x777777FF);
        }
        ui.Spring(1.0f);
        ui.MediaText(sfont_small, std::to_string(j - i), 0x777777FF);
        if (ui.IsClicked()) {
          if (collapsed) rv.collapsed.erase(path);
          else rv.collapsed.insert(path);
        }
      ui.End();
      visual_row++;

      if (!collapsed) {
        for (size_t k = i; k < j; k++) {
          const auto &hit = rv.hits[k];
          bool is_sel = ((int)k == rv.selected);

          // Keep a keyboard-selected row in view.
          if (is_sel) {
            if (auto *elem = window.focus.Get(ui.current->hash)) {
              F32 target_y = visual_row * approx_row_h;
              F32 viewport = elem->rect.h > 0 ? elem->rect.h : 600.0f;
              if (-elem->scroll.y > target_y) elem->scroll.y = -target_y;
              else if (-elem->scroll.y + viewport < target_y + approx_row_h)
                elem->scroll.y = -(target_y + approx_row_h - viewport);
            }
          }

          ui.BeginRow();
            ui.SetID(TempStringBuf::Fmt("ref_hit_%zu", k).data);
            ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
            ui.SetPadding(4.0f * zoom, 2.0f * zoom);
            ui.SetPointerCursor();
            if (is_sel || ui.IsHovered())
              ui.SetColor(is_sel ? (rv.focused ? 0x3A6EA5FF : 0x3A4A5AFF) : 0x3A3A3AFF);
            ui.InsertGap(18.0f * zoom, 0);
            ui.MediaText(sfont_small, std::to_string(hit.line), 0x707070FF);
            ui.InsertGap(8.0f * zoom, 0);

            // The matched line, left-trimmed, with the match itself highlighted.
            std::string snippet = hit.text;
            std::string::size_type lead = snippet.find_first_not_of(" \t");
            if (lead == std::string::npos) lead = snippet.size();
            int col = hit.column - (int)lead;
            snippet.erase(0, lead);
            if (hit.length > 0 && col >= 0 && col <= (int)snippet.size()) {
              size_t mlen = std::min((size_t)hit.length, snippet.size() - (size_t)col);
              std::string before = snippet.substr(0, (size_t)col);
              std::string match = snippet.substr((size_t)col, mlen);
              std::string after = snippet.substr((size_t)col + mlen);
              if (!before.empty()) ui.MediaText(sfont_small, before, 0xB0B0B0FF);
              ui.MediaText(sfont_small, match, 0xE0AF68FF);
              if (!after.empty()) ui.MediaText(sfont_small, after, 0xB0B0B0FF);
            } else {
              ui.MediaText(sfont_small, snippet, 0xB0B0B0FF);
            }
            if (ui.IsClicked()) {
              rv.selected = (int)k;
              rv.pending_jump = hit;
            }
          ui.End();
          visual_row++;
        }
      }

      i = j;
    }

  ui.End();
}

