#pragma once

#include "UI/Builder.hpp"
#include <string>
#include <string_view>
#include <vector>

struct CommandRegistry;
struct CommandContext;
struct Keymap;
struct HighlightScopes;

struct DropdownItem
{
  bool is_separator = false;
  std::string label;
  std::string command_id;
  std::string shortcut;
  bool enabled = true;

  static auto Action(std::string_view label, std::string_view command_id,
                     std::string_view shortcut = "", bool enabled = true) -> DropdownItem;
  static auto Separator() -> DropdownItem;
};

struct DropdownSection
{
  std::string title;
  std::vector<DropdownItem> items;
  F32 button_x = 0.0f;
  F32 button_y = 0.0f;
  U64 button_hash = 0;
};

struct MenuBarState
{
  int active_menu = -1;
  int selected_item = -1;
  bool closing = false;
  U64 dropdown_panel_hash = 0;
  U64 keymap_generation = 0; // of the Keymap `sections`' shortcuts came from
  std::vector<DropdownSection> sections;

  auto IsOpen() const -> bool;
  void OpenMenu(int index, bool select_first = false);
  void Close();
  void NextMenu();
  void PrevMenu();
  void NextItem();
  void PrevItem();
  auto GetSelectedItem() const -> const DropdownItem *;
  void UpdateSections(std::vector<DropdownSection> new_sections);
};

struct DropdownMenu
{
  UiBuilder &ui;
  const HighlightScopes *hl = nullptr;
  U64 panel_hash = 0;

  DropdownMenu(UiBuilder &ui, const HighlightScopes *hl = nullptr, F32 min_width = 240.0f);
  ~DropdownMenu();

  auto AddItem(const DropdownItem &item, int item_index, int &selected_index) -> bool;
  void AddSeparator();
};

// The item's shortcut is the command's binding in `keys`, else `key_hint`: a
// key the editor handles itself (Ctrl+C), shown but not bound.
auto ResolveCommandDropdownItem(std::string_view label, std::string_view command_id,
                                const CommandRegistry &commands, const Keymap &keys,
                                const CommandContext &ctx, std::string_view key_hint = "") -> DropdownItem;

auto BuildDefaultMenuBar(const CommandRegistry &commands, const Keymap &keys,
                         const CommandContext &ctx, size_t window_count = 1) -> std::vector<DropdownSection>;
