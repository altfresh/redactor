#pragma once
#include "Button.hpp"
#include "Redactor_Views.hpp"

#include "FileIcons.hpp"
#include "ContextMenu.hpp"
#include "DropdownMenu.hpp"
#include "ActionMenu.hpp"
#include "Popup.hpp"
#include "Terminal/TerminalUI.hpp"
#include "FileTree.hpp"
#include "DockTree.hpp"
#include <cmath>
#include <filesystem>
#include <string>
#include "Basics/Clipboard.hpp"
#include "Basics/StringSearch.hpp"
#include "Ext/Extension.hpp"
#include <optional>

void PutCompletions(RedactorWindow &window, UiBuilder &ui)
{
    window.hover_popup_rect = {}; // set again below if the hover popup is drawn
    if (auto *ed = window.GetEditor()) {
      auto completions = ed->GetCompletions();
      if (completions.size() > 0) {
        Rect cursor_rect = ed->GetCursorRect(window.res.pack);
        int selected = ed->completion_selected;
        ui.BeginScreen();
          ui.SetDims(ui.DimProp(1), ui.DimProp(1));
          ui.SetPadding(cursor_rect.x / window.scale, (cursor_rect.y + cursor_rect.h) / window.scale);
          ui.BeginColumn();
            ui.SetOverflow(UiOverflow::CLIP, UiOverflow::CLIP);
            ui.SetBorder(0x444444FF);
            ui.SetColor(0x222222FF);
            int i = 0;
            for (auto &completion : completions) {
              ui.BeginRow();
                ui.SetID(TempStringBuf::Fmt("completion_%d", i));
                ui.SetInteractive(true);
                ui.SetPointerCursor();
                ui.SetPadding(4, 2);
                if (i == selected || ui.IsHovered()) {
                  ui.SetColor(0x444488FF);
                }
                if (ui.IsClicked()) {
                  ed->AcceptCompletion(i);
                }
                ui.BeginRow();
                  ui.MediaText("font.code", completion, 0xFFFFFFFF);
                ui.End();
              ui.End();
              i++;
            }
          ui.End();
        ui.End();
      }

      // Hover popup, as markdown: a debugger value, the diagnostics on the
      // cursor's line, and the server's documentation. Only built while the
      // popup is shown (it is drawn below under the same condition): this runs
      // every frame, and the text would otherwise be rebuilt each time.
      bool hover_shown = ed->show_hover || (window.app->dap.state == DapSessionState::PAUSED && ed->is_hovered);
      std::string hover_md;

      // 1. DAP Debugger variable inspection
      if (hover_shown && window.app->dap.state == DapSessionState::PAUSED) {
        std::string var_name = ed->GetWordAtCursor();
        if (!var_name.empty()) {
          for (const auto &var : window.app->dap.variables) {
            if (var.name == var_name) {
              hover_md = "**Debug** " + MdEscape(var.name + (!var.type.empty() ? (": " + var.type) : "") + " = " + var.value);
              break;
            }
          }
        }
      }

      // 2. Diagnostics (LSP and plugin)
      if (auto *diags = hover_shown ? ed->GetDiagnostics() : nullptr) {
        for (const auto &diag : *diags) {
          if ((UZ)ed->cursor_a.line >= diag.line_start && (UZ)ed->cursor_a.line <= diag.line_end) {
            const char *prefix = diag.severity == 1 ? "**Error** " : diag.severity == 2 ? "**Warning** " : diag.severity == 4 ? "**Hint** " : "**Info** ";
            if (!hover_md.empty()) hover_md += "\n\n";
            std::string msg = diag.msg;
            if (!diag.source.empty()) {
              msg = "[" + diag.source + "] " + msg;
            }
            hover_md += prefix + MdEscape(msg);
          }
        }
      }

      // 3. LSP Hover Documentation
      if (ed->show_hover && ed->lsp_hover) {
        if (!hover_md.empty()) hover_md += "\n\n---\n\n";
        hover_md += ed->lsp_hover->text;
      }
      if (!hover_md.empty() && hover_shown) {
        constexpr F32 PAD_X = 10, PAD_Y = 8, MAX_W = 640;
        constexpr U64 KEY = 1;
        Rect cursor_rect = ed->GetCursorRect(window.res.pack);
        auto [out_w, out_h] = window.GetOutputSize();
        F32 screen_w = (F32)out_w / window.scale, screen_h = (F32)out_h / window.scale;
        MarkdownView &md = window.hover_markdown;

        // As wide as its text, up to MAX_W; up to half the window tall, and
        // longer docs scroll.
        F32 width = md.ContentWidth(window, ui, KEY, hover_md, Math::Max(100.0f, Math::Min(MAX_W, screen_w - 20 - 2 * PAD_X)));
        F32 content_h = md.ContentHeight(ui, KEY);
        F32 max_h = Math::Max(120.0f, screen_h * 0.5f);
        bool scrolls = content_h > max_h;
        F32 box_h = Math::Min(content_h, max_h) + 2 * PAD_Y;

        // Below the cursor, or above it when there isn't room below.
        F32 x = Math::Max(10.0f, Math::Min(cursor_rect.x / window.scale, screen_w - width - 2 * PAD_X - 10));
        F32 y = (cursor_rect.y + cursor_rect.h + 4) / window.scale;
        F32 above = (cursor_rect.y - 4) / window.scale - box_h;
        if (y + box_h > screen_h - 10 && above >= 10) y = above;

        F32 box_w = width + 2 * PAD_X;
        window.hover_popup_rect = {x * window.scale, y * window.scale, box_w * window.scale,
                                   (scrolls ? box_h : content_h + 2 * PAD_Y) * window.scale};

        MarkdownView::Options options;
        options.on_link = [](const std::string &link) {
          if (link.rfind("http://", 0) == 0 || link.rfind("https://", 0) == 0) SDL_OpenURL(link.c_str());
        };
        ui.BeginScreen();
          ui.SetDims(ui.DimProp(1), ui.DimProp(1));
          ui.SetPadding(x, y);
          ui.BeginColumn();
            ui.SetID("hover_popup");
            ui.SetDims(ui.DimPx(box_w), scrolls ? ui.DimPx(box_h) : ui.DimAuto());
            if (scrolls) ui.SetOverflow(UiOverflow::CLIP, UiOverflow::SCROLL);
            ui.SetBorder(0x556688FF);
            ui.SetColor(0x1E222AFF);
            ui.SetPadding(PAD_X, PAD_Y);
            md.Put(window, ui, KEY, hover_md, width, options);
          ui.End();
        ui.End();
      }

      // Signature Help Tooltip (textDocument/signatureHelp)
      if (ed->show_signature_help && ed->lsp_signature_help) {
        const auto &sig_help = *ed->lsp_signature_help;
        if (!sig_help.signatures.empty()) {
          int sig_idx = sig_help.active_signature;
          if (sig_idx < 0 || sig_idx >= (int)sig_help.signatures.size()) sig_idx = 0;
          const auto &active_sig = sig_help.signatures[sig_idx];

          int param_idx = active_sig.active_parameter >= 0 ? active_sig.active_parameter : sig_help.active_parameter;
          std::string active_param_doc;
          if (param_idx >= 0 && param_idx < (int)active_sig.parameters.size()) {
            active_param_doc = active_sig.parameters[param_idx].documentation;
          }

          Rect cursor_rect = ed->GetCursorRect(window.res.pack);
          auto [out_w, out_h] = window.GetOutputSize();
          float pad_x = cursor_rect.x / window.scale;
          float pad_y = (cursor_rect.y - 45.0f) / window.scale; // Render above cursor line
          if (pad_y < 10.0f) {
            pad_y = (cursor_rect.y + cursor_rect.h + 4) / window.scale; // fallback below
          }
          float max_x = ((float)out_w / window.scale) - 360.0f;
          if (pad_x > max_x && max_x > 10.0f) {
            pad_x = max_x;
          }
          if (pad_x < 10.0f) {
            pad_x = 10.0f;
          }

          ui.BeginScreen();
            ui.SetDims(ui.DimProp(1), ui.DimProp(1));
            ui.SetPadding(pad_x, pad_y);
            ui.BeginColumn();
              ui.SetBorder(0x007ACCFF);
              ui.SetColor(0x1E222AFA);
              ui.SetPadding(8, 6);

              // Signature label with overload count
              ui.BeginRow();
                if (sig_help.signatures.size() > 1) {
                  char count_buf[32];
                  snprintf(count_buf, sizeof(count_buf), "(%d/%zu) ", sig_idx + 1, sig_help.signatures.size());
                  ui.MediaText("font.code", count_buf, 0x888888FF);
                }
                ui.MediaText("font.code", active_sig.label, 0xFFFFFFFF);
              ui.End();

              // Active parameter / signature doc
              if (!active_param_doc.empty()) {
                ui.BeginRow();
                  ui.MediaText("font.code", active_param_doc, 0x5C9CD6FF);
                ui.End();
              } else if (!active_sig.documentation.empty()) {
                ui.BeginRow();
                  ui.MediaText("font.code", active_sig.documentation, 0xAAAAAAFF);
                ui.End();
              }
            ui.End();
          ui.End();
        }
      }
    }

}

static void PutTabContextMenu(RedactorWindow &window, ContextMenu &menu)
{
  DockNode *leaf = window.dock.FindNode(window.context_menu.leaf_id);
  int pos = window.context_menu.tab_pos;
  if (!leaf || pos < 0 || pos >= (int)leaf->tabs.size()) return;
  int count = (int)leaf->tabs.size();
  Editor *editor = window.app->editor_controller.GetEditorAt(leaf->tabs[pos]);

  // ReorderTab takes the insertion point before the tab is taken out.
  if (menu.AddButton("Move Left", pos > 0)) {
    ReorderTab(window, leaf->id, pos, leaf->id, pos - 1);
  }
  if (menu.AddButton("Move Right", pos + 1 < count)) {
    ReorderTab(window, leaf->id, pos, leaf->id, pos + 2);
  }
#ifndef REDACTOR_WEB
  // The window commands act on the active tab, so make it this one first.
  auto run_on_tab = [&](const char *command_id) {
    window.dock.active_leaf_id = leaf->id;
    window.dock.SelectTab(leaf->id, pos);
    CommandContext ctx(window);
    window.app->commands.Execute(command_id, ctx);
  };
  if (menu.AddButton("Move to New Window")) {
    run_on_tab("workbench.action.moveTabToNewWindow");
  }
  if (window.app->windows.size() > 1 && menu.AddButton("Move to Next Window")) {
    run_on_tab("workbench.action.moveTabToNextWindow");
  }
#endif
  if (editor && editor->file_target.is_file && !editor->review && menu.AddButton("Rename...")) {
    window.file_ops.rename_open = true;
    window.file_ops.rename_target = editor->file_target.filename;
    window.file_ops.rename_input.buf = FS::GetFileName(editor->file_target.filename);
    window.file_ops.rename_input.cursor = window.file_ops.rename_input.buf.size();
    window.file_ops.rename_input.focused = true;
  }
  // Only for files that exist on disk, not untitled or not-yet-saved buffers.
  std::error_code ec;
  if (editor && editor->file_target.is_file && !editor->is_diff && !editor->review &&
      std::filesystem::is_regular_file(editor->file_target.filename, ec)) {
    namespace fs = std::filesystem;
    fs::path abs = fs::absolute(editor->file_target.filename, ec).lexically_normal();
    fs::path root = fs::absolute(GetProjectRoot(window), ec).lexically_normal();
    fs::path rel = abs.lexically_relative(root);
    // Outside the project there is no meaningful relative path.
    bool in_project = !rel.empty() && *rel.begin() != "..";
    if (menu.AddButton("Copy Path")) {
      SDL_SetClipboardText(abs.string().c_str());
    }
    if (menu.AddButton("Copy Relative Path", in_project)) {
      SDL_SetClipboardText(rel.string().c_str());
    }
  }
  if (menu.AddButton("Close")) {
    CloseTab(window, leaf->id, (size_t)pos);
  }
}

static void PutTableContextMenu(RedactorWindow &window, ContextMenu &menu, Editor &editor)
{
  TableView &tv = *editor.Table();
  TableView::Sel sel = tv.Selection();
  if (menu.AddButton("Copy")) SDL_SetClipboardText(tv.CopyText(editor).c_str());
  bool editable = !editor.read_only;
  if (editable) {
    if (menu.AddButton("Paste", Clipboard::HasText())) {
      std::string clip = Clipboard::GetText();
      if (!clip.empty()) {
        tv.Paste(editor, clip);
      }
    }
    if (menu.AddButton("Clear")) tv.ClearSelection(editor);
    // Sorted or filtered, the rows on screen have no place in the file between them.
    if (menu.AddButton("Insert Row Above", !tv.Reordered())) tv.InsertRows(editor, false);
    if (menu.AddButton("Insert Row Below", !tv.Reordered())) tv.InsertRows(editor, true);
    if (menu.AddButton("Delete Rows")) tv.DeleteRows(editor);
    if (menu.AddButton("Insert Column Left")) tv.InsertColumns(editor, false);
    if (menu.AddButton("Insert Column Right")) tv.InsertColumns(editor, true);
    if (menu.AddButton("Delete Columns")) tv.DeleteColumns(editor);
  }
  bool columns = tv.sel_mode == TableView::SelMode::COLUMNS;
  if (menu.AddButton(columns ? "Hide Columns" : "Hide Column")) {
    if (columns) tv.HideColumns(sel.col0, sel.col1);
    else tv.HideColumns(tv.active_col, tv.active_col);
  }
  if (menu.AddButton("Show All Columns", !tv.hidden.empty())) tv.ShowAllColumns();
  if (menu.AddButton("Fit Column Width")) tv.FitColumn(editor, window.res.pack, tv.active_col);
  if (menu.AddButton("Sort Ascending")) tv.SortBy(editor, tv.active_col, false);
  if (menu.AddButton("Sort Descending")) tv.SortBy(editor, tv.active_col, true);
  if (menu.AddButton("Clear Sort", tv.sort_col >= 0)) tv.SortBy(editor, -1, false);
  if (menu.AddButton(tv.filter_row ? "Hide Filters" : "Filter Rows")) {
    if (tv.filter_row) tv.ShowFilterRow(editor, false);
    else tv.BeginFilterEdit(tv.active_col);
  }
  if (menu.AddButton(tv.header ? "Don't Use First Row as Header" : "Use First Row as Header")) tv.SetHeader(!tv.header);
}

static void PutEditorContextMenu(RedactorWindow &window, ContextMenu &menu)
{
  DockNode *leaf = window.dock.FindNode(window.context_menu.leaf_id);
  Editor *editor = leaf ? window.app->editor_controller.GetEditorAt(leaf->editor_index) : nullptr;
  if (!editor) return;
  if (editor->IsTableShown()) {
    PutTableContextMenu(window, menu, *editor);
    return;
  }

  bool editable = !editor->read_only;
  if (menu.AddButton("Cut", editable)) editor->Cut();
  if (menu.AddButton("Copy")) editor->Copy();
  if (menu.AddButton("Paste", editable && SDL_HasClipboardText())) editor->Paste();
  if (menu.AddButton("Select All")) editor->SelectAll();
  if (menu.AddButton("Select Line")) editor->SelectLine();

  if (editor->file_target.is_file && !editor->file_target.filename.empty()) {
    const std::string &file = editor->file_target.filename;
    int line = editor->cursor_a.line + 1;  // breakpoints are 1-based
    auto lines = window.app->dap.GetBreakpointLines(file);
    bool has_breakpoint = std::find(lines.begin(), lines.end(), line) != lines.end();
    if (menu.AddButton(has_breakpoint ? "Remove Breakpoint" : "Add Breakpoint")) {
      window.app->dap.ToggleBreakpoint(file, line);
    }
  }
}

void PutMenuBarDropdown(RedactorWindow &window, UiBuilder &ui)
{
  if (!window.menu_bar.IsOpen()) return;

  auto &sec = window.menu_bar.sections[window.menu_bar.active_menu];
  F32 pos_x = sec.button_x > 0.0f ? sec.button_x : (44.0f + (F32)window.menu_bar.active_menu * 56.0f);
  F32 pos_y = sec.button_y > 0.0f ? sec.button_y : 34.0f;

  ui.BeginScreen();
    ui.SetDims(ui.DimProp(1.0f), ui.DimProp(1.0f));
    ui.SetPadding(pos_x, pos_y);
    {
      DropdownMenu dropdown(ui, &window.app->hl, 280.0f);
      window.menu_bar.dropdown_panel_hash = dropdown.panel_hash;

      for (int i = 0; i < (int)sec.items.size(); i++) {
        const auto &item = sec.items[i];
        if (dropdown.AddItem(item, i, window.menu_bar.selected_item)) {
          std::string cmd_id = item.command_id;
          window.menu_bar.Close();
          CommandContext ctx(window);
          window.app->commands.Execute(cmd_id, ctx);
          break;
        }
      }
    }
  ui.End();

  if (window.menu_bar.closing) {
    window.menu_bar.Close();
  }
}

void PutContextMenu(RedactorWindow &window, UiBuilder &ui)
{
    if (!window.context_menu.open) return;
    // Nothing that has a menu was right-clicked (minimap, title bar, ...).
    if (window.context_menu.zone == RedactorWindow::ContextZone::NONE) {
      window.context_menu.open = false;
      return;
    }

    ui.BeginScreen();
      ui.SetDims(ui.DimProp(1), ui.DimProp(1));
      ui.SetPadding(window.context_menu.pos.x/window.scale, window.context_menu.pos.y/window.scale);
      {
        ContextMenu context_menu(ui);
        window.context_menu.hash = context_menu.hash;
        switch (window.context_menu.zone) {
        case RedactorWindow::ContextZone::FILE_TREE: {
          bool is_root = (window.context_menu.target_path == GetProjectRoot(window));
          bool is_dir = FS::IsDir(window.context_menu.target_path);

          if (is_dir) {
            if (context_menu.AddButton("New File")) {
              window.file_ops.create_open = true;
              window.file_ops.create_is_folder = false;
              window.file_ops.create_target_dir = FileTree::TargetDir(window.context_menu.target_path);
              window.file_ops.create_input.buf.clear(); window.file_ops.create_input.cursor = 0;
              window.file_ops.create_input.focused = true;
            }
            if (context_menu.AddButton("New Folder")) {
              window.file_ops.create_open = true;
              window.file_ops.create_is_folder = true;
              window.file_ops.create_target_dir = FileTree::TargetDir(window.context_menu.target_path);
              window.file_ops.create_input.buf.clear(); window.file_ops.create_input.cursor = 0;
              window.file_ops.create_input.focused = true;
            }
          }
          if (!is_root) {
            if (context_menu.AddButton("Copy")) {
              window.file_ops.clipboard_path = window.context_menu.target_path;
            }
          }
          if (!window.file_ops.clipboard_path.empty()) {
            if (context_menu.AddButton("Paste")) {
              std::string target_dir = FileTree::TargetDir(window.context_menu.target_path);
              FileTree::OpResult copied = FileTree::Copy(window.file_ops.clipboard_path, target_dir);
              if (!copied.error.empty()) {
                window.error_view.Error("Paste failed", copied.error);
              }
              window.app->FilesChanged();
            }
          }
          if (!is_root) {
            if (context_menu.AddButton("Rename")) {
              window.file_ops.rename_open = true;
              window.file_ops.rename_target = window.context_menu.target_path;
              window.file_ops.rename_input.buf = FS::GetFileName(window.file_ops.rename_target); window.file_ops.rename_input.cursor = window.file_ops.rename_input.buf.size();
              window.file_ops.rename_input.focused = true;
            }
            if (context_menu.AddButton("Remove")) {
              window.file_ops.remove_open = true;
              window.file_ops.remove_target = window.context_menu.target_path;
              window.popup_nav.selected = 1;  // default to "No" so accidental Enter doesn't delete
            }
          }
          break;
        }
        case RedactorWindow::ContextZone::TAB:
          PutTabContextMenu(window, context_menu);
          break;
        case RedactorWindow::ContextZone::EDITOR:
          PutEditorContextMenu(window, context_menu);
          break;
        case RedactorWindow::ContextZone::ACTIVITY_BAR: {
          const std::string &id = window.context_menu.target_path;
          if (context_menu.AddButton("Hide from Activity Bar")) {
            // Hiding the open view shows the File Tree instead.
            for (const SidebarEntry &entry : window.activity_bar) {
              if (entry.id != id) continue;
              bool open = entry.panel.empty() ? window.sidebar_view == entry.kind
                                              : window.sidebar_view == SidebarViewKind::PLUGIN_PANEL && window.plugin_panel == entry.panel;
              if (open) window.sidebar_view = SidebarViewKind::FILE_TREE;
            }
            SetSidebarEntryShown(window, id, false);
          }
          if (context_menu.AddButton("Configure Activity Bar...")) {
            window.sidebar_view = SidebarViewKind::SETTINGS;
            window.layout.show_sidebar_panel = true;
          }
          break;
        }
        case RedactorWindow::ContextZone::NONE:
          break;
        }
      }
    ui.End();

    if (window.context_menu.closing) window.context_menu = {};
}

void PutPopups(RedactorWindow &window, UiBuilder &ui)
{
    // Consumed by whichever popup is open this frame; harmless no-op if none is.
    bool confirm = window.popup_nav.confirm_pressed;
    bool cancel = window.popup_nav.cancel_pressed;
    window.popup_nav.confirm_pressed = false;
    window.popup_nav.cancel_pressed = false;

    window.pr_view.dialog.Display(ui, window.res.pack, window.popup_nav.selected, confirm, cancel);

    if (window.github_consent.open) {
      switch (Popup{
        .icon = PopupIcon::WARNING,
        .title = "Allow GitHub access?",
        .msg = "The plugin \"" + window.github_consent.plugin + "\" wants to read this project's open pull\n"
               "requests and issues from GitHub, using the gh tool. It can't run other commands\n"
               "or merge anything. The permission lasts until Redactor is closed.",
        .options = {"Allow", "Deny"},
      }.Display(ui, window.res.pack, window.popup_nav.selected, confirm, cancel)) {
      case 0:
        window.github_consent.open = false;
        window.popup_nav.selected = 1;
        window.app->ext_host.github.Answer(window.github_consent.plugin, true);
        break;
      case 1:
        window.github_consent.open = false;
        window.popup_nav.selected = 1;
        window.app->ext_host.github.Answer(window.github_consent.plugin, false);
        break;
      }
    }

    if (window.git_consent.open) {
      switch (Popup{
        .icon = PopupIcon::WARNING,
        .title = "Allow Git access?",
        .msg = "The plugin \"" + window.git_consent.plugin + "\" wants to access this project's Git\n"
               "repository to view status, stage, commit, or manage branches and stashes.\n"
               "The permission lasts until Redactor is closed.",
        .options = {"Allow", "Deny"},
      }.Display(ui, window.res.pack, window.popup_nav.selected, confirm, cancel)) {
      case 0:
        window.git_consent.open = false;
        window.popup_nav.selected = 1;
        window.app->ext_host.git.Answer(window.git_consent.plugin, true);
        break;
      case 1:
        window.git_consent.open = false;
        window.popup_nav.selected = 1;
        window.app->ext_host.git.Answer(window.git_consent.plugin, false);
        break;
      }
    }

    if (!window.capability_consents.empty()) {
      const RedactorWindow::CapabilityConsent ask = window.capability_consents.front();
      const bool tasks = ask.cap == Capability::TASKS;
      int choice = Popup{
        .icon = PopupIcon::WARNING,
        .title = tasks ? "Allow running programs?" : "Allow SQLite access?",
        .msg = tasks ? "The plugin \"" + ask.plugin + "\" wants to run programs on this computer\n"
                       "(commands and scripts, in this project's folder).\n"
                       "The permission lasts until Redactor is closed."
                     : "The plugin \"" + ask.plugin + "\" wants to open and change SQLite database\n"
                       "files. The permission lasts until Redactor is closed.",
        .options = {"Allow", "Deny"},
      }.Display(ui, window.res.pack, window.popup_nav.selected, confirm, cancel);
      if (choice == 0 || choice == 1) {
        window.capability_consents.erase(window.capability_consents.begin());
        window.popup_nav.selected = 1;
        window.app->ext_host.AnswerConsent(ask.plugin, ask.cap, choice == 0);
      }
    }

    if (window.unsaved.changes) {
      switch (Popup{
        .icon = PopupIcon::WARNING,
        .title = "Unsaved changes",
        .msg = "Are you sure you want to close without saving?",
        .options = {"Yes", "No"},
      }.Display(ui, window.res.pack, window.popup_nav.selected, confirm, cancel)) {
      case 0: {
        if (window.unsaved.file_index >= 0 && window.unsaved.file_index < (IZ)window.app->editor_controller.editors.size()) {
          auto &ed = window.app->editor_controller.editors[window.unsaved.file_index];
          window.app->crash_recovery.ClearBuffer(ed->file_target.filename);
        }
        if (window.unsaved.closing_window) {
          // Discard this document from every leaf in the window — we're
          // tearing the whole window down, not closing one tab.
          ForceCloseTab(window, window.unsaved.file_index);
        } else {
          ForceCloseTabInstance(window, window.unsaved.pending_leaf_id, window.unsaved.pending_tab_position);
        }
        window.unsaved.file_index = 0;
        window.unsaved.pending_leaf_id = 0;
        window.unsaved.pending_tab_position = 0;
        window.unsaved.changes = false;
        window.popup_nav.selected = 1;
        // If closing the whole window, continue to the next dirty tab
        if (window.unsaved.closing_window) {
          int next_dirty = FindFirstDirtyTab(window);
          if (next_dirty >= 0) {
            window.unsaved.changes = true;
            window.unsaved.file_index = next_dirty;
          } else {
            window.unsaved.closing_window = false;
            window.pending_close = true;
          }
        }
        break;
      }
      case 1:
        window.unsaved.file_index = 0;
        window.unsaved.changes = false;
        window.unsaved.closing_window = false;  // cancel window close
        window.popup_nav.selected = 1;
        break;
      }
    }

    if (window.save_conflict) {
      Editor *ed = nullptr;
      for (auto &open : window.app->editor_controller.editors) {
        if (open.get() == window.save_conflict) ed = open.get();
      }
      if (!ed) {
        window.save_conflict = nullptr; // closed meanwhile
      } else {
        I64 chosen = Popup{
          .icon = PopupIcon::WARNING,
          .title = "Changed on disk",
          .msg = FS::GetFileName(ed->file_target.filename) + " was changed on disk since you opened or saved it.\n"
                 "Overwrite it with your version, or reload it and lose your changes?",
          .options = {"Overwrite", "Reload", "Cancel"},
        }.Display(ui, window.res.pack, window.popup_nav.selected, confirm, cancel);
        if (chosen >= 0) {
          window.save_conflict = nullptr;
          window.popup_nav.selected = 1;
        }
        if (chosen == 0) {
          if (window.GetEditor() == ed) {
            SaveEditorNow(window);
          } else {
            ed->SaveFormatted();
          }
        } else if (chosen == 1) {
          ed->ReloadFromFile();
        }
      }
    }

    if (window.error_view.errors.size()) {
      ErrorPopup &first = window.error_view.errors[0];
      switch (Popup{
        .icon = PopupIcon::WARNING,
        .title = first.title,
        .msg = first.msg,
        .options = {"OK"},
      }.Display(ui, window.res.pack, window.popup_nav.selected, confirm, cancel)) {
      case 0:
        window.error_view.errors.erase(window.error_view.errors.begin());
        window.popup_nav.selected = 0;
        break;
      }
    }

    if (window.file_ops.remove_open) {
      switch (Popup{
        .icon = PopupIcon::WARNING,
        .title = "Delete File",
        .msg = "Are you sure you want to delete " + FS::GetFileName(window.file_ops.remove_target) + "?",
        .options = {"Yes", "No"},
      }.Display(ui, window.res.pack, window.popup_nav.selected, confirm, cancel)) {
      case 0:
        {
          FileTree::OpResult removed = FileTree::Remove(window.file_ops.remove_target);
          if (!removed.error.empty()) {
            window.error_view.Error("Delete failed", removed.error);
          }
          window.app->FilesChanged();
          window.file_ops.remove_open = false;
          window.popup_nav.selected = 1;
        }
        break;
      case 1:
        window.file_ops.remove_open = false;
        window.popup_nav.selected = 1;
        break;
      }
    }

    if (window.file_ops.rename_open) {
      ui.BeginScreen();
        ui.SetDims(ui.DimProp(1), ui.DimProp(1));
        ui.SetAlign(0.5f, 0.5f);
        ui.BeginColumn();
          ui.SetBorder(0x555555FF);
          ui.SetColor(0x222222EE);
          ui.SetPadding(20, 20);
          ui.BeginRow();
            ui.MediaText("font.ui", "Rename:", 0xFFFFFFFF);
          ui.End();
          ui.BeginRow();
            ui.SetColor(0x111111FF);
            ui.SetBorder(0x555555FF);
            ui.SetPadding(5, 5);
            ui.SetDims(ui.DimPx(300), ui.DimAuto());
            window.file_ops.rename_input.Render(ui, "New name...", true);
          ui.End();
        ui.End();
      ui.End();
    }

    if (window.file_ops.create_open) {
      ui.BeginScreen();
        ui.SetDims(ui.DimProp(1), ui.DimProp(1));
        ui.SetAlign(0.5f, 0.5f);
        ui.BeginColumn();
          ui.SetBorder(0x555555FF);
          ui.SetColor(0x222222EE);
          ui.SetPadding(20, 20);
          ui.BeginRow();
            std::string dir_name = FS::GetFileName(window.file_ops.create_target_dir);
            if (dir_name.empty()) dir_name = window.file_ops.create_target_dir;
            std::string title = (window.file_ops.create_is_folder ? "New Folder in " : "New File in ") + dir_name + ":";
            ui.MediaText("font.ui", title, 0xFFFFFFFF);
          ui.End();
          ui.BeginRow();
            ui.SetColor(0x111111FF);
            ui.SetBorder(0x555555FF);
            ui.SetPadding(5, 5);
            ui.SetDims(ui.DimPx(300), ui.DimAuto());
            window.file_ops.create_input.Render(ui, window.file_ops.create_is_folder ? "Folder name..." : "File name...", true);
          ui.End();
        ui.End();
      ui.End();
    }

    if (window.search.show) {
      auto [out_w, out_h] = window.GetOutputSize();

      ui.BeginScreen();
        ui.SetDims(ui.DimProp(1), ui.DimProp(1));
        ui.SetPadding((out_w / window.scale) - 480, 10);
        ui.BeginColumn();
          ui.SetBorder(0x555555FF);
          ui.SetColor(0x222222EE);
          ui.SetPadding(8, 6);

          // Find Row
          ui.BeginRow();
            // Toggle Replace mode
            ui.BeginRow();
              ui.SetID("toggle_replace_mode");
              ui.SetColor(window.search.replace_mode ? 0x556688FF : 0x333333FF);
              ui.SetBorder(0x444444FF);
              ui.SetPointerCursor();
              ui.SetPadding(6, 2);
              ui.MediaText("font.ui", window.search.replace_mode ? "v" : ">", 0xFFFFFFFF);
              if (ui.IsClicked()) {
                window.search.replace_mode = !window.search.replace_mode;
              }
            ui.End();
            ui.InsertGap(6, 6);

            ui.MediaText("font.ui", "Find:", 0xAAAAAAFF);
            ui.InsertGap(6, 6);
            window.search.buf.Render(ui, "Search...", false);
            ui.InsertGap(8, 8);

            // Match count, of the text as it is now
            window.RefreshSearchMatches();
            if (!window.search.matches.empty()) {
              ui.MediaText("font.ui", TempStringBuf::Fmt("[%d/%d]", (int)window.search.match_index + 1, (int)window.search.matches.size()), 0x88FF88FF);
            } else if (window.search.timed_out) {
              ui.MediaText("font.ui", "[Regex too slow]", 0xFF8888FF);
            } else if (!window.search.error.empty()) {
              ui.MediaText("font.ui", "[Invalid regex]", 0xFF8888FF);
            } else if (!window.search.buf.buf.empty()) {
              ui.MediaText("font.ui", "[No matches]", 0xFF8888FF);
            }
            ui.InsertGap(8, 8);

            // Prev Match button
            ui.BeginRow();
              ui.SetID("search_prev");
              ui.SetColor(0x3A3A3AFF);
              ui.SetBorder(0x444444FF);
              ui.SetPointerCursor();
              ui.SetPadding(6, 2);
              ui.MediaText("font.ui", "<", 0xCCCCCCFF);
              if (ui.IsClicked()) {
                window.SearchPrevMatch();
              }
            ui.End();
            ui.InsertGap(4, 4);

            // Next Match button
            ui.BeginRow();
              ui.SetID("search_next");
              ui.SetColor(0x3A3A3AFF);
              ui.SetBorder(0x444444FF);
              ui.SetPointerCursor();
              ui.SetPadding(6, 2);
              ui.MediaText("font.ui", ">", 0xCCCCCCFF);
              if (ui.IsClicked()) {
                window.SearchNextMatch();
              }
            ui.End();
            ui.InsertGap(6, 6);

            // Option toggles: match case, whole word, regular expression
            auto put_toggle = [&](const char *id, const char *label, bool &on) {
              ui.BeginRow();
                ui.SetID(id);
                ui.SetColor(on ? 0x4466AAFF : 0x333333FF);
                ui.SetBorder(0x444444FF);
                ui.SetPointerCursor();
                ui.SetPadding(6, 2);
                ui.MediaText("font.ui", label, on ? 0xFFFFFFFF : 0x888888FF);
                if (ui.IsClicked()) {
                  on = !on;
                  window.UpdateSearchMatches();
                }
              ui.End();
              ui.InsertGap(4, 4);
            };
            put_toggle("search_match_case", "Aa", window.search.match_case);
            put_toggle("search_whole_word", "W", window.search.whole_word);
            put_toggle("search_regex", ".*", window.search.use_regex);
            ui.InsertGap(2, 2);

            // Close button
            ui.BeginRow();
              ui.SetID("search_close");
              ui.SetColor(0x3A3A3AFF);
              ui.SetBorder(0x444444FF);
              ui.SetPointerCursor();
              ui.SetPadding(6, 2);
              ui.MediaText("font.ui", "X", 0xCCCCCCFF);
              if (ui.IsClicked()) {
                window.search.show = false;
                window.search.buf.focused = false;
                window.search.replace_buf.focused = false;
              }
            ui.End();
          ui.End();

          // Replace Row (when replace_mode is active)
          if (window.search.replace_mode) {
            ui.InsertGap(4, 4);
            ui.BeginRow();
              ui.InsertGap(20, 20);
              ui.MediaText("font.ui", "Replace:", 0xAAAAAAFF);
              ui.InsertGap(6, 6);
              window.search.replace_buf.Render(ui, "Replace with...", false);
              ui.InsertGap(8, 8);

              // Replace button
              ui.BeginRow();
                ui.SetID("search_btn_replace");
                ui.SetColor(0x3A3A3AFF);
                ui.SetBorder(0x444444FF);
                ui.SetPointerCursor();
                ui.SetPadding(8, 2);
                ui.MediaText("font.ui", "Replace", 0xCCCCCCFF);
                if (ui.IsClicked()) {
                  window.ReplaceCurrentMatch();
                }
              ui.End();
              ui.InsertGap(4, 4);

              // Replace All button
              ui.BeginRow();
                ui.SetID("search_btn_replace_all");
                ui.SetColor(0x3A3A3AFF);
                ui.SetBorder(0x444444FF);
                ui.SetPointerCursor();
                ui.SetPadding(8, 2);
                ui.MediaText("font.ui", "All", 0xCCCCCCFF);
                if (ui.IsClicked()) {
                  window.ReplaceAllMatches();
                }
              ui.End();
            ui.End();
          }

        ui.End();
      ui.End();
    }

}

void PutActionMenu(RedactorWindow &window, UiBuilder &ui)
{
  if (window.action_menu.open) {
    std::string_view query = window.action_menu.search.buf;
    CommandContext ctx{window};
    auto &matching_cmds = window.action_menu.matching;
    window.app->commands.FindMatching(query, ctx, matching_cmds);

    // The labels only change with the matches, the commands or the keymap, so
    // an idle palette reuses them.
    auto &labels = window.action_menu.labels;
    Keymap &keymap = window.Keys();
    if (!labels.built || labels.registry_generation != window.app->commands.generation || labels.keymap_generation != keymap.generation || labels.commands != matching_cmds) {
      labels.built = true;
      labels.registry_generation = window.app->commands.generation;
      labels.keymap_generation = keymap.generation;
      labels.commands = matching_cmds;
      labels.text.clear();
      for (const auto *cmd : matching_cmds) {
        std::string label = cmd->category.empty() ? cmd->title : cmd->category + ": " + cmd->title;
        std::string shortcut = keymap.ShortcutText(cmd->id);
        if (!shortcut.empty()) label += " (" + shortcut + ")";
        labels.text.push_back(std::move(label));
      }
    }


    auto [out_w, out_h] = window.GetOutputSize();
    F32 viewport_h = (window.scale > 0.0f) ? ((F32)out_h / window.scale) : (F32)out_h;
    F32 max_allowed_h = viewport_h * 0.80f;

    const F32 row_h = 38.0f;
    size_t row_count = 1 + (matching_cmds.empty() ? 1 : matching_cmds.size());
    F32 content_h = (F32)row_count * row_h;
    F32 menu_w = 480.0f;
    F32 menu_h = Math::Min(content_h, max_allowed_h);
    if (menu_h < row_h) menu_h = row_h;

    ActionMenu action_menu(ui, menu_w, menu_h);
    bool exec_trigger = window.action_menu.execute;
    window.action_menu.execute = false;
    bool any_hovered = false;

    window.action_menu.search.Render(ui, "> Search actions...", true);

    if (matching_cmds.empty()) {
      ui.BeginRow();
      ui.SetID("action_menu_no_matches");
      ui.SetPadding(10, 10);
      ui.SetDims(ui.DimProp(1), ui.DimAuto());
      ui.MediaText("font.ui", "No matching actions", 0x888888FF);
      ui.End();
    } else {
      IZ item_idx = 0;
      for (const auto *cmd : matching_cmds) {
        const std::string &label = labels.text[item_idx];
        bool is_sel = (item_idx == window.action_menu.selected);
        if (is_sel) {
          if (auto *elem = window.focus.Get(ui.current->hash)) {
            float target_y = (item_idx == 0) ? 0.0f : (item_idx + 1) * row_h;
            float viewport = elem->rect.h > 0 ? elem->rect.h : menu_h;
            float row_bottom = (item_idx + 2) * row_h;
            if (-elem->scroll.y > target_y) {
              elem->scroll.y = -target_y;
            } else if (-elem->scroll.y + viewport < row_bottom) {
              elem->scroll.y = -(row_bottom - viewport);
            }
          }
        }
        // Captures the command's pointer, not a copy of its id: small enough
        // for std::function to hold without allocating. The id is copied on a
        // click, as a command may register others and move the registry's.
        if (action_menu.PutAction(label, [&window, cmd]() {
          CommandContext c{window};
          std::string id = cmd->id;
          window.app->commands.Execute(id, c);
        }, is_sel, exec_trigger)) {
          any_hovered = true;
        }
        item_idx++;
      }
    }

    IZ count = (IZ)matching_cmds.size();
    if (window.action_menu.selected >= count) {
      window.action_menu.selected = count > 0 ? count - 1 : 0;
    }

    window.action_menu.open = action_menu.open;
    window.action_menu.hovered = any_hovered;
    window.action_menu.item_count = count;
  }

  if (window.file_tree_drag.is_dragging && !window.file_tree_drag.drag_path.empty()) {
      ui.BeginRow();
        ui.SetID("dnd_overlay");
        ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
        ui.SetPadding(8, 4);
        ui.SetColor(0x224466DD);
        ui.SetBorder(0x4488FFCC);
        std::string drag_label = "Moving: " + FS::GetFileName(window.file_tree_drag.drag_path);
        if (!window.file_tree_drag.drop_target.empty()) {
          drag_label += " -> " + FS::GetFileName(window.file_tree_drag.drop_target);
        }
        ui.MediaText("font.ui", drag_label, 0xFFFFFFFF);
      ui.End();
    }

    window.DisplayFilePicker(ui);
}

// ":42" or ":42:5" in the switcher's box: the line (and column) to go to.
// `line` is 0 when no number has been typed yet.
struct GotoTarget { int line = 0; int column = 0; };

static GotoTarget ParseGotoTarget(std::string_view text)
{
  GotoTarget target;
  text.remove_prefix(1);  // the ':'
  size_t i = 0;
  auto number = [&](int &out) {
    size_t start = i;
    while (i < text.size() && text[i] >= '0' && text[i] <= '9' && i - start < 9) i++;
    if (i > start) out = std::atoi(std::string(text.substr(start, i - start)).c_str());
    return i > start;
  };
  if (number(target.line) && i < text.size() && text[i] == ':') {
    i++;
    number(target.column);
  }
  return target;
}

// The switcher's ":" box in a hex tab: an offset, decimal or 0x hex.
static void PutGotoOffset(RedactorWindow &window, UiBuilder &ui, HexView &hex)
{
  std::optional<U64> offset = HexView::ParseOffset(std::string_view(window.file_switcher.search.buf).substr(1));
  bool valid = offset && hex.file_size > 0;

  ActionMenu menu(ui, 550.0f, 76.0f);
  bool exec_trigger = window.file_switcher.execute;
  window.file_switcher.execute = false;
  window.file_switcher.search.Render(ui, "Go to offset, decimal or 0x hex  (Ctrl+G)", true);

  bool hovered = false;
  if (valid) {
    U64 at = std::min(*offset, hex.file_size - 1);
    std::string label = TempStringBuf::Fmt("Go to offset 0x%llx (%llu) of %llu bytes", (unsigned long long)at,
                                           (unsigned long long)at, (unsigned long long)hex.file_size).data;
    hovered = menu.PutAction(label, [&window, at]() {
      if (HexView *h = window.GetEditor() ? window.GetEditor()->Hex() : nullptr) h->GotoOffset(at);
    }, true, exec_trigger);
  } else {
    ui.BeginRow();
    ui.SetID("file_switcher_goto_hint");
    ui.SetPadding(10, 10);
    ui.SetDims(ui.DimProp(1), ui.DimAuto());
    ui.MediaText("font.ui", hex.file_size ? "Type an offset (64 or 0x40)" : "The file is empty", 0x888888FF);
    ui.End();
  }

  window.file_switcher.selected = 0;
  window.file_switcher.open = menu.open;
  window.file_switcher.hovered = hovered;
  window.file_switcher.item_count = valid ? 1 : 0;
}

static void PutGotoLine(RedactorWindow &window, UiBuilder &ui)
{
  Editor *editor = window.GetEditor();
  if (HexView *hex = editor ? editor->Hex() : nullptr) {
    PutGotoOffset(window, ui, *hex);
    return;
  }
  int line_count = editor ? (int)editor->buffer.lines.size() : 0;
  GotoTarget target = ParseGotoTarget(window.file_switcher.search.buf);
  bool valid = editor && target.line > 0;
  int line = Math::Clamp(target.line, 1, Math::Max(line_count, 1));

  ActionMenu menu(ui, 550.0f, 76.0f);
  bool exec_trigger = window.file_switcher.execute;
  window.file_switcher.execute = false;
  window.file_switcher.search.Render(ui, "Go to line[:column]  (Ctrl+G)", true);

  bool hovered = false;
  if (valid) {
    int column = Math::Max(target.column, 1);
    std::string label = "Go to line " + std::to_string(line);
    if (target.column > 0) label += ", column " + std::to_string(column);
    label += " of " + std::to_string(line_count);
    hovered = menu.PutAction(label, [&window, line, column]() {
      Editor *ed = window.GetEditor();
      if (!ed) return;
      window.PushNavLocation();
      BufferCurs at = ed->buffer.SanitizeCursor({line - 1, column - 1});
      ed->cursor_a = ed->cursor_b = at;
      ed->CenterScrollToCursor();
    }, true, exec_trigger);
  } else {
    ui.BeginRow();
    ui.SetID("file_switcher_goto_hint");
    ui.SetPadding(10, 10);
    ui.SetDims(ui.DimProp(1), ui.DimAuto());
    ui.MediaText("font.ui", editor ? "Type a line number" : "Open a file to go to a line", 0x888888FF);
    ui.End();
  }

  window.file_switcher.selected = 0;
  window.file_switcher.open = menu.open;
  window.file_switcher.hovered = hovered;
  window.file_switcher.item_count = valid ? 1 : 0;
}

void PutFileSwitcher(RedactorWindow &window, UiBuilder &ui)
{
  if (window.file_switcher.open && !window.file_switcher.search.buf.empty() &&
      window.file_switcher.search.buf[0] == ':') {
    PutGotoLine(window, ui);
    return;
  }
  if (window.file_switcher.open) {
    std::string query = window.file_switcher.search.buf;
    for (auto &c : query) c = std::tolower(c);

    std::string root_prefix = "";
    if (window.file_tree.has_value()) {
      root_prefix = window.file_tree->root_path;
      if (!root_prefix.empty() && root_prefix.back() != '/' && root_prefix.back() != '\\') {
        root_prefix += "/";
      }
    }

    struct SwitcherItem {
      std::string full_path;
      std::string display_name;
    };

    std::vector<SwitcherItem> matching_files;
    for (const auto &full_path : window.file_switcher.indexed_files) {
      std::string rel_path = full_path;
      if (!root_prefix.empty() && rel_path.rfind(root_prefix, 0) == 0) {
        rel_path = rel_path.substr(root_prefix.size());
      }
      if (FuzzyMatch(query, rel_path)) {
        matching_files.push_back({ full_path, rel_path });
        if (matching_files.size() >= 50) break;
      }
    }

    auto [out_w, out_h] = window.sdl_renderer ? window.GetOutputSize() : OutputSize{1280, 720};
    F32 max_allowed_h = (F32)(out_h / window.scale) * 0.70f;
    const F32 row_h = 38.0f;
    size_t row_count = 1 + (matching_files.empty() ? 1 : matching_files.size());
    F32 content_h = (F32)row_count * row_h;
    F32 menu_w = 550.0f;
    F32 menu_h = Math::Min(content_h, max_allowed_h);
    if (menu_h < row_h) menu_h = row_h;

    ActionMenu file_menu(ui, menu_w, menu_h);
    bool exec_trigger = window.file_switcher.execute;
    window.file_switcher.execute = false;
    bool any_hovered = false;

    window.file_switcher.search.Render(ui, "Search files by name (Ctrl+P)...", true);

    if (matching_files.empty()) {
      ui.BeginRow();
      ui.SetID("file_switcher_no_matches");
      ui.SetPadding(10, 10);
      ui.SetDims(ui.DimProp(1), ui.DimAuto());
      ui.MediaText("font.ui", "No matching files", 0x888888FF);
      ui.End();
    } else {
      IZ item_idx = 0;
      for (auto &item : matching_files) {
        bool is_sel = (item_idx == window.file_switcher.selected);
        if (is_sel) {
          if (auto *elem = window.focus.Get(ui.current->hash)) {
            float target_y = (item_idx == 0) ? 0.0f : (item_idx + 1) * row_h;
            float viewport = elem->rect.h > 0 ? elem->rect.h : menu_h;
            float row_bottom = (item_idx + 2) * row_h;
            if (-elem->scroll.y > target_y) {
              elem->scroll.y = -target_y;
            } else if (-elem->scroll.y + viewport < row_bottom) {
              elem->scroll.y = -(row_bottom - viewport);
            }
          }
        }
        std::string target_path = item.full_path;
        if (file_menu.PutAction(item.display_name, [&window, target_path]() {
          OpenFile(window, target_path);
        }, is_sel, exec_trigger)) {
          any_hovered = true;
        }
        item_idx++;
      }
    }

    IZ count = (IZ)matching_files.size();
    if (window.file_switcher.selected >= count) {
      window.file_switcher.selected = count > 0 ? count - 1 : 0;
    }

    window.file_switcher.open = file_menu.open;
    window.file_switcher.hovered = any_hovered;
    window.file_switcher.item_count = count;
  }
}

void PutSymbolPicker(RedactorWindow &window, UiBuilder &ui)
{
  auto &picker = window.symbol_picker;
  if (!picker.open) return;

  // Document symbols are fetched once and filtered here; workspace symbols
  // are already filtered by the server for the query (UpdateSymbolPicker).
  std::string query = picker.search.buf;
  for (auto &c : query) c = std::tolower(c);
  const size_t MAX_ROWS = 200;
  std::vector<size_t> matching;
  for (size_t i = 0; i < picker.symbols.size() && matching.size() < MAX_ROWS; i++) {
    if (picker.workspace || FuzzyMatch(query, picker.symbols[i].name)) {
      matching.push_back(i);
    }
  }

  std::string root_prefix = "";
  if (window.file_tree.has_value()) {
    root_prefix = window.file_tree->root_path;
    if (!root_prefix.empty() && root_prefix.back() != '/' && root_prefix.back() != '\\') {
      root_prefix += "/";
    }
  }

  std::string status;
  if (!picker.has_server) {
    status = picker.workspace ? "No language server running" : "No language server for this file";
  } else if (matching.empty()) {
    // While the server starts or indexes, an empty list means "not yet".
    status = !picker.server_work.empty() ? "No symbols yet (language server: " + picker.server_work + ")"
             : picker.loading ? "Loading symbols..."
             : "No matching symbols";
  }

  auto [out_w, out_h] = window.sdl_renderer ? window.GetOutputSize() : OutputSize{1280, 720};
  F32 max_allowed_h = (F32)(out_h / window.scale) * 0.70f;
  const F32 row_h = 38.0f;
  size_t row_count = 1 + (matching.empty() ? 1 : matching.size());
  F32 menu_h = Math::Min((F32)row_count * row_h, max_allowed_h);
  if (menu_h < row_h) menu_h = row_h;

  ActionMenu menu(ui, 600.0f, menu_h);
  bool exec_trigger = picker.execute;
  picker.execute = false;
  bool any_hovered = false;
  std::optional<LspSymbol> chosen;

  picker.search.Render(ui, picker.workspace ? "# Search symbols in workspace..." : "@ Search symbols in file...", true);

  if (!status.empty()) {
    ui.BeginRow();
    ui.SetID("symbol_picker_status");
    ui.SetPadding(10, 10);
    ui.SetDims(ui.DimProp(1), ui.DimAuto());
    ui.MediaText("font.ui", status, 0x888888FF);
    ui.End();
  }

  for (IZ row = 0; row < (IZ)matching.size(); row++) {
    const LspSymbol &sym = picker.symbols[matching[row]];
    bool is_sel = (row == picker.selected);
    if (is_sel) {
      if (auto *elem = window.focus.Get(ui.current->hash)) {
        float target_y = (row == 0) ? 0.0f : (row + 1) * row_h;
        float viewport = elem->rect.h > 0 ? elem->rect.h : menu_h;
        float row_bottom = (row + 2) * row_h;
        if (-elem->scroll.y > target_y) {
          elem->scroll.y = -target_y;
        } else if (-elem->scroll.y + viewport < row_bottom) {
          elem->scroll.y = -(row_bottom - viewport);
        }
      }
    }

    std::string name = (picker.workspace || !query.empty()) ? sym.name : std::string(sym.depth * 2, ' ') + sym.name;
    std::string info = LspSymbolKindName(sym.kind);
    if (picker.workspace) {
      if (!sym.container.empty()) info += "  " + sym.container;
      // Relative to the open folder when inside it; otherwise (system
      // headers, no folder open) just the file name, so the long absolute
      // path doesn't push the useful part out of the row.
      std::string rel_path;
      if (!root_prefix.empty() && sym.path.rfind(root_prefix, 0) == 0) {
        rel_path = sym.path.substr(root_prefix.size());
      } else {
        rel_path = FS::GetFileName(sym.path);
      }
      info += "  " + rel_path + ":" + std::to_string(sym.line + 1);
    } else {
      const std::string &extra = !sym.detail.empty() ? sym.detail : sym.container;
      if (!extra.empty()) info += "  " + extra;
      info += "  :" + std::to_string(sym.line + 1);
    }

    ui.BeginRow();
    ui.SetID(row);
    ui.SetPadding(10, 10);
    ui.SetBorder(0, 0x444444FF, 0, 0);
    ui.SetAlign(0.0, 0.5);
    ui.SetDims(ui.DimProp(1), ui.DimAuto());
    bool hovered = ui.IsHovered();
    ui.SetPointerCursor();
    ui.SetColor((is_sel || hovered) ? 0x555555FF : 0x333333FF);
    ui.MediaText("font.ui", name, 0xFFFFFFFF);
    ui.InsertGap(12, 12);
    ui.MediaText("font.ui.small", info, 0x999999FF);
    if (ui.IsClicked() || (is_sel && exec_trigger)) {
      chosen = sym;
    }
    ui.End();
    if (hovered) any_hovered = true;
  }

  IZ count = (IZ)matching.size();
  if (picker.selected >= count) {
    picker.selected = count > 0 ? count - 1 : 0;
  }

  picker.open = menu.open && !chosen.has_value();
  picker.hovered = any_hovered;
  picker.item_count = count;
  if (chosen) {
    picker.pending_jump = std::move(chosen);
  }
}


// Insert Color: a row of hues, the shades of the picked one, its preview and
// hex, and Insert/Cancel. Enter inserts; Escape or a click outside closes.
void PutColorPicker(RedactorWindow &window, UiBuilder &ui)
{
  auto &picker = window.color_picker;
  if (!picker.open) return;

  // The hex shows the color, unless it's being typed.
  if (!picker.hex.focused) {
    picker.hex.buf = RgbaToHex(picker.color);
    picker.hex_invalid = false;
  }

  bool insert = picker.execute;
  picker.execute = false;
  bool cancel = false;
  bool any_hovered = false;

  ActionMenu menu(ui, 320.0f, 380.0f);
  if (!menu.open) {
    picker.open = false;
    picker.hex.focused = false;
    return;
  }
  UiIdScope scope(ui, "color_picker");

  // Takes the color as the one picked, and shows it in the hex.
  auto pick = [&](HsvColor hsv) {
    picker.hsv = hsv;
    picker.color = HsvToRgba(hsv);
    picker.hex.buf = RgbaToHex(picker.color);
    picker.hex.focused = false;
    picker.hex_invalid = false;
  };

  // A swatch of the grids: true when it's clicked this frame.
  auto swatch = [&](IZ id, Rgba rgba, bool selected) -> bool {
    ui.BeginRow();
    ui.SetID(id);
    ui.SetPointerCursor();
    ui.SetDims(ui.DimProp(1), ui.DimProp(1));
    ui.SetBorder(ExactColor{selected ? 0xFFFFFFFF : rgba});
    ui.SetColor(ExactColor{rgba});
    if (ui.IsHovered()) any_hovered = true;
    bool clicked = ui.IsClicked();
    ui.End();
    return clicked;
  };

  // A button of the bottom row: true when it's clicked this frame.
  auto button = [&](std::string_view id, const char *label, Rgba fill, Rgba hover) -> bool {
    ui.BeginRow();
    ui.SetID(id);
    ui.SetPointerCursor();
    ui.SetPadding(6, 4);
    ui.SetAlign(0.5, 0.5);
    ui.SetDims(ui.DimProp(1), ui.DimAuto());
    bool hovered = ui.IsHovered();
    if (hovered) any_hovered = true;
    ui.SetColor(hovered ? hover : fill);
    bool clicked = ui.IsClicked();
    ui.MediaText("font.ui", label, 0xFFFFFFFF);
    ui.End();
    return clicked;
  };

  ui.BeginRow();
  ui.SetPadding(10, 8);
  ui.SetDims(ui.DimProp(1), ui.DimAuto());
  ui.MediaText("font.ui", "Insert Color", 0xFFFFFFFF);
  ui.End();

  // Hues, left to right.
  IZ sel_hue = std::clamp((IZ)std::lround(picker.hsv.h / (360.0f / COLOR_PICKER_HUES) - 0.5f), (IZ)0, (IZ)COLOR_PICKER_HUES - 1);
  ui.BeginRow();
  ui.SetPadding(10, 2);
  ui.SetDims(ui.DimProp(1), ui.DimPx(22));
  for (IZ i = 0; i < COLOR_PICKER_HUES; i++) {
    HsvColor hue = {(i + 0.5f) * 360.0f / COLOR_PICKER_HUES, 1, 1};
    if (swatch(1000 + i, HsvToRgba(hue), i == sel_hue)) {
      pick(HsvColor{hue.h, picker.hsv.s, picker.hsv.v});
    }
  }
  ui.End();

  // Shades of that hue: saturation left to right, value top to bottom.
  IZ sel_col = std::clamp((IZ)std::lround(picker.hsv.s * COLOR_PICKER_SHADE_COLS - 0.5f), (IZ)0, (IZ)COLOR_PICKER_SHADE_COLS - 1);
  IZ sel_row = std::clamp((IZ)std::lround((1 - picker.hsv.v) * COLOR_PICKER_SHADE_ROWS - 0.5f), (IZ)0, (IZ)COLOR_PICKER_SHADE_ROWS - 1);
  ui.BeginColumn();
  ui.SetPadding(10, 2);
  ui.SetDims(ui.DimProp(1), ui.DimPx(180));
  for (IZ row = 0; row < COLOR_PICKER_SHADE_ROWS; row++) {
    ui.BeginRow();
    ui.SetDims(ui.DimProp(1), ui.DimProp(1));
    for (IZ col = 0; col < COLOR_PICKER_SHADE_COLS; col++) {
      HsvColor shade = {picker.hsv.h, (col + 0.5f) / COLOR_PICKER_SHADE_COLS, 1 - (row + 0.5f) / COLOR_PICKER_SHADE_ROWS};
      if (swatch(row * COLOR_PICKER_SHADE_COLS + col, HsvToRgba(shade), col == sel_col && row == sel_row)) {
        pick(shade);
      }
    }
    ui.End();
  }
  ui.End();

  // The picked color, and its hex, which can be typed.
  ui.BeginRow();
  ui.SetPadding(10, 6);
  ui.SetDims(ui.DimProp(1), ui.DimAuto());
  ui.BeginRow();
  ui.SetID("preview");
  ui.SetDims(ui.DimPx(36), ui.DimPx(36));
  ui.SetBorder(ExactColor{0x888888FF});
  ui.SetColor(ExactColor{picker.color});
  ui.End();
  ui.InsertGap(10, 0);
  picker.hex.Render(ui, "#RRGGBB", true);
  ui.End();

  if (picker.hex_invalid) {
    ui.BeginRow();
    ui.SetID("hex_invalid");
    ui.SetPadding(10, 2);
    ui.SetDims(ui.DimProp(1), ui.DimAuto());
    ui.MediaText("font.ui", "Type a color as #RRGGBB", 0xE0AF68FF);
    ui.End();
  }

  ui.BeginRow();
  ui.SetPadding(10, 8);
  ui.SetDims(ui.DimProp(1), ui.DimAuto());
  cancel = button("cancel", "Cancel (Esc)", 0x333333FF, 0x555555FF);
  ui.InsertGap(8, 0);
  if (button("insert", "Insert (Enter)", 0x1B5E20FF, 0x2E7D32FF)) insert = true;
  ui.End();

  picker.hovered = any_hovered;
  if (cancel) {
    picker.open = false;
    picker.hex.focused = false;
  } else if (insert) {
    if (auto *editor = window.GetEditor()) editor->Insert(RgbaToHex(picker.color));
    picker.open = false;
    picker.hex.focused = false;
  }
}

void PutLspModals(RedactorWindow &window, UiBuilder &ui)
{
  if (window.lsp_rename.open) {
    ui.BeginScreen();
      ui.SetDims(ui.DimProp(1), ui.DimProp(1));
      ui.SetAlign(0.5f, 0.5f);
      ui.BeginColumn();
        ui.SetBorder(0x556688FF);
        ui.SetColor(0x222222EE);
        ui.SetPadding(20, 20);
        ui.BeginRow();
          ui.MediaText("font.ui", "Rename Symbol (F2):", 0xFFFFFFFF);
        ui.End();
        ui.BeginRow();
          ui.SetColor(0x111111FF);
          ui.SetBorder(0x556688FF);
          ui.SetPadding(5, 5);
          ui.SetDims(ui.DimPx(320), ui.DimAuto());
          window.lsp_rename.new_name_input.Render(ui, "New symbol name...", true);
        ui.End();
      ui.End();
    ui.End();
  }

  if (window.lsp_code_actions.open && !window.lsp_code_actions.actions.empty()) {
    auto *ed = window.GetEditor();
    Rect cursor_rect = ed ? ed->GetCursorRect(window.res.pack) : Rect{0, 0, 0, 0};
    auto [out_w, out_h] = window.sdl_renderer ? window.GetOutputSize() : OutputSize{1280, 720};
    float pad_x = cursor_rect.x / window.scale;
    float pad_y = (cursor_rect.y + cursor_rect.h + 4) / window.scale;
    if (pad_x > ((float)out_w / window.scale) - 340.0f) {
      pad_x = std::max(10.0f, ((float)out_w / window.scale) - 340.0f);
    }
    if (pad_y > ((float)out_h / window.scale) - 200.0f) {
      pad_y = std::max(10.0f, (cursor_rect.y - 150.0f) / window.scale);
    }

    ui.BeginScreen();
      ui.SetDims(ui.DimProp(1), ui.DimProp(1));
      ui.SetPadding(pad_x, pad_y);
      ui.BeginColumn();
        ui.SetBorder(0x556688FF);
        ui.SetColor(0x222222EE);
        ui.SetPadding(6, 4);
        ui.BeginRow();
          ui.MediaText("font.ui", "Quick Fix / Code Actions:", 0xAAAAFFFF);
        ui.End();
        int i = 0;
        for (auto &action : window.lsp_code_actions.actions) {
          ui.BeginRow();
            ui.SetID(TempStringBuf::Fmt("code_action_%d", i));
            ui.SetInteractive(true);
            ui.SetPointerCursor();
            ui.SetPadding(4, 3);
            if (i == window.lsp_code_actions.selected || ui.IsHovered()) {
              ui.SetColor(0x334466FF);
            }
            if (ui.IsClicked()) {
              window.ApplyCodeAction(action);
              window.lsp_code_actions.open = false;
            }
            ui.BeginRow();
              std::string prefix = action.kind.empty() ? "[Fix] " : ("[" + action.kind + "] ");
              ui.MediaText("font.code", prefix + action.title, 0xEEEEEEFF);
            ui.End();
          ui.End();
          i++;
        }
      ui.End();
    ui.End();
  }
}

void PutAiEditModal(RedactorWindow &window, UiBuilder &ui)
{
  if (!window.ai_edit.open) return;

  F32 menu_w = 540.0f;
  F32 menu_h = window.ai_edit.show_diff_preview ? 280.0f : 110.0f;

  ActionMenu modal(ui, menu_w, menu_h);
  window.ai_edit.input.Render(ui, "Ask AI to edit code (e.g. 'Add error handling', 'Refactor')...", true);

  if (window.ai_edit.is_generating) {
    ui.BeginRow();
      ui.SetPadding(8, 6);
      ui.SetDims(ui.DimProp(1), ui.DimAuto());
      ui.MediaText("font.ui", "Generating AI modification...", 0xE0AF68FF);
    ui.End();
  } else if (window.ai_edit.show_diff_preview) {
    ui.BeginColumn();
      ui.SetDims(ui.DimProp(1), ui.DimProp(1));
      ui.SetPadding(6, 4);

      ui.BeginRow();
        ui.SetDims(ui.DimProp(1), ui.DimAuto());
        ui.MediaText("font.ui", "AI PROPOSED DIFF (Ctrl+Enter: Apply, Esc: Dismiss)", 0x73DACAFF);
      ui.End();

      ui.BeginRow();
        ui.SetDims(ui.DimProp(1), ui.DimAuto());
        ui.SetPadding(4, 2);
        ui.SetColor(0x223322FF);
        std::string preview_text = window.ai_edit.proposed_code;
        if (preview_text.size() > 200) {
          preview_text = preview_text.substr(0, 197) + "...";
        }
        ui.MediaText("font.code", preview_text, 0x9ECE6AFF);
      ui.End();

      ui.BeginRow();
        ui.SetDims(ui.DimProp(1), ui.DimAuto());
        ui.SetPadding(6, 4);

        // Apply Button
        ui.BeginRow();
          ui.SetID("btn_ai_apply");
          ui.SetPointerCursor();
          ui.SetPadding(6, 4);
          if (ui.IsHovered()) ui.SetColor(0x2E7D32FF); else ui.SetColor(0x1B5E20FF);
          ui.SetBorder(0x4CAF50FF);
          if (ui.IsClicked()) {
            window.AcceptAiEdit();
          }
          ui.MediaText("font.ui", "Apply (Ctrl+Enter)", 0xFFFFFFFF);
        ui.End();

        // Dismiss Button
        ui.BeginRow();
          ui.SetID("btn_ai_dismiss");
          ui.SetPointerCursor();
          ui.SetPadding(6, 4);
          if (ui.IsHovered()) ui.SetColor(0x555555FF); else ui.SetColor(0x333333FF);
          ui.SetBorder(0x777777FF);
          if (ui.IsClicked()) {
            window.DismissAiEdit();
          }
          ui.MediaText("font.ui", "Dismiss (Esc)", 0xCCCCCCFF);
        ui.End();
      ui.End();
    ui.End();
  } else {
    ui.BeginRow();
      ui.SetPadding(8, 4);
      ui.SetDims(ui.DimProp(1), ui.DimAuto());
      ui.MediaText("font.ui", "Press Enter to run prompt on selection. Esc to cancel.", 0x888888FF);
    ui.End();
  }
}

static void WirePluginModalButtons(DeclarativeWidget &w, RedactorWindow &window, int depth = 0)
{
  if (depth >= DeclarativeUiRenderer::MAX_NESTING_DEPTH) return;
  if (w.kind == WidgetKind::BUTTON) {
    auto original_on_click = std::move(w.on_click);
    w.on_click = [&window, original_on_click = std::move(original_on_click)](const std::string &id, const std::string &label) {
      // The click runs plugin code (its own closure, then the modal's result
      // handler) with this window and its editor bound, as a command would.
      std::optional<ExtHost::CallScope> scope;
      if (window.app) scope.emplace(window.app->ext_host, &window);

      if (original_on_click) {
        original_on_click(id, label);
      }

      auto dispatch = window.plugin_modal.dispatch_result;
      if (dispatch) {
        window.plugin_modal.open = false;
        dispatch(id, label);
      } else if (!original_on_click) {
        window.plugin_modal.open = false;
      }
    };
  }
  for (auto &child : w.children) {
    WirePluginModalButtons(child, window, depth + 1);
  }
}

void PutPluginModal(RedactorWindow &window, UiBuilder &ui)
{
  if (!window.plugin_modal.open) return;

  // Render off a copy, not window.plugin_modal.widget directly: a
  // button's on_click (wired below) can call straight back into the
  // plugin, and a common pattern — a multi-step dialog — has that
  // handler call ui::showModal again immediately, which reassigns
  // window.plugin_modal.widget. Rendering the live member would leave
  // this function's still-recursing Render() call holding a reference
  // into a tree that just got replaced out from under it.
  DeclarativeWidget widget_copy = window.plugin_modal.widget;
  WirePluginModalButtons(widget_copy, window);

  ui.BeginScreen();
    ui.SetID("plugin_modal_backdrop");
    ui.SetAlign(0.5, 0.5);
    ui.SetDims(ui.DimProp(1), ui.DimProp(1));
    ui.SetColor(0x00000066);
    if (ui.IsClicked()) {
      window.plugin_modal.open = false;
    }

    DeclarativeUiRenderer::Render(ui, widget_copy, &window.plugin_modal.ui_state);
  ui.End();
}

void PutPluginQuickPick(RedactorWindow &window, UiBuilder &ui)
{
  auto &picker = window.plugin_quick_pick;
  if (!picker.open) return;

  std::string query = picker.search.buf;
  for (auto &c : query) c = (char)std::tolower((unsigned char)c);

  std::vector<IZ> matching;
  for (IZ i = 0; i < (IZ)picker.items.size(); i++) {
    const auto &item = picker.items[i];
    std::string search_target = item.label;
    if (!item.description.empty()) {
      search_target += " " + item.description;
    }
    if (FuzzyMatch(query, search_target)) {
      matching.push_back(i);
      if (matching.size() >= 100) break;
    }
  }

  auto [out_w, out_h] = window.sdl_renderer ? window.GetOutputSize() : OutputSize{1280, 720};
  F32 max_allowed_h = (F32)(out_h / window.scale) * 0.70f;
  const F32 row_h = 38.0f;
  size_t row_count = 1 + (matching.empty() ? 1 : matching.size());
  F32 menu_w = 550.0f;
  F32 menu_h = Math::Min((F32)row_count * row_h, max_allowed_h);
  if (menu_h < row_h) menu_h = row_h;

  ActionMenu menu(ui, menu_w, menu_h);
  bool exec_trigger = picker.execute;
  picker.execute = false;
  bool any_hovered = false;
  std::optional<RedactorWindow::PluginQuickPickItem> chosen;

  picker.search.Render(ui, picker.placeholder.empty() ? "Select an item..." : picker.placeholder.c_str(), true);

  if (matching.empty()) {
    ui.BeginRow();
    ui.SetID("quick_pick_no_matches");
    ui.SetPadding(10, 10);
    ui.SetDims(ui.DimProp(1), ui.DimAuto());
    ui.MediaText("font.ui", "No matching items", 0x888888FF);
    ui.End();
  } else {
    for (IZ row = 0; row < (IZ)matching.size(); row++) {
      const auto &item = picker.items[matching[row]];
      bool is_sel = (row == picker.selected);
      if (is_sel) {
        if (auto *elem = window.focus.Get(ui.current->hash)) {
          float target_y = (row == 0) ? 0.0f : (row + 1) * row_h;
          float viewport = elem->rect.h > 0 ? elem->rect.h : menu_h;
          float row_bottom = (row + 2) * row_h;
          if (-elem->scroll.y > target_y) {
            elem->scroll.y = -target_y;
          } else if (-elem->scroll.y + viewport < row_bottom) {
            elem->scroll.y = -(row_bottom - viewport);
          }
        }
      }

      ui.BeginRow();
      ui.SetID((IZ)row);
      ui.SetPadding(10, 10);
      ui.SetBorder(0, 0x444444FF, 0, 0);
      ui.SetAlign(0.0f, 0.5f);
      ui.SetDims(ui.DimProp(1), ui.DimAuto());
      bool hovered = ui.IsHovered();
      ui.SetPointerCursor();
      ui.SetColor((is_sel || hovered) ? 0x555555FF : 0x333333FF);
      ui.MediaText("font.ui", item.label, 0xFFFFFFFF);
      if (!item.description.empty()) {
        ui.InsertGap(12, 12);
        ui.MediaText("font.ui.small", item.description, 0x999999FF);
      }
      if (ui.IsClicked() || (is_sel && exec_trigger)) {
        chosen = item;
      }
      ui.End();
      if (hovered) any_hovered = true;
    }
  }

  IZ count = (IZ)matching.size();
  if (picker.selected >= count) {
    picker.selected = count > 0 ? count - 1 : 0;
  }

  if (!menu.open || chosen.has_value()) {
    picker.open = false;
    auto cb = std::move(picker.on_select);
    picker.on_select = nullptr;
    if (cb) {
      cb(chosen.has_value() ? &*chosen : nullptr);
    }
  } else {
    picker.hovered = any_hovered;
    picker.item_count = count;
  }
}


// A file tree row was pressed and released without dragging: open the file
// or toggle the folder.
