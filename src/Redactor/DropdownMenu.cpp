#include "DropdownMenu.hpp"
#include "Basics/TempStringBuf.hpp"
#include "Ext/HighlightScopes.hpp"
#include "Services/CommandRegistry.hpp"
#include "Redactor/Keymap.hpp"

auto DropdownItem::Action(std::string_view label, std::string_view command_id,
                          std::string_view shortcut, bool enabled) -> DropdownItem
{
  DropdownItem item;
  item.is_separator = false;
  item.label = std::string(label);
  item.command_id = std::string(command_id);
  item.shortcut = std::string(shortcut);
  item.enabled = enabled;
  return item;
}

auto DropdownItem::Separator() -> DropdownItem
{
  DropdownItem item;
  item.is_separator = true;
  item.enabled = false;
  return item;
}

auto MenuBarState::IsOpen() const -> bool
{
  return active_menu >= 0 && active_menu < (int)sections.size();
}

static auto FindFirstEnabledItem(const DropdownSection &sec) -> int
{
  for (int i = 0; i < (int)sec.items.size(); i++) {
    if (!sec.items[i].is_separator && sec.items[i].enabled) {
      return i;
    }
  }
  return -1;
}

void MenuBarState::OpenMenu(int index, bool select_first)
{
  if (index < 0 || index >= (int)sections.size()) {
    Close();
    return;
  }
  active_menu = index;
  closing = false;
  selected_item = select_first ? FindFirstEnabledItem(sections[active_menu]) : -1;
}

void MenuBarState::Close()
{
  active_menu = -1;
  selected_item = -1;
  closing = false;
  dropdown_panel_hash = 0;
}

void MenuBarState::NextMenu()
{
  if (sections.empty()) return;
  int count = (int)sections.size();
  int next = (active_menu < 0) ? 0 : (active_menu + 1) % count;
  OpenMenu(next, true);
}

void MenuBarState::PrevMenu()
{
  if (sections.empty()) return;
  int count = (int)sections.size();
  int prev = (active_menu <= 0) ? (count - 1) : (active_menu - 1);
  OpenMenu(prev, true);
}

void MenuBarState::NextItem()
{
  if (!IsOpen()) return;
  const auto &items = sections[active_menu].items;
  int count = (int)items.size();
  if (count == 0) return;

  int start = (selected_item < 0 || selected_item >= count) ? -1 : selected_item;
  for (int step = 1; step <= count; step++) {
    int idx = (start + step) % count;
    if (!items[idx].is_separator && items[idx].enabled) {
      selected_item = idx;
      return;
    }
  }
}

void MenuBarState::PrevItem()
{
  if (!IsOpen()) return;
  const auto &items = sections[active_menu].items;
  int count = (int)items.size();
  if (count == 0) return;

  int start = (selected_item < 0 || selected_item >= count) ? 0 : selected_item;
  for (int step = 1; step <= count; step++) {
    int idx = (start - step + count) % count;
    if (!items[idx].is_separator && items[idx].enabled) {
      selected_item = idx;
      return;
    }
  }
}

auto MenuBarState::GetSelectedItem() const -> const DropdownItem *
{
  if (!IsOpen()) return nullptr;
  const auto &items = sections[active_menu].items;
  if (selected_item < 0 || selected_item >= (int)items.size()) return nullptr;
  const auto &item = items[selected_item];
  if (item.is_separator || !item.enabled) return nullptr;
  return &item;
}

void MenuBarState::UpdateSections(std::vector<DropdownSection> new_sections)
{
  for (size_t i = 0; i < new_sections.size() && i < sections.size(); i++) {
    if (new_sections[i].title == sections[i].title) {
      new_sections[i].button_x = sections[i].button_x;
      new_sections[i].button_y = sections[i].button_y;
      new_sections[i].button_hash = sections[i].button_hash;
    }
  }
  sections = std::move(new_sections);
  if (active_menu >= (int)sections.size()) {
    Close();
  }
}

DropdownMenu::DropdownMenu(UiBuilder &ui_builder, const HighlightScopes *scopes, F32 min_width)
  : ui(ui_builder), hl(scopes)
{
  Rgba bg_c = hl ? hl->GetOr(hl->Map("ui.background"), {0x2B2B2BFF}).color : 0x2B2B2BFF;
  Rgba border_c = hl ? hl->GetOr(hl->Map("editor.gutter.border"), {0x444444FF}).color : 0x444444FF;

  ui.BeginColumn();
  ui.SetID("dropdown_menu");
  panel_hash = ui.current->hash;
  // As wide as its widest row, but at least `min_width`: a fixed width would
  // let a long label and its shortcut run past the panel.
  ui.SetDims(ui.DimAuto(), ui.DimAuto());
  ui.SetColor(bg_c);
  ui.SetBorder(border_c);
  ui.SetPadding(2, 4);
  ui.InsertGap(min_width - 2 * 2, 0.0f);
}

DropdownMenu::~DropdownMenu()
{
  ui.End();
}

auto DropdownMenu::AddItem(const DropdownItem &item, int item_index, int &selected_index) -> bool
{
  if (item.is_separator) {
    AddSeparator();
    return false;
  }

  bool clicked = false;
  Rgba text_c = hl ? hl->GetOr(hl->Map("ui.text"), {0xCCCCCCFF}).color : 0xCCCCCCFF;
  Rgba hover_bg = 0x444444FF; // as ContextMenu's: the theme's current line is the panel's shade
  Rgba label_c = item.enabled ? text_c : 0x666666FF;

  ui.BeginRow();
    ui.SetID(TempStringBuf::Fmt("dropdown_item_%d_%s", item_index, item.label.c_str()));
    ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
    ui.SetPadding(10, 4);
    ui.SetAlign(0.0f, 0.5f);

    bool hovered = false;
    if (item.enabled) {
      ui.SetPointerCursor();
      hovered = ui.IsHovered();
      if (hovered) {
        selected_index = item_index;
      }
      clicked = ui.IsClicked();
    }

    bool highlighted = item.enabled && (hovered || selected_index == item_index);
    if (highlighted) {
      ui.SetColor(hover_bg);
    }

    if (ui.res) {
      ui.MediaText("font.ui", item.label, label_c);
    } else {
      ui.InsertGap((F32)item.label.size() * 8.0f, 18.0f);
    }

    ui.Spring(1.0f);

    if (!item.shortcut.empty()) {
      ui.InsertGap(16.0f, 0.0f);
      Rgba shortcut_c = !item.enabled ? 0x555555FF : (highlighted ? text_c : 0x888888FF);
      if (ui.res) {
        ui.MediaText("font.ui", item.shortcut, shortcut_c);
      } else {
        ui.InsertGap((F32)item.shortcut.size() * 7.0f, 18.0f);
      }
    }
  ui.End();

  return clicked;
}

void DropdownMenu::AddSeparator()
{
  Rgba border_c = hl ? hl->GetOr(hl->Map("editor.gutter.border"), {0x444444FF}).color : 0x444444FF;
  ui.BeginColumn();
    ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
    ui.SetPadding(6, 3);
    ui.BeginRow();
      ui.SetDims(ui.DimProp(1.0f), ui.DimPx(1.0f));
      ui.SetColor(border_c);
    ui.End();
  ui.End();
}

auto ResolveCommandDropdownItem(std::string_view label, std::string_view command_id,
                                const CommandRegistry &commands, const Keymap &keys,
                                const CommandContext &ctx, std::string_view key_hint) -> DropdownItem
{
  const Command *cmd = commands.Get(command_id);
  // A command that isn't registered (e.g. its feature is compiled out) shows, disabled.
  bool enabled = cmd && (!cmd->is_enabled || cmd->is_enabled(ctx));
  // The first of its shortcuts, as "Ctrl+Shift+Z, Ctrl+Y" doesn't fit a menu row.
  std::string shortcut = keys.ShortcutText(command_id);
  shortcut = shortcut.substr(0, shortcut.find(", "));
  if (shortcut.empty()) shortcut = key_hint;
  return DropdownItem::Action(label, command_id, shortcut, enabled);
}

auto BuildDefaultMenuBar(const CommandRegistry &commands, const Keymap &keys,
                         const CommandContext &ctx, size_t window_count) -> std::vector<DropdownSection>
{
  auto item = [&](std::string_view label, std::string_view cmd_id, std::string_view key_hint = "") {
    return ResolveCommandDropdownItem(label, cmd_id, commands, keys, ctx, key_hint);
  };

  std::vector<DropdownSection> sections;

  // 1. File
  {
    DropdownSection file_sec;
    file_sec.title = "File";
    file_sec.items.push_back(item("New File", "workbench.action.newFile"));
#ifndef REDACTOR_WEB
    file_sec.items.push_back(item("New Window", "workbench.action.newWindow"));
#endif
    file_sec.items.push_back(DropdownItem::Separator());
    file_sec.items.push_back(item("Open File...", "workbench.action.openFile"));
    file_sec.items.push_back(item("Open Folder...", "workbench.action.openFolder"));
    file_sec.items.push_back(DropdownItem::Separator());
    file_sec.items.push_back(item("Save", "workbench.action.saveFile"));
    file_sec.items.push_back(item("Save As...", "workbench.action.saveFileAs"));
    file_sec.items.push_back(item("Export as HTML...", "workbench.action.exportHtml"));
    file_sec.items.push_back(item("Print...", "workbench.action.print"));
    file_sec.items.push_back(DropdownItem::Separator());
    file_sec.items.push_back(item("Settings", "workbench.action.openSettings"));
    file_sec.items.push_back(item("Keyboard Shortcuts", "workbench.action.openKeybindings"));
    file_sec.items.push_back(DropdownItem::Separator());
    file_sec.items.push_back(item("Close Tab", "workbench.action.closeTab"));
#ifndef REDACTOR_WEB
    if (window_count > 1) {
      file_sec.items.push_back(item("Close Window", "workbench.action.closeWindow"));
    }
    file_sec.items.push_back(item("Exit", "workbench.action.exit"));
#else
    (void)window_count;
#endif
    sections.push_back(std::move(file_sec));
  }

  // 2. Edit
  {
    DropdownSection edit_sec;
    edit_sec.title = "Edit";
    edit_sec.items.push_back(item("Undo", "editor.action.undo"));
    edit_sec.items.push_back(item("Redo", "editor.action.redo"));
    edit_sec.items.push_back(DropdownItem::Separator());
    edit_sec.items.push_back(item("Cut", "editor.action.cut", "Ctrl+X"));
    edit_sec.items.push_back(item("Copy", "editor.action.copy", "Ctrl+C"));
    edit_sec.items.push_back(item("Paste", "editor.action.paste", "Ctrl+V"));
    edit_sec.items.push_back(DropdownItem::Separator());
    edit_sec.items.push_back(item("Find in File", "editor.action.find"));
    edit_sec.items.push_back(item("Replace in File", "editor.action.replace"));
    edit_sec.items.push_back(item("Search in Files", "workbench.action.searchInFiles"));
    edit_sec.items.push_back(DropdownItem::Separator());
    edit_sec.items.push_back(item("Select All", "editor.action.selectAll", "Ctrl+A"));
    edit_sec.items.push_back(item("Select Line", "editor.action.selectLine"));
    edit_sec.items.push_back(item("Format Document", "editor.action.format"));
    edit_sec.items.push_back(item("Edit with AI...", "editor.action.aiEdit"));
    sections.push_back(std::move(edit_sec));
  }

  // 3. View
  {
    DropdownSection view_sec;
    view_sec.title = "View";
    view_sec.items.push_back(item("Command Palette...", "workbench.action.commandPalette"));
    view_sec.items.push_back(DropdownItem::Separator());
    view_sec.items.push_back(item("Toggle Primary Sidebar", "workbench.action.toggleSidebar"));
    view_sec.items.push_back(item("Toggle Minimap", "workbench.action.toggleMinimap"));
    view_sec.items.push_back(item("Toggle Word Wrap", "editor.action.toggleWordWrap"));
    view_sec.items.push_back(item("Toggle Vim Mode", "workbench.action.toggleVimMode"));
    view_sec.items.push_back(DropdownItem::Separator());
    view_sec.items.push_back(item("Split Editor Right", "workbench.action.splitEditorRight"));
    view_sec.items.push_back(item("Split Editor Down", "workbench.action.splitEditorDown"));
    view_sec.items.push_back(item("Close Active Split", "workbench.action.closeActiveSplit"));
    view_sec.items.push_back(DropdownItem::Separator());
    view_sec.items.push_back(item("Source Control", "git.openSidebar"));
    view_sec.items.push_back(item("Debugger", "workbench.action.debug.openSidebar"));
    view_sec.items.push_back(item("SQLite Explorer", "workbench.action.openSqlite"));
    view_sec.items.push_back(item("Feature Roadmap", "workbench.action.openRoadmap"));
    sections.push_back(std::move(view_sec));
  }

  // 4. Go
  {
    DropdownSection go_sec;
    go_sec.title = "Go";
    go_sec.items.push_back(item("Switch File...", "workbench.action.toggleFuzzySwitcher"));
    go_sec.items.push_back(item("Semantic Code Search...", "workbench.action.aiSearch"));
    go_sec.items.push_back(DropdownItem::Separator());
    go_sec.items.push_back(item("Go to Definition", "editor.action.goToDefinition"));
    go_sec.items.push_back(item("Go to Declaration", "editor.action.goToDeclaration"));
    go_sec.items.push_back(item("Go to Implementation", "editor.action.goToImplementation"));
    go_sec.items.push_back(item("Go to Type Definition", "editor.action.goToTypeDefinition"));
    go_sec.items.push_back(item("Find All References", "editor.action.findReferences"));
    go_sec.items.push_back(DropdownItem::Separator());
    go_sec.items.push_back(item("Go to Problem...", "workbench.actions.view.problems"));
    go_sec.items.push_back(item("Next Problem", "editor.action.marker.next"));
    go_sec.items.push_back(item("Previous Problem", "editor.action.marker.prev"));
    go_sec.items.push_back(DropdownItem::Separator());
    go_sec.items.push_back(item("Next Change", "merge.nextConflict"));
    go_sec.items.push_back(item("Previous Change", "merge.previousConflict"));
    go_sec.items.push_back(DropdownItem::Separator());
    go_sec.items.push_back(item("Navigate Back", "workbench.action.navigateBack"));
    go_sec.items.push_back(item("Navigate Forward", "workbench.action.navigateForward"));
    sections.push_back(std::move(go_sec));
  }

  // 5. Terminal
  {
    DropdownSection term_sec;
    term_sec.title = "Terminal";
    term_sec.items.push_back(item("Toggle Terminal", "workbench.action.toggleTerminal"));
    term_sec.items.push_back(item("New Terminal Tab", "workbench.action.newTerminal"));
    term_sec.items.push_back(item("Close Active Terminal", "workbench.action.closeTerminal"));
    term_sec.items.push_back(DropdownItem::Separator());
    term_sec.items.push_back(item("Start / Continue Debugging", "workbench.action.debug.start"));
    term_sec.items.push_back(item("Stop Debugging", "workbench.action.debug.stop"));
    term_sec.items.push_back(item("Restart Debugging", "workbench.action.debug.restart"));
    term_sec.items.push_back(item("Toggle Breakpoint", "workbench.action.debug.toggleBreakpoint"));
    sections.push_back(std::move(term_sec));
  }

  // 6. Help
  {
    DropdownSection help_sec;
    help_sec.title = "Help";
    help_sec.items.push_back(item("Welcome / Home", "workbench.action.openHome"));
    help_sec.items.push_back(item("Keyboard Shortcuts", "workbench.action.openKeybindings"));
    help_sec.items.push_back(item("Feature Roadmap", "workbench.action.openRoadmap"));
    help_sec.items.push_back(item("Settings", "workbench.action.openSettings"));
    sections.push_back(std::move(help_sec));
  }

  return sections;
}
