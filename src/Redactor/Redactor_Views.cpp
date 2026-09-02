#include "Redactor_Views.hpp"
#include "FileIcons.hpp"
#include "ContextMenu.hpp"
#include "ActionMenu.hpp"
#include "Popup.hpp"
#include "Terminal/TerminalUI.hpp"
#include "FileTree.hpp"
#include <filesystem>

void PutFileTree(Redactor &redactor, UiBuilder &ui, FileTree &tree, FileTree::Node &node)
{
  std::string name = node.path.filename().string();
  std::string path = node.path.string();

  bool is_dragged = (redactor.file_tree_drag.is_dragging && redactor.file_tree_drag.drag_path == path);
  bool is_drop_target = (redactor.file_tree_drag.is_dragging && redactor.file_tree_drag.drop_target == path);

  ui.BeginColumn();
  ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
  ui.BeginRow();
    ui.SetID(path);
    ui.SetPointerCursor();
    ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
    ui.SetPadding(5, 2);
    ui.SetAlign(0.0f, 0.5f);

    if (redactor.context_menu.open && redactor.context_menu.target_hash == ui.current->hash) {
      redactor.context_menu.target_path = path;
    }

    if (is_drop_target) {
      ui.SetColor(0x2B4E7EFF); // Drop target highlight
    } else if (is_dragged) {
      ui.SetColor(0x555555AA);
    } else if (ui.IsHovered()) {
      ui.SetColor(0x444444FF);
    }

    if (ui.IsHovered() && redactor.file_tree_drag.is_dragging && redactor.file_tree_drag.drag_path != path) {
      if (node.is_directory) {
        redactor.file_tree_drag.drop_target = path;
      } else {
        redactor.file_tree_drag.drop_target = node.path.parent_path().string();
      }
    }

    const char *icon = node.is_open ? "img.icons.collapse" : "img.icons.expand";
    if (node.is_directory) {
      ui.MediaImage(icon, 16, 0xAAAAAAFF);
    }

    FileIconInfo file_icon = GetFileIcon(name, node.is_directory, node.is_open);
    ui.MediaImage(file_icon.icon_id, 16, file_icon.color);

    ui.BeginRow();
      ui.SetDims(ui.DimPx(6), ui.DimAuto());
    ui.End();

    if (ui.IsClicked()) {
      if (node.is_directory) {
        node.is_open = !node.is_open;
      } else {
        redactor.open_file_que.Send({(U8*)path.data(), path.size()});
      }
    }

    // Drag start detection
    if (ui.IsPressed() && !redactor.file_tree_drag.is_dragging) {
      redactor.file_tree_drag.is_dragging = true;
      redactor.file_tree_drag.drag_path = path;
      redactor.file_tree_drag.drop_target.clear();
    }

    if (node.is_directory) {
      ui.MediaText("font.ui", name, 0xFFFFFFFF);
    } else {
      ui.MediaText("font.ui", name, 0xBBBBBBFF);
    }
  ui.End();
  ui.BeginColumn();
    ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
    ui.SetPadding(15, 0);
    if (node.is_open) {
      for (auto *child = tree.GetChild(node); child; child = tree.GetSibling(*child)) {
        PutFileTree(redactor, ui, tree, *child);
      }
    }
  ui.End();
  ui.End();
}

void PutTitleBar(Redactor &redactor, UiBuilder &ui)
{
      ui.BeginRow();
        ui.SetID("titlebar");
        // HACK!!
        redactor.titlebar_hash = ui.current->hash;
        Rgba border_c = redactor.hl.GetOr(redactor.hl.Map("editor.gutter.border"), {0x444444FF}).color;
        ui.SetBorder(0, border_c, 0, 0);
        ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
        ui.SetAlign(0.0f, 0.5f);
        ui.BeginRow();
          ui.SetPadding(0, 0);
          ui.BeginRow();
            ui.SetPadding(10, 0);
            ui.SetAlign(0.0f, 0.5f);
            ui.BeginRow();
              ui.SetPadding(5, 5);
              ui.MediaImage("img.logo", 24);
            ui.End();
          ui.End();
        ui.End();

        if (PutIconButton(ui, "img.icons.open_empty", 21, "new_empty")) {
          OpenEmptyFile(redactor);
        }
        if (PutIconButton(ui, "img.icons.open_file", 21, "open_file")) {
          redactor.OpenFileDialog();
        }
        if (PutIconButton(ui, "img.icons.open_dir", 21, "open_dir")) {
          OpenFolderDialog(redactor);
        }

        IZ tab_closed=-1;
        {
          TabView tab_view{ui, &redactor.hl};

          IZ i=0;
          for (auto &editor : redactor.editor_controller.editors) {
            std::string title = "<scratch>";
            FileIconInfo icon_info = {"img.icons.open_empty", 0xAAAAAAFF};
            if (editor->is_home) {
              title = "Home";
              icon_info = {"img.logo", 0xFFFFFFFF};
            } else if (editor->is_settings) {
              title = "Settings";
              icon_info = {"img.icons.info", 0xFFFFFFFF};
            } else if (editor->file_target.is_file) {
              title = FS::GetFileName(editor->file_target.filename);
              icon_info = GetFileIcon(title, false, false);
            }
            if (editor->is_dirty) {
              title += "*";
            }

            switch (tab_view.Put(title, i==redactor.editor_controller.selected_editor, icon_info.icon_id, icon_info.color)) {
              case TabView::Action::SELECT:
                redactor.editor_controller.selected_editor = i;
                break;
              case TabView::Action::CLOSE:
                tab_closed=i;
                break;
              default:
                break;
            }
            i++;
          }
        }

        if (tab_closed != -1) {
          CloseTab(redactor, tab_closed);
        }

        const char *SIDEBAR_ICON = redactor.layout.show_sidebar
          ? "img.icons.sidebar.on"
          : "img.icons.sidebar.off";
        if (PutIconButton(ui, SIDEBAR_ICON, 21, "sidebar")) {
          redactor.layout.show_sidebar = !redactor.layout.show_sidebar;
        }
        if (PutIconButton(ui, "img.icons.term", 21, "termbtn")) {
          redactor.layout.show_term = !redactor.layout.show_term;
          redactor.terminal_ui->is_focused = redactor.layout.show_term;
          if (redactor.GetEditor()) {
            redactor.GetEditor()->is_focused = !redactor.layout.show_term;
          }
        }

        ui.BeginRow();
          ui.SetPadding(10, 10);
        ui.End();
        if (PutIconButton(ui, "img.icons.minimize", 21, "minimize")) {
          SDL_MinimizeWindow(redactor.sdl_window);
        }
        if (PutIconButton(ui, "img.icons.maximize", 21, "maximize")) {
          MaximizeOrRestore(redactor.sdl_window);
        }
        if (PutIconButton(ui, "img.icons.close", 21, "close")) {
          redactor.quit = true;
        }
      ui.End();
}

void PutEditorArea(Redactor &redactor, UiBuilder &ui)
{
          ui.BeginScreen();
            ui.SetDims(ui.DimProp(1.0f), ui.DimProp(1.0f));
            ui.BeginRow();
              ui.SetDims(ui.DimProp(1.0f), ui.DimProp(1.0f));
              ui.BeginRow();
                ui.SetID("editor");
                ui.SetDims(ui.DimProp(1.0f), ui.DimProp(1.0f));
                ui.SetColor(redactor.hl.GetOr(redactor.hl.Map("editor.background"), {0x222222FF}).color);
                ui.SetBorder(0, 0, 0, 0x444444FF);
                if (!redactor.GetEditor() || redactor.GetEditor()->is_home) {
                  redactor.home_view.Draw(redactor, ui);
                } else if (redactor.GetEditor()->is_settings) {
                  redactor.settings_view.Draw(redactor, ui);
                }
              ui.End();
              if (redactor.GetEditor() && !redactor.GetEditor()->is_home && !redactor.GetEditor()->is_settings && redactor.minimap.show) {
                ui.BeginColumn();
                  ui.SetID("minimap");
                  ui.SetDims(ui.DimPx(80), ui.DimProp(1.0f));
                  ui.SetColor(redactor.hl.GetOr(redactor.hl.Map("editor.background"), {0x222222FF}).color);
                ui.End();
              }
            ui.End();
            if (redactor.GetEditor() && !redactor.GetEditor()->is_home && !redactor.GetEditor()->is_settings) {
              ui.BeginRow();
                ui.SetDims(ui.DimProp(1.0f), ui.DimProp(1.0f));
                ui.SetPadding(10, 10);
                ui.SetAlign(1.0f, 1.0f);
                ui.BeginRow();
                  ui.SetColor(0x333333FF);
                  ui.SetBorder(0x444444FF);
                  if (redactor.GetEditor()->is_table) {
                    if (Button(ui, "Table View")) {
                      redactor.GetEditor()->ToggleTableView(redactor.res.pack);
                    }
                  }
                  if (PutIconButton(ui, "img.icons.expand", 21, "expand")) {
                    redactor.font_scale += 0.1;
                  }
                  if (PutIconButton(ui, "img.icons.collapse", 21, "collapse")) {
                    redactor.font_scale -= 0.1;
                  }
                  redactor.font_scale = Math::Clamp(redactor.font_scale, 0.25f, 4.0f);
                ui.End();
              ui.End();
            }
          ui.End();

}

void PutTerminalArea(Redactor &redactor, UiBuilder &ui)
{
  if (redactor.layout.show_term) {
    ui.BeginColumn();
      ui.SetBorder(0x444444FF, 0, 0, 0);
      ui.SetDims(ui.DimProp(1.0f), ui.DimPx(redactor.layout.terminal_height));
      
      // Terminal Tab Bar
      ui.BeginRow();
        ui.SetDims(ui.DimProp(1.0f), ui.DimPx(26));
        ui.SetColor(0x1E1E1EFF);
        ui.SetBorder(0, 0, 0x333333FF, 0);
        
        int tab_to_close = -1;
        for (size_t i = 0; i < redactor.terminals.size(); i++) {
          auto &term = redactor.terminals[i];
          bool is_active = (i == redactor.active_terminal_idx);
          std::string title = !term->m_vt.title.empty() ? term->m_vt.title : term->title;
          
          ui.BeginRow();
            ui.SetID((UZ)(0x7E80 + i));
            ui.SetPointerCursor();
            ui.SetPadding(8, 4);
            ui.SetAlign(0, 0.5f);
            if (is_active) {
              ui.SetColor(0x2D2D2DFF);
              ui.SetBorder(0, 0, 0x007ACCFF, 0);
            } else if (ui.IsHovered()) {
              ui.SetColor(0x252526FF);
            }
            
            ui.MediaImage("img.icons.term", 12, is_active ? 0xFFFFFFFF : 0x888888FF);
            ui.BeginRow(); ui.SetDims(ui.DimPx(4), ui.DimAuto()); ui.End();
            ui.MediaText("font.ui", title, is_active ? 0xFFFFFFFF : 0xAAAAAAFF);
            
            if (redactor.terminals.size() > 1) {
              ui.BeginRow(); ui.SetDims(ui.DimPx(6), ui.DimAuto()); ui.End();
              ui.BeginRow();
                ui.SetID((UZ)(0x8E80 + i));
                ui.SetPointerCursor();
                ui.SetPadding(2, 2);
                ui.MediaImage("img.icons.close", 10, ui.IsHovered() ? 0xFFFFFFFF : 0x777777FF);
                if (ui.IsClicked()) {
                  tab_to_close = (int)i;
                }
              ui.End();
            }
            
            if (ui.IsClicked()) {
              redactor.active_terminal_idx = i;
              redactor.terminal_ui = redactor.terminals[i].get();
              redactor.terminal_ui->is_focused = true;
            }
          ui.End();
        }
        
        if (tab_to_close != -1) {
          redactor.CloseTerminal(tab_to_close);
        }
        
        // '+' button to add new terminal tab
        ui.BeginRow();
          ui.SetID("new_term_tab");
          ui.SetPointerCursor();
          ui.SetPadding(6, 4);
          ui.SetAlign(0.5f, 0.5f);
          if (ui.IsHovered()) ui.SetColor(0x333333FF);
          ui.MediaText("font.ui", "+", 0xAAAAAAFF);
          if (ui.IsClicked()) {
            redactor.CreateTerminal();
          }
        ui.End();
        
        // Spacer
        ui.BeginRow();
          ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
        ui.End();
        
        // Close dock button
        ui.BeginRow();
          ui.SetID("close_term_dock");
          ui.SetPointerCursor();
          ui.SetPadding(6, 4);
          ui.SetAlign(0.5f, 0.5f);
          if (ui.IsHovered()) ui.SetColor(0x333333FF);
          ui.MediaImage("img.icons.close", 12, 0x888888FF);
          if (ui.IsClicked()) {
            redactor.layout.show_term = false;
            if (redactor.GetEditor()) redactor.GetEditor()->is_focused = true;
          }
        ui.End();
      ui.End();
      
      // Terminal Body
      ui.BeginRow();
        ui.SetPadding(6, 6);
        ui.SetDims(ui.DimProp(1.0f), ui.DimProp(1.0f));
        ui.BeginRow();
          ui.SetID("term");
          ui.SetDims(ui.DimProp(1.0f), ui.DimProp(1.0f));
        ui.End();
      ui.End();
    ui.End();
  }
}

void PutStatusBar(Redactor &redactor, UiBuilder &ui)
{
          if (redactor.GetEditor() && !redactor.GetEditor()->is_home && !redactor.GetEditor()->is_settings) {
            auto *editor = redactor.GetEditor();
            StatusBar status_bar(ui);

            // Dirty status
            if (editor->is_dirty) {
              status_bar.Add("● Unsaved");
            } else {
              status_bar.Add("Saved");
            }

            // Line Endings
            switch (editor->doc_info.line_ending) {
            case DocLineEndings::CR: status_bar.Add("CR"); break;
            case DocLineEndings::CRLF: status_bar.Add("CRLF"); break;
            case DocLineEndings::LF: status_bar.Add("LF"); break;
            case DocLineEndings::UNKNOWN: status_bar.Add("UNK"); break;
            }

            // Indentation
            switch (editor->doc_info.indent_style) {
            case DocIndentStyle::TABS:
              status_bar.Add("Tabs");
              break;
            case DocIndentStyle::SPACES:
              status_bar.Add(TempStringBuf::Fmt("Spaces: %u", editor->doc_info.indent_size));
              break;
            case DocIndentStyle::UNKNOWN:
              status_bar.Add("Unknown Indent");
              break;
            }

            // Cursor & Selection Info
            char sel_buf[64] = "";
            if (editor->cursor_a.line != editor->cursor_b.line || editor->cursor_a.column != editor->cursor_b.column) {
              BufferRange range = editor->buffer.NormalizeRange({editor->cursor_b, editor->cursor_a});
              if (range.from.line == range.to.line) {
                snprintf(sel_buf, sizeof(sel_buf), " (%d sel)", range.to.column - range.from.column);
              } else {
                snprintf(sel_buf, sizeof(sel_buf), " (%d lines sel)", range.to.line - range.from.line + 1);
              }
            }

            // Diagnostics Summary
            if (auto *lsp = editor->GetLSP(); lsp && !lsp->diagnostics.empty()) {
              int error_count = 0;
              int warning_count = 0;
              for (const auto &diag : lsp->diagnostics) {
                if (diag.severity == 1) error_count++;
                else if (diag.severity == 2) warning_count++;
              }
              if (error_count > 0 || warning_count > 0) {
                std::string diag_str;
                if (error_count > 0) diag_str += TempStringBuf::Fmt("✕ %d ", error_count).c_str();
                if (warning_count > 0) diag_str += TempStringBuf::Fmt("⚠ %d", warning_count).c_str();
                status_bar.Add(diag_str);
              }
            }

            status_bar.Add(TempStringBuf::Fmt("Ln %u/%u, Col %u%s",
              (unsigned)(editor->cursor_a.line + 1),
              (unsigned)editor->buffer.line_count,
              (unsigned)(editor->cursor_a.column + 1),
              sel_buf));
          }
}

void PutCompletions(Redactor &redactor, UiBuilder &ui)
{
    if (auto *ed = redactor.GetEditor()) {
      auto completions = ed->GetCompletions();
      if (completions.size() > 0) {
        Rect cursor_rect = ed->GetCursorRect(redactor.res.pack);
        int selected = ed->completion_selected;
        ui.BeginScreen();
          ui.SetDims(ui.DimProp(1), ui.DimProp(1));
          ui.SetPadding(cursor_rect.x / redactor.scale, (cursor_rect.y + cursor_rect.h) / redactor.scale);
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

      // Hover Tooltip (Diagnostics & LSP Hover)
      std::string hover_text;
      if (ed->GetLSP()) {
        for (const auto &diag : ed->GetLSP()->diagnostics) {
          if ((UZ)ed->cursor_a.line >= diag.line_start && (UZ)ed->cursor_a.line <= diag.line_end) {
            std::string prefix = (diag.severity == 1) ? "[Error] " : (diag.severity == 2 ? "[Warning] " : "[Info] ");
            if (!hover_text.empty()) hover_text += "\n";
            hover_text += prefix + diag.msg;
          }
        }
      }
      if (ed->show_hover && ed->GetLSP() && ed->GetLSP()->hover.has_value() && ed->GetLSP()->hover->available) {
        if (!hover_text.empty()) hover_text += "\n---\n";
        hover_text += ed->GetLSP()->hover->text;
      }
      if (!hover_text.empty() && ed->show_hover) {
        Rect cursor_rect = ed->GetCursorRect(redactor.res.pack);
        int win_w = 1280, win_h = 720;
        SDL_GetWindowSize(redactor.sdl_window, &win_w, &win_h);
        float pad_x = cursor_rect.x / redactor.scale;
        float pad_y = (cursor_rect.y + cursor_rect.h + 4) / redactor.scale;
        float max_x = ((float)win_w / redactor.scale) - 320.0f;
        if (pad_x > max_x && max_x > 10.0f) {
          pad_x = max_x;
        }
        if (pad_x < 10.0f) {
          pad_x = 10.0f;
        }
        if (pad_y > ((float)win_h / redactor.scale) - 150.0f) {
          pad_y = std::max(10.0f, (cursor_rect.y - 120.0f) / redactor.scale);
        }
        ui.BeginScreen();
          ui.SetDims(ui.DimProp(1), ui.DimProp(1));
          ui.SetPadding(pad_x, pad_y);
          ui.BeginColumn();
            ui.SetBorder(0x556688FF);
            ui.SetColor(0x1E222AEE);
            ui.SetPadding(8, 6);
            ui.MediaText("font.code", hover_text, 0xEEEEEEFF);
          ui.End();
        ui.End();
      }

      // Signature Help Tooltip (textDocument/signatureHelp)
      if (ed->show_signature_help && ed->GetLSP() && ed->GetLSP()->signature_help.has_value() && ed->GetLSP()->signature_help->available) {
        const auto &sig_help = *ed->GetLSP()->signature_help;
        if (!sig_help.signatures.empty()) {
          int sig_idx = sig_help.active_signature;
          if (sig_idx < 0 || sig_idx >= (int)sig_help.signatures.size()) sig_idx = 0;
          const auto &active_sig = sig_help.signatures[sig_idx];

          int param_idx = active_sig.active_parameter >= 0 ? active_sig.active_parameter : sig_help.active_parameter;
          std::string active_param_doc;
          if (param_idx >= 0 && param_idx < (int)active_sig.parameters.size()) {
            active_param_doc = active_sig.parameters[param_idx].documentation;
          }

          Rect cursor_rect = ed->GetCursorRect(redactor.res.pack);
          int win_w = 1280, win_h = 720;
          SDL_GetWindowSize(redactor.sdl_window, &win_w, &win_h);
          float pad_x = cursor_rect.x / redactor.scale;
          float pad_y = (cursor_rect.y - 45.0f) / redactor.scale; // Render above cursor line
          if (pad_y < 10.0f) {
            pad_y = (cursor_rect.y + cursor_rect.h + 4) / redactor.scale; // fallback below
          }
          float max_x = ((float)win_w / redactor.scale) - 360.0f;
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

void PutContextMenu(Redactor &redactor, UiBuilder &ui)
{
    if (redactor.context_menu.open) {
      ui.BeginScreen();
        ui.SetDims(ui.DimProp(1), ui.DimProp(1));
        ui.SetPadding(redactor.context_menu.pos.x/redactor.scale, redactor.context_menu.pos.y/redactor.scale);
        {
          ContextMenu context_menu(ui);
          if (!redactor.context_menu.target_path.empty()) {
            bool is_root = false;
            if (redactor.file_tree.has_value() && redactor.file_tree->GetRoot()) {
              if (redactor.context_menu.target_path == redactor.file_tree->GetRoot()->path.string()) {
                is_root = true;
              }
            }

            if (!is_root) {
              if (context_menu.AddButton("Copy")) {
                redactor.file_ops.clipboard_path = redactor.context_menu.target_path;
              }
            }
            if (!redactor.file_ops.clipboard_path.empty()) {
              if (context_menu.AddButton("Paste")) {
                std::string target_dir = redactor.context_menu.target_path;
                if (!FS::IsDir(target_dir)) {
                  target_dir = std::filesystem::path(target_dir).parent_path().string();
                }
                std::string filename = FS::GetFileName(redactor.file_ops.clipboard_path);
                std::string dest = target_dir + "/" + filename;
                if (!std::filesystem::exists(dest)) {
                  std::error_code ec;
                  std::filesystem::copy(redactor.file_ops.clipboard_path, dest, ec);
                  if (redactor.file_tree.has_value()) {
                    redactor.file_tree->Refresh();
                  }
                }
              }
            }
            if (!is_root) {
              if (context_menu.AddButton("Rename")) {
                redactor.file_ops.rename_open = true;
                redactor.file_ops.rename_target = redactor.context_menu.target_path;
                redactor.file_ops.rename_input.buf = FS::GetFileName(redactor.file_ops.rename_target); redactor.file_ops.rename_input.cursor = redactor.file_ops.rename_input.buf.size();
                redactor.file_ops.rename_input.focused = true;
              }
              if (context_menu.AddButton("Remove")) {
                redactor.file_ops.remove_open = true;
                redactor.file_ops.remove_target = redactor.context_menu.target_path;
              }
            }
            if (context_menu.AddButton("Create File")) {
              redactor.file_ops.create_open = true;
              std::string target_dir = redactor.context_menu.target_path;
              if (!FS::IsDir(target_dir)) {
                target_dir = std::filesystem::path(target_dir).parent_path().string();
              }
              redactor.file_ops.create_target_dir = target_dir;
              redactor.file_ops.create_input.buf.clear(); redactor.file_ops.create_input.cursor = 0;
              redactor.file_ops.create_input.focused = true;
            }
          } else if (redactor.GetEditor()) {
            if (context_menu.AddButton("Save")) {
              SaveFile(redactor);
            }
            if (context_menu.AddButton("Save As")) {
              SaveFileDialog(redactor);
            }
            if (context_menu.AddButton("Close")) {
              CloseTab(redactor, redactor.editor_controller.selected_editor);
            }
          }
        }
      ui.End();
    }

}

void PutPopups(Redactor &redactor, UiBuilder &ui)
{
    if (redactor.unsaved.changes) {
      switch (Popup{
        .icon = PopupIcon::WARNING,
        .title = "Unsaved changes",
        .msg = "Are you sure you want to close without saving?",
        .options = {"Yes", "No"},
      }.Display(ui, redactor.res.pack)) {
      case 0: {
        if (redactor.unsaved.file_index >= 0 && redactor.unsaved.file_index < redactor.editor_controller.editors.size()) {
          auto &ed = redactor.editor_controller.editors[redactor.unsaved.file_index];
          redactor.crash_recovery.ClearBuffer(ed->file_target.filename);
        }
        redactor.editor_controller.CloseTab(redactor.unsaved.file_index);
        redactor.unsaved.file_index=0;
        redactor.unsaved.changes = false;
        break;
      }
      case 1:
        redactor.unsaved.file_index=0;
        redactor.unsaved.changes = false;
        break;
      }
    }

    if (redactor.unsaved.exit) {
      switch (Popup{
        .icon = PopupIcon::WARNING,
        .title = "Unsaved changes",
        .msg = "Are you sure you want to exit without saving?",
        .options = {"Yes", "No"},
      }.Display(ui, redactor.res.pack)) {
      case 0:
        for (auto &ed : redactor.editor_controller.editors) {
          if (ed->is_dirty) {
            redactor.crash_recovery.ClearBuffer(ed->file_target.filename);
          }
        }
        redactor.editor_controller = {};
        redactor.quit = true;
        redactor.unsaved.exit = false;
        break;
      case 1:
        redactor.quit = false;
        redactor.unsaved.exit = false;
        break;
      }
    }

    if (redactor.error_view.errors.size()) {
      ErrorPopup &first = redactor.error_view.errors[0];
      switch (Popup{
        .icon = PopupIcon::WARNING,
        .title = first.title,
        .msg = first.msg,
        .options = {"OK"},
      }.Display(ui, redactor.res.pack)) {
      case 0:
        redactor.error_view.errors.erase(redactor.error_view.errors.begin());
        break;
      }
    }

    if (redactor.file_ops.remove_open) {
      switch (Popup{
        .icon = PopupIcon::WARNING,
        .title = "Delete File",
        .msg = "Are you sure you want to delete " + FS::GetFileName(redactor.file_ops.remove_target) + "?",
        .options = {"Yes", "No"},
      }.Display(ui, redactor.res.pack)) {
      case 0:
        {
          std::error_code ec;
          std::filesystem::remove_all(redactor.file_ops.remove_target, ec);
          if (redactor.file_tree.has_value()) redactor.file_tree->Refresh();
          redactor.file_ops.remove_open = false;
        }
        break;
      case 1:
        redactor.file_ops.remove_open = false;
        break;
      }
    }

    if (redactor.file_ops.rename_open) {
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
            redactor.file_ops.rename_input.Render(ui, "New name...", true);
          ui.End();
        ui.End();
      ui.End();
    }

    if (redactor.file_ops.create_open) {
      ui.BeginScreen();
        ui.SetDims(ui.DimProp(1), ui.DimProp(1));
        ui.SetAlign(0.5f, 0.5f);
        ui.BeginColumn();
          ui.SetBorder(0x555555FF);
          ui.SetColor(0x222222EE);
          ui.SetPadding(20, 20);
          ui.BeginRow();
            ui.MediaText("font.ui", "Create File in " + FS::GetFileName(redactor.file_ops.create_target_dir) + ":", 0xFFFFFFFF);
          ui.End();
          ui.BeginRow();
            ui.SetColor(0x111111FF);
            ui.SetBorder(0x555555FF);
            ui.SetPadding(5, 5);
            ui.SetDims(ui.DimPx(300), ui.DimAuto());
            redactor.file_ops.create_input.Render(ui, "File or folder name...", true);
          ui.End();
        ui.End();
      ui.End();
    }

    if (redactor.search.show) {
      int window_w, window_h;
      SDL_GetWindowSize(redactor.sdl_window, &window_w, &window_h);

      ui.BeginScreen();
        ui.SetDims(ui.DimProp(1), ui.DimProp(1));
        ui.SetPadding((window_w / redactor.scale) - 480, 10);
        ui.BeginColumn();
          ui.SetBorder(0x555555FF);
          ui.SetColor(0x222222EE);
          ui.SetPadding(8, 6);

          // Find Row
          ui.BeginRow();
            // Toggle Replace mode
            ui.BeginRow();
              ui.SetID("toggle_replace_mode");
              ui.SetColor(redactor.search.replace_mode ? 0x556688FF : 0x333333FF);
              ui.SetBorder(0x444444FF);
              ui.SetPointerCursor();
              ui.SetPadding(6, 2);
              ui.MediaText("font.ui", redactor.search.replace_mode ? "v" : ">", 0xFFFFFFFF);
              if (ui.IsClicked()) {
                redactor.search.replace_mode = !redactor.search.replace_mode;
              }
            ui.End();
            ui.InsertGap(6, 6);

            ui.MediaText("font.ui", "Find:", 0xAAAAAAFF);
            ui.InsertGap(6, 6);
            redactor.search.buf.Render(ui, "Search...", false);
            ui.InsertGap(8, 8);

            // Match count
            if (!redactor.search.matches.empty()) {
              ui.MediaText("font.ui", TempStringBuf::Fmt("[%d/%d]", (int)redactor.search.match_index + 1, (int)redactor.search.matches.size()), 0x88FF88FF);
            } else if (!redactor.search.buf.buf.empty()) {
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
                redactor.SearchPrevMatch();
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
                redactor.SearchNextMatch();
              }
            ui.End();
            ui.InsertGap(6, 6);

            // Case sensitivity toggle button
            ui.BeginRow();
              ui.SetID("search_match_case");
              ui.SetColor(redactor.search.match_case ? 0x4466AAFF : 0x333333FF);
              ui.SetBorder(0x444444FF);
              ui.SetPointerCursor();
              ui.SetPadding(6, 2);
              ui.MediaText("font.ui", "Aa", redactor.search.match_case ? 0xFFFFFFFF : 0x888888FF);
              if (ui.IsClicked()) {
                redactor.search.match_case = !redactor.search.match_case;
                redactor.UpdateSearchMatches();
              }
            ui.End();
            ui.InsertGap(6, 6);

            // Close button
            ui.BeginRow();
              ui.SetID("search_close");
              ui.SetColor(0x3A3A3AFF);
              ui.SetBorder(0x444444FF);
              ui.SetPointerCursor();
              ui.SetPadding(6, 2);
              ui.MediaText("font.ui", "X", 0xCCCCCCFF);
              if (ui.IsClicked()) {
                redactor.search.show = false;
                redactor.search.buf.focused = false;
                redactor.search.replace_buf.focused = false;
              }
            ui.End();
          ui.End();

          // Replace Row (when replace_mode is active)
          if (redactor.search.replace_mode) {
            ui.InsertGap(4, 4);
            ui.BeginRow();
              ui.InsertGap(20, 20);
              ui.MediaText("font.ui", "Replace:", 0xAAAAAAFF);
              ui.InsertGap(6, 6);
              redactor.search.replace_buf.Render(ui, "Replace with...", false);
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
                  redactor.ReplaceCurrentMatch();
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
                  redactor.ReplaceAllMatches();
                }
              ui.End();
            ui.End();
          }

        ui.End();
      ui.End();
    }

}

void PutActionMenu(Redactor &redactor, UiBuilder &ui)
{
  if (redactor.action_menu.open) {
    std::string query = redactor.action_menu.search.buf;
    for (auto &c : query) c = std::tolower(c);

    auto fuzzy_match = [](std::string_view query, std::string_view text) -> bool {
      if (query.empty()) return true;
      size_t i = 0;
      for (char c : text) {
        if (std::tolower(c) == query[i]) {
          i++;
          if (i == query.size()) return true;
        }
      }
      return false;
    };

    struct ActionItem {
      std::string_view label;
      std::function<void()> cb;
    };

    std::vector<ActionItem> all_actions;
    all_actions.push_back({"New File (Ctrl+N)", [&redactor]() { OpenFile(redactor, ""); }});
    all_actions.push_back({"Open File... (Ctrl+O)", [&redactor]() { redactor.OpenFileDialog(); }});
    all_actions.push_back({"Open Folder...", [&redactor]() { OpenFolderDialog(redactor); }});
    all_actions.push_back({"Open Home View", [&redactor]() { redactor.editor_controller.OpenHome(*redactor.lsp_service, redactor.hl); }});
    all_actions.push_back({"Open Settings", [&redactor]() { redactor.editor_controller.OpenSettings(*redactor.lsp_service, redactor.hl); }});
    all_actions.push_back({"Open File (Built-in Picker)...", [&redactor]() { redactor.OpenFilePicker(FilePickerMode::OPEN_FILE); }});
    all_actions.push_back({"Open Folder (Built-in Picker)...", [&redactor]() { redactor.OpenFilePicker(FilePickerMode::OPEN_FOLDER); }});
    all_actions.push_back({"Save File (Ctrl+S)", [&redactor]() { SaveFile(redactor); }});
    all_actions.push_back({"Save As...", [&redactor]() { SaveFileDialog(redactor); }});
    all_actions.push_back({"View File Diff (Changes vs Disk)", [&redactor]() {
      auto *editor = redactor.GetEditor();
      if (editor && editor->file_target.is_file && !editor->file_target.filename.empty()) {
        auto disk_content = FS::ReadRawFileString(editor->file_target.filename);
        if (disk_content.has_value()) {
          std::string current_content = editor->buffer.GetRange(editor->buffer.GetWholeRange());
          std::string diff_str = DiffComputeUnified(*disk_content, current_content,
            editor->file_target.filename + " (disk)",
            editor->file_target.filename + " (working)");
          if (diff_str.empty()) {
            redactor.error_view.Error("Diff", "No differences found between buffer and disk file.");
          } else {
            try {
              auto diff = DiffParse(diff_str);
              auto [buf, ds] = DiffVisualize(diff);
              auto diff_editor = std::make_unique<Editor>(*redactor.lsp_service, redactor.hl, redactor.res.pack, redactor.ext_registry);
              diff_editor->is_diff = true;
              diff_editor->buffer = std::move(buf);
              diff_editor->diff_segments = ds;
              diff_editor->file_target.is_file = true;
              diff_editor->file_target.filename = editor->file_target.filename + ".diff";
              diff_editor->is_dirty = false;
              diff_editor->Focus();
              redactor.editor_controller.editors.push_back(std::move(diff_editor));
              redactor.editor_controller.selected_editor = redactor.editor_controller.editors.size() - 1;
            } catch (const std::exception &e) {
              redactor.error_view.Error("Diff Error", e.what());
            }
          }
        }
      }
    }});
    all_actions.push_back({"Git: Open Source Control Sidebar", [&redactor]() {
      redactor.layout.show_sidebar = true;
      redactor.sidebar_view = SidebarViewKind::GIT;
    }});
    all_actions.push_back({"Git: Stage All Changes", [&redactor]() {
      std::string search_dir = ".";
      if (redactor.file_tree.has_value() && redactor.file_tree->GetRoot()) {
        search_dir = redactor.file_tree->GetRoot()->path.string();
      }
      auto repo = GitService::DetectRepo(search_dir);
      if (repo.has_value()) {
        GitService::StageAll(*repo);
        redactor.git.info = GitService::GetRepoInfo(*repo);
      }
    }});
    all_actions.push_back({"Find in File (Ctrl+F)", [&redactor]() {
      redactor.search.show = true;
      redactor.search.buf.buf.clear(); redactor.search.buf.cursor = 0;
      redactor.search.buf.focused = true;
      redactor.search.matches.clear();
      redactor.search.match_index = 0;
    }});
    all_actions.push_back({"LSP: Show Hover Information (Ctrl+I)", [&redactor]() {
      if (auto *ed = redactor.GetEditor()) {
        ed->RequestHover();
      }
    }});
    all_actions.push_back({"LSP: Trigger Parameter Hints / Signature Help (Ctrl+Shift+Space)", [&redactor]() {
      if (auto *ed = redactor.GetEditor()) {
        ed->RequestSignatureHelp();
      }
    }});
    all_actions.push_back({"LSP: Go to Definition (F12)", [&redactor]() {
      if (auto *ed = redactor.GetEditor()) {
        ed->RequestDefinition();
      }
    }});
    all_actions.push_back({"LSP: Find All References (Shift+F12)", [&redactor]() {
      if (auto *ed = redactor.GetEditor()) {
        ed->RequestReferences();
      }
    }});
    all_actions.push_back({"LSP: Rename Symbol (F2)", [&redactor]() {
      if (auto *ed = redactor.GetEditor()) {
        redactor.lsp_rename.open = true;
        std::string word = ed->GetWordAtCursor();
        redactor.lsp_rename.new_name_input.buf = word;
        redactor.lsp_rename.new_name_input.cursor = word.size();
        redactor.lsp_rename.new_name_input.focused = true;
      }
    }});
    all_actions.push_back({"LSP: Quick Fix / Code Actions (Ctrl+.)", [&redactor]() {
      if (auto *ed = redactor.GetEditor()) {
        ed->RequestCodeActions();
      }
    }});
    all_actions.push_back({"LSP: Format Document (Shift+Alt+F)", [&redactor]() {
      if (auto *ed = redactor.GetEditor()) {
        ed->RequestFormatting();
      }
    }});
    all_actions.push_back({"Search in Files (Ctrl+Shift+F)", [&redactor]() {
      redactor.layout.show_sidebar = true;
      redactor.sidebar_view = SidebarViewKind::SEARCH;
      redactor.search_view.input_focused = true;
      redactor.search_view.path_focused = false;
      if (redactor.search_view.path.empty() && redactor.file_tree.has_value() && redactor.file_tree->GetRoot()) {
        redactor.search_view.path = redactor.file_tree->GetRoot()->path.string();
      }
    }});
    all_actions.push_back({"Toggle Minimap (Ctrl+M)", [&redactor]() { redactor.minimap.show = !redactor.minimap.show; }});
    all_actions.push_back({"Claude: Reconnect IDE Bridge", [&redactor]() {
      redactor.claude_bridge.Stop();
      std::string ws_dir = ".";
      if (redactor.file_tree.has_value() && redactor.file_tree->GetRoot()) {
        ws_dir = redactor.file_tree->GetRoot()->path.string();
      }
      redactor.claude_bridge.Start(ws_dir);
    }});
    all_actions.push_back({"Claude: Send Selection to Claude (Ctrl+Alt+K)", [&redactor]() {
      ClaudeSelectionInfo sel = GetClaudeSelectionInfo(redactor);
      if (sel.has_file) {
        redactor.claude_bridge.NotifyAtMentioned(sel.file, sel.start_line, sel.end_line, sel.text);
      }
    }});
    all_actions.push_back({"LLM: Toggle Inline Completion", [&redactor]() {
      redactor.config.llm.enabled = !redactor.config.llm.enabled;
      if (!redactor.config.llm.enabled) {
        auto *editor = redactor.GetEditor();
        if (editor) editor->ClearGhostText();
      }
    }});
    all_actions.push_back({"LLM: Trigger Completion Now (Ctrl+Space)", [&redactor]() {
      auto *editor = redactor.GetEditor();
      if (editor) {
        editor->ghost_pending = true;
        editor->last_edit_time = 0;
      }
    }});
    all_actions.push_back({"Toggle Word Wrap", [&redactor]() {
      auto *editor = redactor.GetEditor();
      if (editor) {
        editor->word_wrap = !editor->word_wrap;
        editor->target_scroll_x = 0;
        editor->view.scroll_x = 0;
        editor->target_scroll = 0;
        editor->view.scroll = 0;
      }
    }});
    all_actions.push_back({"Toggle Terminal", [&redactor]() { redactor.layout.show_term = !redactor.layout.show_term; }});
    all_actions.push_back({"Toggle Sidebar", [&redactor]() { redactor.layout.show_sidebar = !redactor.layout.show_sidebar; }});
    all_actions.push_back({"Close Tab (Ctrl+W)", [&redactor]() { CloseTab(redactor, redactor.editor_controller.selected_editor); }});
    all_actions.push_back({"Exit Redactor (Ctrl+Q)", [&redactor]() {
      if (redactor.editor_controller.IsDirty()) {
        redactor.unsaved.exit = true;
      } else {
        redactor.quit = true;
      }
    }});

    std::vector<ActionItem> matching_actions;
    for (const auto &act : all_actions) {
      if (fuzzy_match(query, act.label)) {
        matching_actions.push_back(act);
      }
    }

    int win_w, win_h;
    SDL_GetWindowSize(redactor.sdl_window, &win_w, &win_h);
    F32 viewport_h = (redactor.scale > 0.0f) ? ((F32)win_h / redactor.scale) : (F32)win_h;
    F32 max_allowed_h = viewport_h * 0.80f;

    const F32 row_h = 38.0f;
    size_t row_count = 1 + (matching_actions.empty() ? 1 : matching_actions.size());
    F32 content_h = (F32)row_count * row_h;
    F32 menu_w = 450.0f;
    F32 menu_h = Math::Min(content_h, max_allowed_h);
    if (menu_h < row_h) menu_h = row_h;

    ActionMenu action_menu(ui, menu_w, menu_h);
    bool exec_trigger = redactor.action_menu.execute;
    redactor.action_menu.execute = false;
    bool any_hovered = false;

    redactor.action_menu.search.Render(ui, "> Search actions...", true);

    if (matching_actions.empty()) {
      ui.BeginRow();
      ui.SetID("action_menu_no_matches");
      ui.SetPadding(10, 10);
      ui.SetDims(ui.DimProp(1), ui.DimAuto());
      ui.MediaText("font.ui", "No matching actions", 0x888888FF);
      ui.End();
    } else {
      IZ item_idx = 0;
      for (auto &act : matching_actions) {
        bool is_sel = (item_idx == redactor.action_menu.selected);
        if (action_menu.PutAction(act.label, act.cb, is_sel, exec_trigger)) {
          any_hovered = true;
        }
        item_idx++;
      }
    }

    IZ count = (IZ)matching_actions.size();
    if (redactor.action_menu.selected >= count) {
      redactor.action_menu.selected = count > 0 ? count - 1 : 0;
    }

    redactor.action_menu.open = action_menu.open;
    redactor.action_menu.hovered = any_hovered;
    redactor.action_menu.item_count = count;
  }

  if (redactor.file_tree_drag.is_dragging && !redactor.file_tree_drag.drag_path.empty()) {
      ui.BeginRow();
        ui.SetID("dnd_overlay");
        ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
        ui.SetPadding(8, 4);
        ui.SetColor(0x224466DD);
        ui.SetBorder(0x4488FFCC);
        std::string drag_label = "Moving: " + FS::GetFileName(redactor.file_tree_drag.drag_path);
        if (!redactor.file_tree_drag.drop_target.empty()) {
          drag_label += " -> " + FS::GetFileName(redactor.file_tree_drag.drop_target);
        }
        ui.MediaText("font.ui", drag_label, 0xFFFFFFFF);
      ui.End();
    }

    redactor.DisplayFilePicker(ui);
}

void PutFileSwitcher(Redactor &redactor, UiBuilder &ui)
{
  if (redactor.file_switcher.open) {
    std::string query = redactor.file_switcher.search.buf;
    for (auto &c : query) c = std::tolower(c);

    auto fuzzy_match = [](std::string_view query, std::string_view text) -> bool {
      if (query.empty()) return true;
      size_t i = 0;
      for (char c : text) {
        if (std::tolower(c) == query[i]) {
          i++;
          if (i == query.size()) return true;
        }
      }
      return false;
    };

    std::string root_prefix = "";
    if (redactor.file_tree.has_value()) {
      root_prefix = redactor.file_tree->root_path;
      if (!root_prefix.empty() && root_prefix.back() != '/' && root_prefix.back() != '\\') {
        root_prefix += "/";
      }
    }

    struct SwitcherItem {
      std::string full_path;
      std::string display_name;
    };

    std::vector<SwitcherItem> matching_files;
    for (const auto &full_path : redactor.file_switcher.indexed_files) {
      std::string rel_path = full_path;
      if (!root_prefix.empty() && rel_path.rfind(root_prefix, 0) == 0) {
        rel_path = rel_path.substr(root_prefix.size());
      }
      if (fuzzy_match(query, rel_path)) {
        matching_files.push_back({ full_path, rel_path });
        if (matching_files.size() >= 50) break;
      }
    }

    int win_w = 1280, win_h = 720;
    if (redactor.sdl_window) {
      SDL_GetWindowSize(redactor.sdl_window, &win_w, &win_h);
    }
    F32 max_allowed_h = (F32)(win_h / redactor.scale) * 0.70f;
    const F32 row_h = 38.0f;
    size_t row_count = 1 + (matching_files.empty() ? 1 : matching_files.size());
    F32 content_h = (F32)row_count * row_h;
    F32 menu_w = 550.0f;
    F32 menu_h = Math::Min(content_h, max_allowed_h);
    if (menu_h < row_h) menu_h = row_h;

    ActionMenu file_menu(ui, menu_w, menu_h);
    bool exec_trigger = redactor.file_switcher.execute;
    redactor.file_switcher.execute = false;
    bool any_hovered = false;

    redactor.file_switcher.search.Render(ui, "Search files by name (Ctrl+P)...", true);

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
        bool is_sel = (item_idx == redactor.file_switcher.selected);
        std::string target_path = item.full_path;
        if (file_menu.PutAction(item.display_name, [&redactor, target_path]() {
          OpenFile(redactor, target_path);
        }, is_sel, exec_trigger)) {
          any_hovered = true;
        }
        item_idx++;
      }
    }

    IZ count = (IZ)matching_files.size();
    if (redactor.file_switcher.selected >= count) {
      redactor.file_switcher.selected = count > 0 ? count - 1 : 0;
    }

    redactor.file_switcher.open = file_menu.open;
    redactor.file_switcher.hovered = any_hovered;
    redactor.file_switcher.item_count = count;
  }
}

void PutLspModals(Redactor &redactor, UiBuilder &ui)
{
  if (redactor.lsp_rename.open) {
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
          redactor.lsp_rename.new_name_input.Render(ui, "New symbol name...", true);
        ui.End();
      ui.End();
    ui.End();
  }

  if (redactor.lsp_code_actions.open && !redactor.lsp_code_actions.actions.empty()) {
    auto *ed = redactor.GetEditor();
    Rect cursor_rect = ed ? ed->GetCursorRect(redactor.res.pack) : Rect{0, 0, 0, 0};
    int win_w = 1280, win_h = 720;
    if (redactor.sdl_window) {
      SDL_GetWindowSize(redactor.sdl_window, &win_w, &win_h);
    }
    float pad_x = cursor_rect.x / redactor.scale;
    float pad_y = (cursor_rect.y + cursor_rect.h + 4) / redactor.scale;
    if (pad_x > ((float)win_w / redactor.scale) - 340.0f) {
      pad_x = std::max(10.0f, ((float)win_w / redactor.scale) - 340.0f);
    }
    if (pad_y > ((float)win_h / redactor.scale) - 200.0f) {
      pad_y = std::max(10.0f, (cursor_rect.y - 150.0f) / redactor.scale);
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
        for (auto &action : redactor.lsp_code_actions.actions) {
          ui.BeginRow();
            ui.SetID(TempStringBuf::Fmt("code_action_%d", i));
            ui.SetInteractive(true);
            ui.SetPointerCursor();
            ui.SetPadding(4, 3);
            if (i == redactor.lsp_code_actions.selected || ui.IsHovered()) {
              ui.SetColor(0x334466FF);
            }
            if (ui.IsClicked()) {
              if (action.edit.has_value()) {
                redactor.ApplyWorkspaceEdit(*action.edit);
              }
              redactor.lsp_code_actions.open = false;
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

