#include "Redactor_Views.hpp"
#include "md4c.h"


struct MdRenderState {
  UiBuilder *ui;
  bool in_code_block = false;
  bool in_inline_code = false;
  bool in_bold = false;
  bool in_italic = false;
  bool first_element_in_row = true;
};

static int md_enter_block(MD_BLOCKTYPE type, void* detail, void* userdata) {
  MdRenderState *state = (MdRenderState*)userdata;
  if (type == MD_BLOCK_CODE) {
    state->in_code_block = true;
    state->ui->BeginColumn();
    state->ui->SetColor(0x333333EE);
    state->ui->SetPadding(4, 4);
    state->ui->SetBorder(0x555555EE);
    state->ui->SetPadding(4, 4);
  } else if (type == MD_BLOCK_P) {
    state->ui->BeginRow();
    state->ui->SetPadding(4, 4);
    state->first_element_in_row = true;
  } else if (type == MD_BLOCK_LI) {
    state->ui->BeginRow();
    state->ui->SetPadding(8, 4);
    state->ui->MediaText("font.ui", "- ", 0xCCCCCCFF);
    state->first_element_in_row = true;
  }
  return 0;
}

static int md_leave_block(MD_BLOCKTYPE type, void* detail, void* userdata) {
  MdRenderState *state = (MdRenderState*)userdata;
  if (type == MD_BLOCK_CODE) {
    state->in_code_block = false;
    state->ui->End(); // Column
  } else if (type == MD_BLOCK_P || type == MD_BLOCK_LI) {
    state->ui->End(); // Row
  }
  return 0;
}

static int md_enter_span(MD_SPANTYPE type, void* detail, void* userdata) {
  MdRenderState *state = (MdRenderState*)userdata;
  if (type == MD_SPAN_CODE) state->in_inline_code = true;
  if (type == MD_SPAN_STRONG) state->in_bold = true;
  if (type == MD_SPAN_EM) state->in_italic = true;
  return 0;
}

static int md_leave_span(MD_SPANTYPE type, void* detail, void* userdata) {
  MdRenderState *state = (MdRenderState*)userdata;
  if (type == MD_SPAN_CODE) state->in_inline_code = false;
  if (type == MD_SPAN_STRONG) state->in_bold = false;
  if (type == MD_SPAN_EM) state->in_italic = false;
  return 0;
}

static int md_text(MD_TEXTTYPE type, const MD_CHAR* text, MD_SIZE size, void* userdata) {
  MdRenderState *state = (MdRenderState*)userdata;
  std::string chunk(text, size);
  if (chunk.empty()) return 0;
  
  if (state->in_code_block || state->in_inline_code) {
    state->ui->MediaText("font.code", chunk, 0x88CCFFFF);
  } else {
    // Normal text
    Rgba color = 0xEEEEEEFF;
    if (state->in_bold) color = 0xFFFFFFFF;
    if (state->in_italic) color = 0xCCCCCCFF;
    
    state->ui->MediaText("font.ui", chunk, color);
  }
  state->first_element_in_row = false;
  return 0;
}

static void RenderMarkdown(UiBuilder &ui, const std::string &md_text) {
  MdRenderState state;
  state.ui = &ui;
  
  MD_PARSER parser = {
    0, // abi_version
    MD_FLAG_TABLES | MD_FLAG_STRIKETHROUGH, // flags
    md_enter_block,
    md_leave_block,
    md_enter_span,
    md_leave_span,
    ::md_text,
    nullptr, // debug
    nullptr  // syntax
  };
  
  md_parse(md_text.c_str(), md_text.size(), &parser, &state);
}

#include "FileIcons.hpp"
#include "ContextMenu.hpp"
#include "ActionMenu.hpp"
#include "Popup.hpp"
#include "Terminal/TerminalUI.hpp"
#include "FileTree.hpp"
#include "DockTree.hpp"
#include <filesystem>
#include <string>

// Forward declarations for helper functions (from Redactor.cpp)
static void OpenEmptyFile(Redactor &redactor);
static void OpenFolderDialog(Redactor &redactor);
void MaximizeOrRestore(SDL_Window *window);
bool PutIconButton(UiBuilder &ui, ConstCStr res_id, F32 size, ConstCStr id, bool selected);
static void CloseTab(Redactor &redactor, IZ i);
static void SaveFileDialog(Redactor &redactor);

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

void PutDockNode(Redactor &redactor, UiBuilder &ui, DockNode *node)
{
  if (!node) return;

  if (node->IsLeaf()) {
    std::string leaf_id = "editor_" + std::to_string(node->id);
    ui.BeginRow();
      ui.SetID(leaf_id);
      ui.SetDims(ui.DimProp(1.0f), ui.DimProp(1.0f));
      ui.SetColor(redactor.hl.GetOr(redactor.hl.Map("editor.background"), {0x222222FF}).color);

      if (redactor.dock.active_leaf_id == node->id) {
        node->editor_index = (int)redactor.editor_controller.selected_editor;
      }
      
      int ei = node->editor_index >= 0
        ? node->editor_index
        : (redactor.dock.root.get() == node ? (int)redactor.editor_controller.selected_editor : -1);
      Editor *editor = redactor.editor_controller.GetEditorAt(ei);
      if (!editor || editor->is_home) {
        redactor.home_view.Draw(redactor, ui);
      } else if (editor->is_settings) {
        redactor.settings_view.Draw(redactor, ui);
      }
    ui.End();
    return;
  }

  if (node->split == DockSplitDirection::HORIZONTAL) {
    ui.BeginRow();
      ui.SetDims(ui.DimProp(1.0f), ui.DimProp(1.0f));

      ui.BeginRow();
        ui.SetDims(ui.DimProp(node->ratio), ui.DimProp(1.0f));
        PutDockNode(redactor, ui, node->first.get());
      ui.End();

      // Divider
      std::string div_id = "divider_" + std::to_string(node->id);
      ui.BeginRow();
        ui.SetID(div_id);
        ui.SetDims(ui.DimPx(4), ui.DimProp(1.0f));
        ui.SetColor(0x444444FF);
      ui.End();

      ui.BeginRow();
        ui.SetDims(ui.DimProp(1.0f - node->ratio), ui.DimProp(1.0f));
        PutDockNode(redactor, ui, node->second.get());
      ui.End();
    ui.End();
  } else if (node->split == DockSplitDirection::VERTICAL) {
    ui.BeginColumn();
      ui.SetDims(ui.DimProp(1.0f), ui.DimProp(1.0f));

      ui.BeginColumn();
        ui.SetDims(ui.DimProp(1.0f), ui.DimProp(node->ratio));
        PutDockNode(redactor, ui, node->first.get());
      ui.End();

      // Divider
      std::string div_id = "divider_" + std::to_string(node->id);
      ui.BeginColumn();
        ui.SetID(div_id);
        ui.SetDims(ui.DimProp(1.0f), ui.DimPx(4));
        ui.SetColor(0x444444FF);
      ui.End();

      ui.BeginColumn();
        ui.SetDims(ui.DimProp(1.0f), ui.DimProp(1.0f - node->ratio));
        PutDockNode(redactor, ui, node->second.get());
      ui.End();
    ui.End();
  }
}

void PutEditorArea(Redactor &redactor, UiBuilder &ui)
{
          ui.BeginScreen();
            ui.SetDims(ui.DimProp(1.0f), ui.DimProp(1.0f));
            ui.BeginRow();
              ui.SetDims(ui.DimProp(1.0f), ui.DimProp(1.0f));
              PutDockNode(redactor, ui, redactor.dock.root.get());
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

            // Vim Mode Badge
            if (editor->vim_mode) {
              if (editor->vim_state.mode == VimMode::COMMAND) {
                status_bar.Add(TempStringBuf::Fmt("%c%s", editor->vim_state.command_prefix, editor->vim_state.command_buffer.c_str()));
              } else {
                status_bar.Add(TempStringBuf::Fmt("-- %s --", editor->vim_state.GetModeString()));
              }
            }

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
              (unsigned)editor->buffer.lines.size(),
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

      // Hover Tooltip (Diagnostics, LSP Hover & DAP Variables)
      std::string hover_text;

      // 1. DAP Debugger variable inspection
      if (redactor.dap.state == DapSessionState::PAUSED) {
        std::string var_name = ed->GetWordAtCursor();
        if (!var_name.empty()) {
          for (const auto &var : redactor.dap.variables) {
            if (var.name == var_name) {
              hover_text = "[Debug] " + var.name + (!var.type.empty() ? (": " + var.type) : "") + " = " + var.value;
              break;
            }
          }
        }
      }

      // 2. LSP Diagnostics
      if (ed->GetLSP()) {
        for (const auto &diag : ed->GetLSP()->diagnostics) {
          if ((UZ)ed->cursor_a.line >= diag.line_start && (UZ)ed->cursor_a.line <= diag.line_end) {
            std::string prefix = (diag.severity == 1) ? "[Error] " : (diag.severity == 2 ? "[Warning] " : "[Info] ");
            if (!hover_text.empty()) hover_text += "\n";
            hover_text += prefix + diag.msg;
          }
        }
      }

      // 3. LSP Hover Documentation
      if (ed->show_hover && ed->GetLSP() && ed->GetLSP()->hover.has_value() && ed->GetLSP()->hover->available) {
        if (!hover_text.empty()) hover_text += "\n---\n";
        hover_text += ed->GetLSP()->hover->text;
      }
      if (!hover_text.empty() && (ed->show_hover || (redactor.dap.state == DapSessionState::PAUSED && ed->is_hovered))) {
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
            RenderMarkdown(ui, hover_text);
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
            // Disabled during Redactor -> RedactorWindow transition
            // if (context_menu.AddButton("Save")) {
            //   SaveFile(redactor);
            // }
            // if (context_menu.AddButton("Save As")) {
            //   SaveFileDialog(redactor);
            // }
            // if (context_menu.AddButton("Close")) {
            //   CloseTab(redactor, redactor.editor_controller.selected_editor);
            // }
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
    CommandContext ctx{redactor};
    auto matching_cmds = redactor.commands.FindMatching(query, ctx);


    int win_w, win_h;
    SDL_GetWindowSize(redactor.sdl_window, &win_w, &win_h);
    F32 viewport_h = (redactor.scale > 0.0f) ? ((F32)win_h / redactor.scale) : (F32)win_h;
    F32 max_allowed_h = viewport_h * 0.80f;

    const F32 row_h = 38.0f;
    size_t row_count = 1 + (matching_cmds.empty() ? 1 : matching_cmds.size());
    F32 content_h = (F32)row_count * row_h;
    F32 menu_w = 480.0f;
    F32 menu_h = Math::Min(content_h, max_allowed_h);
    if (menu_h < row_h) menu_h = row_h;

    ActionMenu action_menu(ui, menu_w, menu_h);
    bool exec_trigger = redactor.action_menu.execute;
    redactor.action_menu.execute = false;
    bool any_hovered = false;

    redactor.action_menu.search.Render(ui, "> Search actions...", true);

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
        bool is_sel = (item_idx == redactor.action_menu.selected);
        std::string label = cmd->GetDisplayLabel();
        if (action_menu.PutAction(label, [&redactor, cmd_id = cmd->id]() {
          CommandContext c{redactor};
          redactor.commands.Execute(cmd_id, c);
        }, is_sel, exec_trigger)) {
          any_hovered = true;
        }
        item_idx++;
      }
    }

    IZ count = (IZ)matching_cmds.size();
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
        // Disabled during Redactor -> RedactorWindow transition
        // if (file_menu.PutAction(item.display_name, [&redactor, target_path]() {
        //   OpenFile(redactor, target_path);
        // }, is_sel, exec_trigger)) {
        //   any_hovered = true;
        // }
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

void PutAiEditModal(Redactor &redactor, UiBuilder &ui)
{
  if (!redactor.ai_edit.open) return;

  int win_w, win_h;
  SDL_GetWindowSize(redactor.sdl_window, &win_w, &win_h);
  F32 menu_w = 540.0f;
  F32 menu_h = redactor.ai_edit.show_diff_preview ? 280.0f : 110.0f;

  ActionMenu modal(ui, menu_w, menu_h);
  redactor.ai_edit.input.Render(ui, "Ask AI to edit code (e.g. 'Add error handling', 'Refactor')...", true);

  if (redactor.ai_edit.is_generating) {
    ui.BeginRow();
      ui.SetPadding(8, 6);
      ui.SetDims(ui.DimProp(1), ui.DimAuto());
      ui.MediaText("font.ui", "Generating AI modification...", 0xE0AF68FF);
    ui.End();
  } else if (redactor.ai_edit.show_diff_preview) {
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
        std::string preview_text = redactor.ai_edit.proposed_code;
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
            auto *editor = redactor.GetEditor();
            if (editor) {
              editor->buffer.Remove(redactor.ai_edit.target_range);
              editor->buffer.Insert(redactor.ai_edit.target_range.from, redactor.ai_edit.proposed_code);
              editor->cursor_a = redactor.ai_edit.target_range.from;
              editor->cursor_b = editor->cursor_a;
            }
            redactor.ai_edit.open = false;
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
            redactor.ai_edit.open = false;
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

void PutDebugToolbar(Redactor &redactor, UiBuilder &ui)
{
  if (redactor.dap.state == DapSessionState::IDLE || redactor.dap.state == DapSessionState::STOPPED) {
    return;
  }

  ui.BeginColumn();
    ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
    ui.SetAlign(0.5f, 0.0f);
    ui.SetPadding(0, 10);

    ui.BeginRow();
      ui.SetID("floating_debug_toolbar");
      ui.SetDims(ui.DimPx(260.0f), ui.DimPx(36.0f));
      ui.SetColor(0x24283BEE);
      ui.SetBorder(0x7AA2F7AA);
      ui.SetPadding(6, 4);
      ui.SetAlign(0.5f, 0.5f);

      auto PutToolbarBtn = [&](const char *label, const char *id, Rgba col = 0xFFFFFFFF) -> bool {
        ui.BeginRow();
          ui.SetID(id);
          ui.SetInteractive(true);
          ui.SetPointerCursor();
          ui.SetPadding(6, 2);
          if (ui.IsHovered()) ui.SetColor(0x3B4261FF);
          bool clicked = ui.IsClicked();
          ui.MediaText("font.ui", label, col);
        ui.End();
        return clicked;
      };

      if (redactor.dap.state == DapSessionState::PAUSED) {
        if (PutToolbarBtn("Continue (F5)", "tb_dap_continue", 0x73DACAFF)) {
          redactor.dap.Continue();
        }
        if (PutToolbarBtn("Step (F10)", "tb_dap_stepover", 0x7AA2F7FF)) {
          redactor.dap.StepOver();
        }
        if (PutToolbarBtn("In (F11)", "tb_dap_stepin", 0x7AA2F7FF)) {
          redactor.dap.StepInto();
        }
        if (PutToolbarBtn("Out", "tb_dap_stepout", 0x7AA2F7FF)) {
          redactor.dap.StepOut();
        }
      } else {
        if (PutToolbarBtn("Pause", "tb_dap_pause", 0xE0AF68FF)) {
          redactor.dap.Pause();
        }
      }

      if (PutToolbarBtn("Restart", "tb_dap_restart", 0xBB9AF7FF)) {
        redactor.dap.RestartDebugging();
      }

      if (PutToolbarBtn("Stop", "tb_dap_stop", 0xF7768EFF)) {
        redactor.dap.StopDebugging();
      }
    ui.End();
  ui.End();
}

// RedactorWindow overload for PutSidebar
void PutSidebar(RedactorWindow &window, UiBuilder &ui, SidebarViewKind view)
{
  if (!window.layout.show_sidebar) {
    return;
  }

  ui.BeginColumn();
    ui.SetDims(ui.DimPx(window.layout.sidebar_width), ui.DimProp(1));
    ui.SetColor(0x333333FF);
    ui.SetBorder(0, 0, 0, 0x444444FF);
    ui.BeginRow();
      ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());

      ui.BeginRow();
        ui.SetPadding(6, 6);
        Rgba header_text_color = window.app->hl.GetOr(window.app->hl.Map("ui.text"), {0xFFFFFFFF}).color;
        switch (view) {
        case SidebarViewKind::FILE_TREE:
          ui.MediaText("font.ui", "File Tree", header_text_color);
          break;
        case SidebarViewKind::GIT:
          ui.MediaText("font.ui", "Source Control", header_text_color);
          break;
        case SidebarViewKind::DOCTOR:
          ui.MediaText("font.ui", "Doctor", header_text_color);
          break;
        case SidebarViewKind::EXTENSIONS:
          ui.MediaText("font.ui", "Extensions", header_text_color);
          break;
        case SidebarViewKind::SHORTCUTS:
          ui.MediaText("font.ui", "Shortcuts", header_text_color);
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
        }
      ui.End();

      ui.Spring(1);

      if (PutIconButton(ui, "img.icons.file_tree", 21, "file_tree", window.sidebar_view==SidebarViewKind::FILE_TREE)) {
        window.sidebar_view = SidebarViewKind::FILE_TREE;
      }
      if (PutIconButton(ui, "img.icons.git", 21, "git_sidebar", window.sidebar_view==SidebarViewKind::GIT)) {
        window.sidebar_view = SidebarViewKind::GIT;
      }
      if (PutIconButton(ui, "img.icons.doctor", 21, "doctor", window.sidebar_view==SidebarViewKind::DOCTOR)) {
        window.sidebar_view = SidebarViewKind::DOCTOR;
      }
      if (PutIconButton(ui, "img.icons.extensions", 21, "extensions", window.sidebar_view==SidebarViewKind::EXTENSIONS)) {
        window.sidebar_view = SidebarViewKind::EXTENSIONS;
      }
      if (PutIconButton(ui, "img.icons.expand", 21, "shortcuts", window.sidebar_view==SidebarViewKind::SHORTCUTS)) {
        window.sidebar_view = SidebarViewKind::SHORTCUTS;
      }
      if (PutIconButton(ui, "img.icons.search", 21, "search", window.sidebar_view==SidebarViewKind::SEARCH)) {
        window.sidebar_view = SidebarViewKind::SEARCH;
      }
      if (PutIconButton(ui, "img.icons.sqlite", 21, "sqlite", window.sidebar_view==SidebarViewKind::SQLITE)) {
        window.sidebar_view = SidebarViewKind::SQLITE;
      }
      if (PutIconButton(ui, "img.icons.doctor", 21, "debugger_tab", window.sidebar_view==SidebarViewKind::DEBUGGER)) {
        window.sidebar_view = SidebarViewKind::DEBUGGER;
      }

      ui.SetBorder(0, 0x444444FF, 0, 0);
    ui.End();
    ui.BeginColumn();
      ui.SetDims(ui.DimProp(1.0f), ui.DimProp(1.0f));
      PutSidebarView(window, ui, view);
    ui.End();
  ui.End();
}

// Helper button for sidebar views
static bool PutTextBtn(UiBuilder &ui, const char *label, const char *id)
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
    ui.MediaText("font.ui", label, 0xCCCCCCFF);
  ui.End();
  return clicked;
}

// RedactorWindow overload for PutSidebarView
void PutSidebarView(RedactorWindow &window, UiBuilder &ui, SidebarViewKind view)
{
  LspClient *lsp_client;
  switch (view) {
  case SidebarViewKind::FILE_TREE:
    ui.SetPadding(10, 10);
    if (window.file_tree.has_value()) {
      ui.BeginColumn();
        ui.SetDims(ui.DimProp(1), ui.DimProp(1));
        ui.SetID("FileTree");
        ui.SetOverflow(UiOverflow::CLIP, UiOverflow::SCROLL);
        ui.SetInteractive(false); // scroll container must not steal hover from child rows
        PutFileTree(window, ui, *window.file_tree, *window.file_tree->GetRoot());
      ui.End();
    } else {
      ui.BeginRow();
        ui.SetDims(ui.DimProp(1), ui.DimAuto());
        ui.MediaText("font.ui", "No project is open", 0xFFFFFFFF);
        ui.Spring(1);
        if (Button(ui, "Open something")) {
          OpenFolderDialog(window);
        }
      ui.End();
    }
    break;
  case SidebarViewKind::DOCTOR:
    ui.SetPadding(10, 10);
    ui.BeginColumn();
      ui.SetDims(ui.DimProp(1), ui.DimProp(1));
      ui.SetID("Doctor");
      ui.SetOverflow(UiOverflow::CLIP, UiOverflow::SCROLL);

      lsp_client = window.GetEditor() ? window.GetEditor()->GetLSP() : nullptr;
      // print lsp diagnostics
      if (!lsp_client || lsp_client->diagnostics.empty()) {
        ui.MediaText("font.ui", "No diagnostics available", 0xFFFFFFFF);
      } else {
        for (const auto & diag : lsp_client->diagnostics) {
          char diagnostic[1024];
          snprintf(diagnostic, sizeof(diagnostic), "(%zu-%zu): %s",
          diag.line_start + 1, diag.line_end + 1, diag.msg.c_str());
          ui.MediaText("font.ui", diagnostic, 0xFFFFFFFF);
        }
      }

      ui.MediaText("font.ui", "Profiling", 0x999999FF);
      Doctor::IterProfileStats([&](const Doctor::ProfileStat &stat) {
        char line[256];
        snprintf(line, sizeof(line), "%s: last %.2fms avg %.2fms max %.2fms (n=%zu)",
                 stat.name.c_str(), stat.last_us/1000.0, stat.avg_us/1000.0,
                 stat.max_us/1000.0, stat.count);
        ui.MediaText("font.ui", line, 0xFFFFFFFF);
      });

      ui.MediaText("font.ui", "Recent Logs", 0x999999FF);
      Doctor::IterLogs([&](const Doctor::Log &log) {
        Uint32 color = 0xFFFFFFFF;
        switch (log.typ) {
          case Doctor::Logt::ERROR:
          case Doctor::Logt::FATAL:   color = 0xFF6666FF; break;
          case Doctor::Logt::WARNING: color = 0xFFCC66FF; break;
          case Doctor::Logt::INFO:    color = 0xFFFFFFFF; break;
        }
        ui.MediaText("font.ui", log.msg.c_str(), color);
      });
    ui.End();
    break;
  case SidebarViewKind::EXTENSIONS:
    if (window.app->ext_host.extensions.size() == 0) {
      ui.SetPadding(10, 10);
      ui.MediaText("font.ui", "No extensions found", 0xFFFFFFFF);
    }

    for (Ext &ext : window.app->ext_host.extensions) {
      ui.BeginRow();
        ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
        ui.SetPadding(10, 10);
        ui.BeginColumn();
          ui.SetPadding(20, 10);
          ui.MediaImage("img.icons.extensions", 32, 0xFFFFFFFF);
        ui.End();
        ui.BeginColumn();
          ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
          ui.MediaText("font.ui", ext.name, 0xFFFFFFFF);
          ui.Spring(1.0f);
          ui.MediaText("font.ui", ext.path, 0x999999FF);
        ui.End();
        ui.SetBorder(0, 0x444444FF, 0, 0);
      ui.End();
    }
    break;
  case SidebarViewKind::GIT:
    {
      ui.SetPadding(10, 10);
      std::string search_dir = ".";
      if (window.file_tree.has_value() && window.file_tree->GetRoot()) {
        search_dir = window.file_tree->GetRoot()->path.string();
      }
      auto repo_opt = GitService::DetectRepo(search_dir);
      if (!repo_opt.has_value()) {
        ui.BeginRow();
          ui.SetDims(ui.DimProp(1), ui.DimAuto());
          ui.MediaText("font.ui", "Not a git repository", 0xAAAAAAFF);
        ui.End();
      } else {
        std::string repo_root = *repo_opt;
        window.git.info = GitService::GetRepoInfo(repo_root);

        // Branch header and Stage All button
        ui.BeginRow();
          ui.SetDims(ui.DimProp(1), ui.DimAuto());
          ui.SetPadding(4, 4);
          ui.MediaText("font.ui", TempStringBuf::Fmt("Branch: %s", window.git.info.current_branch.c_str()), 0x88CCFFFF);
          ui.Spring(1);
          if (Button(ui, "Stage All")) {
            GitService::StageAll(repo_root);
            window.git.info = GitService::GetRepoInfo(repo_root);
          }
        ui.End();

        // Commit box
        ui.BeginColumn();
          ui.SetDims(ui.DimProp(1), ui.DimAuto());
          ui.SetPadding(4, 4);
            if (window.git.commit_buf.Render(ui, "Commit message...", true)) {
              window.git.commit_input_active = true;
            }

          ui.BeginRow();
            ui.SetDims(ui.DimProp(1), ui.DimAuto());
            ui.SetPadding(0, 4);
            if (Button(ui, "Commit")) {
              if (!window.git.commit_buf.buf.empty()) {
                GitService::Commit(repo_root, window.git.commit_buf.buf.c_str());
                window.git.commit_buf.buf.clear(); window.git.commit_buf.cursor = 0;
                window.git.commit_input_active = false;
                window.git.info = GitService::GetRepoInfo(repo_root);
                for (auto &ed : window.app->editor_controller.editors) {
                  if (ed) ed->RefreshGitBaseline();
                }
              }
            }
          ui.End();
        ui.End();

        // Changed files list
        ui.BeginColumn();
          ui.SetDims(ui.DimProp(1), ui.DimAuto());
          ui.SetPadding(0, 6);
          ui.MediaText("font.ui", "Changes:", 0xFFFFFFFF);
        ui.End();

        if (window.git.info.status_files.empty()) {
          ui.BeginRow();
            ui.SetPadding(4, 2);
            ui.MediaText("font.ui", "Working tree clean", 0x88FF88FF);
          ui.End();
        } else {
          ui.BeginColumn();
            ui.SetDims(ui.DimProp(1), ui.DimAuto());
            ui.SetOverflow(UiOverflow::CLIP, UiOverflow::SCROLL);
            ui.SetInteractive(false); // scroll container must not steal hover from child rows
          for (auto &st : window.git.info.status_files) {
            ui.BeginRow();
              ui.SetID(st.path + (st.is_staged ? "_staged" : "_unstaged"));
              ui.SetDims(ui.DimProp(1), ui.DimAuto());
              ui.SetPadding(4, 2);
              if (ui.IsHovered()) ui.SetColor(0x444444FF);

              const char *prefix = st.is_staged ? "[S]" : "[U]";
              Rgba color = st.is_staged ? 0x88FF88FF : (st.state == GitFileStatus::State::UNTRACKED ? 0xFF8888FF : 0xFFFF88FF);
              ui.MediaText("font.ui", prefix, color);
              ui.BeginRow(); ui.SetDims(ui.DimPx(6), ui.DimAuto()); ui.End();
              ui.MediaText("font.ui", st.path, 0xFFFFFFFF);
              ui.Spring(1);

              if (Button(ui, st.is_staged ? "-" : "+")) {
                if (st.is_staged) {
                  GitService::UnstageFile(repo_root, st.path);
                } else {
                  GitService::StageFile(repo_root, st.path);
                }
                window.git.info = GitService::GetRepoInfo(repo_root);
              }
              if (Button(ui, "Diff")) {
                std::string file_diff = GitService::GetFileDiff(repo_root, st.path, st.is_staged);
                if (!file_diff.empty()) {
                  try {
                    auto parsed = DiffParse(file_diff);
                    auto [buf, ds] = DiffVisualize(parsed);
                    auto diff_ed = std::make_unique<Editor>(*window.app->lsp_service, window.app->hl, window.res.pack, window.app->ext_registry);
                    diff_ed->is_diff = true;
                    diff_ed->buffer = std::move(buf);
                    diff_ed->diff_segments = ds;
                    diff_ed->file_target.is_file = true;
                    diff_ed->file_target.filename = st.path + ".diff";
                    diff_ed->Focus();
                    window.app->editor_controller.editors.push_back(std::move(diff_ed));
                    window.app->editor_controller.selected_editor = window.app->editor_controller.editors.size() - 1;
                  } catch (const std::exception &e) {
                    window.error_view.Error("Diff Error", e.what());
                  }
                }
              }
            ui.End();
          }
          ui.End();
        }

        // Recent commits list
        ui.BeginColumn();
          ui.SetDims(ui.DimProp(1), ui.DimAuto());
          ui.SetPadding(0, 8);
          ui.MediaText("font.ui", "History:", 0xFFFFFFFF);
        ui.End();

        for (auto &c : window.git.info.recent_commits) {
          ui.BeginColumn();
            ui.SetDims(ui.DimProp(1), ui.DimAuto());
            ui.SetPadding(4, 2);
            ui.SetBorder(0, 0x444444FF, 0, 0);
            ui.BeginRow();
              ui.MediaText("font.ui", c.short_hash, 0xFFAA44FF);
              ui.Spring(1);
              ui.MediaText("font.ui", c.date, 0x888888FF);
            ui.End();
            ui.MediaText("font.ui", c.summary, 0xCCCCCCFF);
          ui.End();
        }
      }
    }
    break;
  case SidebarViewKind::SHORTCUTS:
    window.shortcut_view.Display(ui);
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
        ui.MediaText("font.ui", stats, 0x9ECE6AFF);
      }
    ui.End();

    ui.InsertGap(0, 6);

    // Search query input row
    ui.BeginRow();
      ui.SetDims(ui.DimProp(1), ui.DimAuto());
      ui.SetID("search_input");
      ui.SetColor(sv.input_focused ? 0x555555FF : 0x3A3A3AFF);
      ui.SetBorder(sv.input_focused ? 0x6688CCFF : 0x444444FF);
      if (ui.IsHovered()) {
        ui.SetColor(0x4A4A4AFF);
      }
      if (ui.IsClicked()) {
        sv.input_focused = true;
        sv.path_focused = false;
      }
      ui.SetPadding(8, 4);
      if (sv.query.empty() && !sv.input_focused) {
        const char *hint = (sv.kind == SearchKind::SEMANTIC) ? "Describe what to find..." : "Type to search...";
        ui.MediaText("font.ui", hint, 0x888888FF);
      } else {
        TempStringBuf display_text;
        if (sv.input_focused) {
          snprintf(display_text.data, sizeof(display_text.data), "%s|", sv.query.c_str());
        } else {
          snprintf(display_text.data, sizeof(display_text.data), "%s", sv.query.c_str());
        }
        ui.MediaText("font.ui", display_text.data, 0xFFFFFFFF);
      }
    ui.End();

    ui.InsertGap(0, 4);

    if (sv.kind == SearchKind::TEXT) {
    // Path input row — shows project root when set, placeholder when file-only search
    ui.BeginRow();
      ui.SetDims(ui.DimProp(1), ui.DimAuto());
      ui.SetID("search_path");
      ui.SetColor(sv.path_focused ? 0x555555FF : 0x3A3A3AFF);
      ui.SetBorder(sv.path_focused ? 0x6688CCFF : 0x444444FF);
      if (ui.IsHovered()) {
        ui.SetColor(0x4A4A4AFF);
      }
      if (ui.IsClicked()) {
        sv.path_focused = true;
        sv.input_focused = false;
        // If path is empty and we have a project, fill it with the project root
        if (sv.path.empty() && window.file_tree.has_value()) {
          sv.path = window.file_tree->GetRoot()->path.string();
        }
      }
      ui.SetPadding(8, 4);
      if (sv.path.empty() && !sv.path_focused) {
        ui.MediaText("font.ui", "Current file (click for project)", 0x888888FF);
      } else {
        // Show path relative to project root
        std::string_view display_path = sv.path;
        std::string project_root;
        if (window.file_tree.has_value()) {
          project_root = window.file_tree->GetRoot()->path.string();
          if (!project_root.empty() && display_path.substr(0, project_root.size()) == project_root) {
            display_path.remove_prefix(project_root.size());
            if (!display_path.empty() && display_path[0] == '/') {
              display_path.remove_prefix(1);
            }
          }
        }
        TempStringBuf path_display;
        if (display_path.empty()) {
          snprintf(path_display.data, sizeof(path_display.data), "%s", sv.path_focused ? ".|" : ".");
        } else if (sv.path_focused) {
          snprintf(path_display.data, sizeof(path_display.data), "%.*s|", (int)display_path.size(), display_path.data());
        } else {
          snprintf(path_display.data, sizeof(path_display.data), "%.*s", (int)display_path.size(), display_path.data());
        }
        ui.MediaText("font.ui", path_display.data, 0xCCCCCCFF);
      }
    ui.End();

    // Clear path button — lets user go back to current-file search
    if (!sv.path.empty()) {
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
          sv.path.clear();
          sv.results.clear();
          sv.selected_result = -1;
        }
        ui.MediaText("font.ui", "Clear path (search current file)", 0x888888FF);
      ui.End();
    }
    }

    ui.InsertGap(0, 8);

    // Results count
    {
      TempStringBuf count_text;
      if (sv.results.size() > 100) {
        snprintf(count_text.data, sizeof(count_text.data), "%zu results (showing 100)", sv.results.size());
      } else {
        snprintf(count_text.data, sizeof(count_text.data), "%zu results", sv.results.size());
      }
      ui.BeginRow();
        ui.SetDims(ui.DimProp(1), ui.DimAuto());
        ui.SetPadding(4, 2);
        ui.MediaText("font.ui", count_text.data, 0x999999FF);
      ui.End();
    }

    ui.InsertGap(0, 4);

    // Results list
    ui.BeginColumn();
      ui.SetDims(ui.DimProp(1), ui.DimProp(1));
      ui.SetID("search_results");
      ui.SetOverflow(UiOverflow::CLIP, UiOverflow::SCROLL);
      ui.SetInteractive(false); // scroll container must not steal hover from child items

      int max_display = Math::Min((int)sv.results.size(), 100);
      for (int i = 0; i < max_display; i++) {
        SearchResult &result = sv.results[i];
        TempStringBuf result_text;
        if (result.file.empty()) {
          snprintf(result_text.data, sizeof(result_text.data), "%d: %s", result.line, result.text.c_str());
        } else {
          // Show path relative to search root
          std::string_view display_file = result.file;
          if (!sv.path.empty() && display_file.substr(0, sv.path.size()) == sv.path) {
            display_file.remove_prefix(sv.path.size());
            if (!display_file.empty() && display_file[0] == '/') {
              display_file.remove_prefix(1);
            }
          }
          snprintf(result_text.data, sizeof(result_text.data), "%.*s:%d: %s",
                   (int)display_file.size(), display_file.data(), result.line, result.text.c_str());
        }

        TempStringBuf item_id;
        snprintf(item_id.data, sizeof(item_id.data), "sr_%d", i);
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
            sv.input_focused = false;
            sv.path_focused = false;
            if (!result.file.empty()) {
              TryOpenFile(window, result.file);
            }
            Editor *editor = window.GetEditor();
            if (editor) {
              int line0 = result.line - 1;  // convert to 0-based
              editor->cursor_a = {line0, result.column};
              editor->cursor_b = {line0, result.column + (int)sv.query.size()};
              // Scroll so the match is visible and centered
              editor->CenterScrollToCursor();
              editor->Focus();
            }
          }
          ui.MediaText("font.ui", result_text.data, 0xCCCCCCFF);
        ui.End();
      }
    ui.End();
    break;
  }
  case SidebarViewKind::SQLITE: {
    window.sqlite_view.Draw(window, ui, window.res.pack);
    break;
  }
  case SidebarViewKind::DEBUGGER: {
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
      ui.MediaText("font.ui", st_str, st_col);
    ui.End();

    // Call Stack Section
    if (!window.app->dap.stack_frames.empty()) {
      ui.BeginRow();
        ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
        ui.SetPadding(6, 2);
        ui.MediaText("font.ui", "CALL STACK", 0xAAAAAAFF);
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
          ui.MediaText("font.ui", f_text, f_color);
        ui.End();
      }
    }

    // Variables Section
    if (!window.app->dap.variables.empty()) {
      ui.BeginRow();
        ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
        ui.SetPadding(6, 2);
        ui.MediaText("font.ui", "VARIABLES", 0xAAAAAAFF);
      ui.End();
      for (const auto &var : window.app->dap.variables) {
        ui.BeginRow();
          ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
          ui.SetPadding(8, 2);
          std::string v_text = var.name + " = " + var.value;
          if (!var.type.empty()) v_text += " (" + var.type + ")";
          ui.MediaText("font.ui", v_text, 0x9ECE6AFF);
        ui.End();
      }
    }

    // Breakpoints Section
    ui.BeginRow();
      ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
      ui.SetPadding(6, 2);
      ui.MediaText("font.ui", "BREAKPOINTS", 0xAAAAAAFF);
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
          ui.MediaText("font.ui", bp_text, 0xF7768EFF);
        ui.End();
      }
    }

    // Debug Console / REPL Section
    ui.BeginRow();
      ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
      ui.SetPadding(6, 4);
      ui.MediaText("font.ui", "DEBUG CONSOLE / REPL", 0xAAAAAAFF);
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
    break;
  }
  }
}

// Stub implementations for RedactorWindow overloads
// These are temporary stubs during the Redactor -> RedactorWindow transition
// TODO: Implement these properly by adapting from Redactor versions

void PutTitleBar(RedactorWindow &window, UiBuilder &ui)
{
      ui.BeginRow();
        ui.SetID("titlebar");
        // HACK!!
        window.titlebar_hash = ui.current->hash;
        Rgba border_c = window.app->hl.GetOr(window.app->hl.Map("editor.gutter.border"), {0x444444FF}).color;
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
          OpenEmptyFile(window);
        }
        if (PutIconButton(ui, "img.icons.open_file", 21, "open_file")) {
          window.OpenFileDialog();
        }
        if (PutIconButton(ui, "img.icons.open_dir", 21, "open_dir")) {
          OpenFolderDialog(window);
        }

        IZ tab_closed=-1;
        {
          TabView tab_view{ui, &window.app->hl};

          // Get active editor index from dock tree (per-window)
          DockNode *active_leaf = window.dock.GetActiveLeaf();
          int active_editor_index = active_leaf ? active_leaf->editor_index : -1;

          IZ i=0;
          for (auto &editor : window.app->editor_controller.editors) {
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

            // Use dock tree's active editor, not global selected_editor
            bool is_selected = (i == active_editor_index);
            auto action = tab_view.Put(title, is_selected, icon_info.icon_id, icon_info.color);

            if (action != TabView::Action::NONE) {
              Doctor::LogInfo("Tab action: tab_index=%d, action=%d, active_was=%d",
                             (int)i, (int)action, active_editor_index);
            }

            switch (action) {
              case TabView::Action::SELECT:
                // Update dock tree when tab is clicked
                Doctor::LogInfo("Tab SELECT: updating dock from %d to %d",
                               active_editor_index, (int)i);
                if (active_leaf) {
                  active_leaf->editor_index = i;
                }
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
          CloseTab(window, tab_closed);
        }

        const char *SIDEBAR_ICON = window.layout.show_sidebar
          ? "img.icons.sidebar.on"
          : "img.icons.sidebar.off";
        if (PutIconButton(ui, SIDEBAR_ICON, 21, "sidebar")) {
          window.layout.show_sidebar = !window.layout.show_sidebar;
        }
        if (PutIconButton(ui, "img.icons.term", 21, "termbtn")) {
          window.layout.show_term = !window.layout.show_term;
          if (window.terminal_ui) {
            window.terminal_ui->is_focused = window.layout.show_term;
          }
          if (window.GetEditor()) {
            window.GetEditor()->is_focused = !window.layout.show_term;
          }
        }

        ui.BeginRow();
          ui.SetPadding(10, 10);
        ui.End();
        if (PutIconButton(ui, "img.icons.minimize", 21, "minimize")) {
          SDL_MinimizeWindow(window.sdl_window);
        }
        if (PutIconButton(ui, "img.icons.maximize", 21, "maximize")) {
          MaximizeOrRestore(window.sdl_window);
        }
        if (PutIconButton(ui, "img.icons.close", 21, "close")) {
          window.app->quit = true;
        }
      ui.End();
}

void PutEditorArea(RedactorWindow &window, UiBuilder &ui)
{
          ui.BeginScreen();
            ui.SetDims(ui.DimProp(1.0f), ui.DimProp(1.0f));
            ui.BeginRow();
              ui.SetDims(ui.DimProp(1.0f), ui.DimProp(1.0f));
              PutDockNode(window, ui, window.dock.root.get());
              if (window.GetEditor() && !window.GetEditor()->is_home && !window.GetEditor()->is_settings && window.minimap.show) {
                ui.BeginColumn();
                  ui.SetID("minimap");
                  ui.SetDims(ui.DimPx(80), ui.DimProp(1.0f));
                  ui.SetColor(window.app->hl.GetOr(window.app->hl.Map("editor.background"), {0x222222FF}).color);
                ui.End();
              }
            ui.End();
            if (window.GetEditor() && !window.GetEditor()->is_home && !window.GetEditor()->is_settings) {
              ui.BeginRow();
                ui.SetDims(ui.DimProp(1.0f), ui.DimProp(1.0f));
                ui.SetPadding(10, 10);
                ui.SetAlign(1.0f, 1.0f);
                ui.BeginRow();
                  ui.SetColor(0x333333FF);
                  ui.SetBorder(0x444444FF);
                  if (window.GetEditor()->is_table) {
                    if (Button(ui, "Table View")) {
                      window.GetEditor()->ToggleTableView(window.res.pack);
                    }
                  }
                  if (PutIconButton(ui, "img.icons.expand", 21, "expand")) {
                    window.font_scale += 0.1;
                  }
                  if (PutIconButton(ui, "img.icons.collapse", 21, "collapse")) {
                    window.font_scale -= 0.1;
                  }
                  window.font_scale = Math::Clamp(window.font_scale, 0.25f, 4.0f);
                ui.End();
              ui.End();
            }
          ui.End();
}

void PutTerminalArea(RedactorWindow &window, UiBuilder &ui)
{
  if (window.layout.show_term) {
    ui.BeginColumn();
      ui.SetBorder(0x444444FF, 0, 0, 0);
      ui.SetDims(ui.DimProp(1.0f), ui.DimPx(window.layout.terminal_height));

      // Terminal Tab Bar
      ui.BeginRow();
        ui.SetDims(ui.DimProp(1.0f), ui.DimPx(26));
        ui.SetColor(0x1E1E1EFF);
        ui.SetBorder(0, 0, 0x333333FF, 0);

        int tab_to_close = -1;
        for (size_t i = 0; i < window.terminals.size(); i++) {
          auto &term = window.terminals[i];
          bool is_active = (i == window.active_terminal_idx);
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

            if (window.terminals.size() > 1) {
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
              window.active_terminal_idx = i;
              window.terminal_ui = window.terminals[i].get();
              window.terminal_ui->is_focused = true;
            }
          ui.End();
        }

        if (tab_to_close != -1) {
          window.CloseTerminal(tab_to_close);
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
            window.CreateTerminal();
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
            window.layout.show_term = false;
            if (window.GetEditor()) window.GetEditor()->is_focused = true;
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

void PutStatusBar(RedactorWindow &window, UiBuilder &ui)
{
          if (window.GetEditor() && !window.GetEditor()->is_home && !window.GetEditor()->is_settings) {
            auto *editor = window.GetEditor();
            StatusBar status_bar(ui);

            // Vim Mode Badge
            if (editor->vim_mode) {
              if (editor->vim_state.mode == VimMode::COMMAND) {
                status_bar.Add(TempStringBuf::Fmt("%c%s", editor->vim_state.command_prefix, editor->vim_state.command_buffer.c_str()));
              } else {
                status_bar.Add(TempStringBuf::Fmt("-- %s --", editor->vim_state.GetModeString()));
              }
            }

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

void PutCompletions(RedactorWindow &window, UiBuilder &ui)
{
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

      // Hover Tooltip (Diagnostics, LSP Hover & DAP Variables)
      std::string hover_text;

      // 1. DAP Debugger variable inspection
      if (window.app->dap.state == DapSessionState::PAUSED) {
        std::string var_name = ed->GetWordAtCursor();
        if (!var_name.empty()) {
          for (const auto &var : window.app->dap.variables) {
            if (var.name == var_name) {
              hover_text = "[Debug] " + var.name + (!var.type.empty() ? (": " + var.type) : "") + " = " + var.value;
              break;
            }
          }
        }
      }

      // 2. LSP Diagnostics
      if (ed->GetLSP()) {
        for (const auto &diag : ed->GetLSP()->diagnostics) {
          if ((UZ)ed->cursor_a.line >= diag.line_start && (UZ)ed->cursor_a.line <= diag.line_end) {
            std::string prefix = (diag.severity == 1) ? "[Error] " : (diag.severity == 2 ? "[Warning] " : "[Info] ");
            if (!hover_text.empty()) hover_text += "\n";
            hover_text += prefix + diag.msg;
          }
        }
      }

      // 3. LSP Hover Documentation
      if (ed->show_hover && ed->GetLSP() && ed->GetLSP()->hover.has_value() && ed->GetLSP()->hover->available) {
        if (!hover_text.empty()) hover_text += "\n---\n";
        hover_text += ed->GetLSP()->hover->text;
      }
      if (!hover_text.empty() && (ed->show_hover || (window.app->dap.state == DapSessionState::PAUSED && ed->is_hovered))) {
        Rect cursor_rect = ed->GetCursorRect(window.res.pack);
        int win_w = 1280, win_h = 720;
        SDL_GetWindowSize(window.sdl_window, &win_w, &win_h);
        float pad_x = cursor_rect.x / window.scale;
        float pad_y = (cursor_rect.y + cursor_rect.h + 4) / window.scale;
        float max_x = ((float)win_w / window.scale) - 320.0f;
        if (pad_x > max_x && max_x > 10.0f) {
          pad_x = max_x;
        }
        if (pad_x < 10.0f) {
          pad_x = 10.0f;
        }
        if (pad_y > ((float)win_h / window.scale) - 150.0f) {
          pad_y = std::max(10.0f, (cursor_rect.y - 120.0f) / window.scale);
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

          Rect cursor_rect = ed->GetCursorRect(window.res.pack);
          int win_w = 1280, win_h = 720;
          SDL_GetWindowSize(window.sdl_window, &win_w, &win_h);
          float pad_x = cursor_rect.x / window.scale;
          float pad_y = (cursor_rect.y - 45.0f) / window.scale; // Render above cursor line
          if (pad_y < 10.0f) {
            pad_y = (cursor_rect.y + cursor_rect.h + 4) / window.scale; // fallback below
          }
          float max_x = ((float)win_w / window.scale) - 360.0f;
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

void PutContextMenu(RedactorWindow &window, UiBuilder &ui)
{
    if (window.context_menu.open) {
      ui.BeginScreen();
        ui.SetDims(ui.DimProp(1), ui.DimProp(1));
        ui.SetPadding(window.context_menu.pos.x/window.scale, window.context_menu.pos.y/window.scale);
        {
          ContextMenu context_menu(ui);
          if (!window.context_menu.target_path.empty()) {
            bool is_root = false;
            if (window.file_tree.has_value() && window.file_tree->GetRoot()) {
              if (window.context_menu.target_path == window.file_tree->GetRoot()->path.string()) {
                is_root = true;
              }
            }

            if (!is_root) {
              if (context_menu.AddButton("Copy")) {
                window.file_ops.clipboard_path = window.context_menu.target_path;
              }
            }
            if (!window.file_ops.clipboard_path.empty()) {
              if (context_menu.AddButton("Paste")) {
                std::string target_dir = window.context_menu.target_path;
                if (!FS::IsDir(target_dir)) {
                  target_dir = std::filesystem::path(target_dir).parent_path().string();
                }
                std::string filename = FS::GetFileName(window.file_ops.clipboard_path);
                std::string dest = target_dir + "/" + filename;
                if (!std::filesystem::exists(dest)) {
                  std::error_code ec;
                  std::filesystem::copy(window.file_ops.clipboard_path, dest, ec);
                  if (window.file_tree.has_value()) {
                    window.file_tree->Refresh();
                  }
                }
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
              }
            }
            if (context_menu.AddButton("Create File")) {
              window.file_ops.create_open = true;
              std::string target_dir = window.context_menu.target_path;
              if (!FS::IsDir(target_dir)) {
                target_dir = std::filesystem::path(target_dir).parent_path().string();
              }
              window.file_ops.create_target_dir = target_dir;
              window.file_ops.create_input.buf.clear(); window.file_ops.create_input.cursor = 0;
              window.file_ops.create_input.focused = true;
            }
          } else if (window.GetEditor()) {
            if (context_menu.AddButton("Save")) {
              SaveFile(window);
            }
            if (context_menu.AddButton("Save As")) {
              SaveFileDialog(window);
            }
            if (context_menu.AddButton("Close")) {
              DockNode *leaf = window.dock.GetActiveLeaf();
              if (leaf && leaf->editor_index >= 0) {
                CloseTab(window, leaf->editor_index);
              }
            }
          }
        }
      ui.End();
    }

}

void PutPopups(RedactorWindow &window, UiBuilder &ui)
{
    if (window.unsaved.changes) {
      switch (Popup{
        .icon = PopupIcon::WARNING,
        .title = "Unsaved changes",
        .msg = "Are you sure you want to close without saving?",
        .options = {"Yes", "No"},
      }.Display(ui, window.res.pack)) {
      case 0: {
        if (window.unsaved.file_index >= 0 && window.unsaved.file_index < window.app->editor_controller.editors.size()) {
          auto &ed = window.app->editor_controller.editors[window.unsaved.file_index];
          window.app->crash_recovery.ClearBuffer(ed->file_target.filename);
        }
        window.app->editor_controller.CloseTab(window.unsaved.file_index);
        window.unsaved.file_index=0;
        window.unsaved.changes = false;
        break;
      }
      case 1:
        window.unsaved.file_index=0;
        window.unsaved.changes = false;
        break;
      }
    }

    if (window.unsaved.exit) {
      switch (Popup{
        .icon = PopupIcon::WARNING,
        .title = "Unsaved changes",
        .msg = "Are you sure you want to exit without saving?",
        .options = {"Yes", "No"},
      }.Display(ui, window.res.pack)) {
      case 0:
        for (auto &ed : window.app->editor_controller.editors) {
          if (ed->is_dirty) {
            window.app->crash_recovery.ClearBuffer(ed->file_target.filename);
          }
        }
        window.app->editor_controller = {};
        window.app->quit = true;
        window.unsaved.exit = false;
        break;
      case 1:
        window.app->quit = false;
        window.unsaved.exit = false;
        break;
      }
    }

    if (window.error_view.errors.size()) {
      ErrorPopup &first = window.error_view.errors[0];
      switch (Popup{
        .icon = PopupIcon::WARNING,
        .title = first.title,
        .msg = first.msg,
        .options = {"OK"},
      }.Display(ui, window.res.pack)) {
      case 0:
        window.error_view.errors.erase(window.error_view.errors.begin());
        break;
      }
    }

    if (window.file_ops.remove_open) {
      switch (Popup{
        .icon = PopupIcon::WARNING,
        .title = "Delete File",
        .msg = "Are you sure you want to delete " + FS::GetFileName(window.file_ops.remove_target) + "?",
        .options = {"Yes", "No"},
      }.Display(ui, window.res.pack)) {
      case 0:
        {
          std::error_code ec;
          std::filesystem::remove_all(window.file_ops.remove_target, ec);
          if (window.file_tree.has_value()) window.file_tree->Refresh();
          window.file_ops.remove_open = false;
        }
        break;
      case 1:
        window.file_ops.remove_open = false;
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
            ui.MediaText("font.ui", "Create File in " + FS::GetFileName(window.file_ops.create_target_dir) + ":", 0xFFFFFFFF);
          ui.End();
          ui.BeginRow();
            ui.SetColor(0x111111FF);
            ui.SetBorder(0x555555FF);
            ui.SetPadding(5, 5);
            ui.SetDims(ui.DimPx(300), ui.DimAuto());
            window.file_ops.create_input.Render(ui, "File or folder name...", true);
          ui.End();
        ui.End();
      ui.End();
    }

    if (window.search.show) {
      int window_w, window_h;
      SDL_GetWindowSize(window.sdl_window, &window_w, &window_h);

      ui.BeginScreen();
        ui.SetDims(ui.DimProp(1), ui.DimProp(1));
        ui.SetPadding((window_w / window.scale) - 480, 10);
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

            // Match count
            if (!window.search.matches.empty()) {
              ui.MediaText("font.ui", TempStringBuf::Fmt("[%d/%d]", (int)window.search.match_index + 1, (int)window.search.matches.size()), 0x88FF88FF);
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

            // Case sensitivity toggle button
            ui.BeginRow();
              ui.SetID("search_match_case");
              ui.SetColor(window.search.match_case ? 0x4466AAFF : 0x333333FF);
              ui.SetBorder(0x444444FF);
              ui.SetPointerCursor();
              ui.SetPadding(6, 2);
              ui.MediaText("font.ui", "Aa", window.search.match_case ? 0xFFFFFFFF : 0x888888FF);
              if (ui.IsClicked()) {
                window.search.match_case = !window.search.match_case;
                window.UpdateSearchMatches();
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
    std::string query = window.action_menu.search.buf;
    CommandContext ctx{window};
    auto matching_cmds = window.app->commands.FindMatching(query, ctx);


    int win_w, win_h;
    SDL_GetWindowSize(window.sdl_window, &win_w, &win_h);
    F32 viewport_h = (window.scale > 0.0f) ? ((F32)win_h / window.scale) : (F32)win_h;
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
        bool is_sel = (item_idx == window.action_menu.selected);
        std::string label = cmd->GetDisplayLabel();
        if (action_menu.PutAction(label, [&window, cmd_id = cmd->id]() {
          CommandContext c{window};
          window.app->commands.Execute(cmd_id, c);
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

void PutFileSwitcher(RedactorWindow &window, UiBuilder &ui)
{
  if (window.file_switcher.open) {
    std::string query = window.file_switcher.search.buf;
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
      if (fuzzy_match(query, rel_path)) {
        matching_files.push_back({ full_path, rel_path });
        if (matching_files.size() >= 50) break;
      }
    }

    int win_w = 1280, win_h = 720;
    if (window.sdl_window) {
      SDL_GetWindowSize(window.sdl_window, &win_w, &win_h);
    }
    F32 max_allowed_h = (F32)(win_h / window.scale) * 0.70f;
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
        std::string target_path = item.full_path;
        // Disabled during Redactor -> RedactorWindow transition
        // if (file_menu.PutAction(item.display_name, [&window, target_path]() {
        //   OpenFile(window, target_path);
        // }, is_sel, exec_trigger)) {
        //   any_hovered = true;
        // }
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
    int win_w = 1280, win_h = 720;
    if (window.sdl_window) {
      SDL_GetWindowSize(window.sdl_window, &win_w, &win_h);
    }
    float pad_x = cursor_rect.x / window.scale;
    float pad_y = (cursor_rect.y + cursor_rect.h + 4) / window.scale;
    if (pad_x > ((float)win_w / window.scale) - 340.0f) {
      pad_x = std::max(10.0f, ((float)win_w / window.scale) - 340.0f);
    }
    if (pad_y > ((float)win_h / window.scale) - 200.0f) {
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
              if (action.edit.has_value()) {
                window.ApplyWorkspaceEdit(*action.edit);
              }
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

  int win_w, win_h;
  SDL_GetWindowSize(window.sdl_window, &win_w, &win_h);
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
            auto *editor = window.GetEditor();
            if (editor) {
              editor->buffer.Remove(window.ai_edit.target_range);
              editor->buffer.Insert(window.ai_edit.target_range.from, window.ai_edit.proposed_code);
              editor->cursor_a = window.ai_edit.target_range.from;
              editor->cursor_b = editor->cursor_a;
            }
            window.ai_edit.open = false;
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
            window.ai_edit.open = false;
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

void PutDebugToolbar(RedactorWindow &window, UiBuilder &ui)
{
  if (window.app->dap.state == DapSessionState::IDLE || window.app->dap.state == DapSessionState::STOPPED) {
    return;
  }

  ui.BeginColumn();
    ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
    ui.SetAlign(0.5f, 0.0f);
    ui.SetPadding(0, 10);

    ui.BeginRow();
      ui.SetID("floating_debug_toolbar");
      ui.SetDims(ui.DimPx(260.0f), ui.DimPx(36.0f));
      ui.SetColor(0x24283BEE);
      ui.SetBorder(0x7AA2F7AA);
      ui.SetPadding(6, 4);
      ui.SetAlign(0.5f, 0.5f);

      auto PutToolbarBtn = [&](const char *label, const char *id, Rgba col = 0xFFFFFFFF) -> bool {
        ui.BeginRow();
          ui.SetID(id);
          ui.SetInteractive(true);
          ui.SetPointerCursor();
          ui.SetPadding(6, 2);
          if (ui.IsHovered()) ui.SetColor(0x3B4261FF);
          bool clicked = ui.IsClicked();
          ui.MediaText("font.ui", label, col);
        ui.End();
        return clicked;
      };

      if (window.app->dap.state == DapSessionState::PAUSED) {
        if (PutToolbarBtn("Continue (F5)", "tb_dap_continue", 0x73DACAFF)) {
          window.app->dap.Continue();
        }
        if (PutToolbarBtn("Step (F10)", "tb_dap_stepover", 0x7AA2F7FF)) {
          window.app->dap.StepOver();
        }
        if (PutToolbarBtn("In (F11)", "tb_dap_stepin", 0x7AA2F7FF)) {
          window.app->dap.StepInto();
        }
        if (PutToolbarBtn("Out", "tb_dap_stepout", 0x7AA2F7FF)) {
          window.app->dap.StepOut();
        }
      } else {
        if (PutToolbarBtn("Pause", "tb_dap_pause", 0xE0AF68FF)) {
          window.app->dap.Pause();
        }
      }

      if (PutToolbarBtn("Restart", "tb_dap_restart", 0xBB9AF7FF)) {
        window.app->dap.RestartDebugging();
      }

      if (PutToolbarBtn("Stop", "tb_dap_stop", 0xF7768EFF)) {
        window.app->dap.StopDebugging();
      }
    ui.End();
  ui.End();
}

void PutFileTree(RedactorWindow &window, UiBuilder &ui, FileTree &tree, FileTree::Node &node)
{
  std::string name = node.path.filename().string();
  std::string path = node.path.string();

  bool is_dragged = (window.file_tree_drag.is_dragging && window.file_tree_drag.drag_path == path);
  bool is_drop_target = (window.file_tree_drag.is_dragging && window.file_tree_drag.drop_target == path);

  ui.BeginColumn();
  ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
  ui.BeginRow();
    ui.SetID(path);
    ui.SetPointerCursor();
    ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
    ui.SetPadding(5, 2);
    ui.SetAlign(0.0f, 0.5f);

    if (window.context_menu.open && window.context_menu.target_hash == ui.current->hash) {
      window.context_menu.target_path = path;
    }

    if (is_drop_target) {
      ui.SetColor(0x2B4E7EFF); // Drop target highlight
    } else if (is_dragged) {
      ui.SetColor(0x555555AA);
    } else if (ui.IsHovered()) {
      ui.SetColor(0x444444FF);
    }

    if (ui.IsHovered() && window.file_tree_drag.is_dragging && window.file_tree_drag.drag_path != path) {
      if (node.is_directory) {
        window.file_tree_drag.drop_target = path;
      } else {
        window.file_tree_drag.drop_target = node.path.parent_path().string();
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
        window.open_file_que.Send({(U8*)path.data(), path.size()});
      }
    }

    // Drag start detection
    if (ui.IsPressed() && !window.file_tree_drag.is_dragging) {
      window.file_tree_drag.is_dragging = true;
      window.file_tree_drag.drag_path = path;
      window.file_tree_drag.drop_target.clear();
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
        PutFileTree(window, ui, tree, *child);
      }
    }
  ui.End();
  ui.End();
}

void PutDockNode(RedactorWindow &window, UiBuilder &ui, DockNode *node)
{
  if (!node) return;

  if (node->IsLeaf()) {
    std::string leaf_id = "editor_" + std::to_string(node->id);
    ui.BeginRow();
      ui.SetID(leaf_id);
      ui.SetDims(ui.DimProp(1.0f), ui.DimProp(1.0f));
      ui.SetColor(window.app->hl.GetOr(window.app->hl.Map("editor.background"), {0x222222FF}).color);

      // If unsplit (root is a leaf), follow selected_editor; otherwise -1 means empty/home
      int ei = node->editor_index >= 0
        ? node->editor_index
        : (window.dock.root.get() == node ? (int)window.app->editor_controller.selected_editor : -1);
      Editor *editor = window.app->editor_controller.GetEditorAt(ei);
      if (!editor || (editor->is_home)) {
        window.home_view.Draw(window, ui);
      } else if (editor->is_settings) {
        window.settings_view.Draw(window, ui);
      }
    ui.End();
    return;
  }

  if (node->split == DockSplitDirection::HORIZONTAL) {
    ui.BeginRow();
      ui.SetDims(ui.DimProp(1.0f), ui.DimProp(1.0f));

      ui.BeginRow();
        ui.SetDims(ui.DimProp(node->ratio), ui.DimProp(1.0f));
        PutDockNode(window, ui, node->first.get());
      ui.End();

      // Divider
      std::string div_id = "divider_" + std::to_string(node->id);
      ui.BeginRow();
        ui.SetID(div_id);
        ui.SetDims(ui.DimPx(4), ui.DimProp(1.0f));
        ui.SetColor(0x444444FF);
      ui.End();

      ui.BeginRow();
        ui.SetDims(ui.DimProp(1.0f - node->ratio), ui.DimProp(1.0f));
        PutDockNode(window, ui, node->second.get());
      ui.End();
    ui.End();
  } else if (node->split == DockSplitDirection::VERTICAL) {
    ui.BeginColumn();
      ui.SetDims(ui.DimProp(1.0f), ui.DimProp(1.0f));

      ui.BeginColumn();
        ui.SetDims(ui.DimProp(1.0f), ui.DimProp(node->ratio));
        PutDockNode(window, ui, node->first.get());
      ui.End();

      // Divider
      std::string div_id = "divider_" + std::to_string(node->id);
      ui.BeginColumn();
        ui.SetID(div_id);
        ui.SetDims(ui.DimProp(1.0f), ui.DimPx(4));
        ui.SetColor(0x444444FF);
      ui.End();

      ui.BeginColumn();
        ui.SetDims(ui.DimProp(1.0f), ui.DimProp(1.0f - node->ratio));
        PutDockNode(window, ui, node->second.get());
      ui.End();
    ui.End();
  }
}



