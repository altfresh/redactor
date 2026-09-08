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

// RedactorWindow overload for PutSidebarView
// TODO: Implement properly - for now just a stub
void PutSidebarView(RedactorWindow &window, UiBuilder &ui, SidebarViewKind view)
{
  // Stub implementation during transition
  // Will need to be properly implemented to match Redactor version
  ui.SetPadding(10, 10);
  ui.MediaText("font.ui", "Sidebar view (transition stub)", 0xFFFFFFFF);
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

        // Disabled during Redactor -> RedactorWindow transition
        // if (PutIconButton(ui, "img.icons.open_empty", 21, "new_empty")) {
        //   OpenEmptyFile(window);
        // }
        if (PutIconButton(ui, "img.icons.open_file", 21, "open_file")) {
          window.OpenFileDialog();
        }
        // if (PutIconButton(ui, "img.icons.open_dir", 21, "open_dir")) {
        //   OpenFolderDialog(window);
        // }

        IZ tab_closed=-1;
        {
          TabView tab_view{ui, &window.app->hl};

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

            switch (tab_view.Put(title, i==window.app->editor_controller.selected_editor, icon_info.icon_id, icon_info.color)) {
              case TabView::Action::SELECT:
                window.app->editor_controller.selected_editor = i;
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

        // Disabled during Redactor -> RedactorWindow transition
        // if (tab_closed != -1) {
        //   CloseTab(window, tab_closed);
        // }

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
            // Disabled during Redactor -> RedactorWindow transition
            // if (context_menu.AddButton("Save")) {
            //   SaveFile(window);
            // }
            // if (context_menu.AddButton("Save As")) {
            //   SaveFileDialog(window);
            // }
            // if (context_menu.AddButton("Close")) {
            //   CloseTab(window, window.app->editor_controller.selected_editor);
            // }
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
      // TODO: HomeView and SettingsView need RedactorWindow overloads
      // if (!editor || editor->is_home) {
      //   window.home_view.Draw(window, ui);
      // } else if (editor->is_settings) {
      //   window.settings_view.Draw(window, ui);
      // }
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



