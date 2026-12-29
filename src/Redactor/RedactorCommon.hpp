#pragma once

#include "Basics/Types.hpp"
#include "TextEngine/Buffer.hpp"
#include "UI/TextInput.hpp"
#include <string>
#include <vector>

// Shared enums and structs used by both Redactor and RedactorWindow

enum class SidebarViewKind
{
  HOME,
  FILE_TREE,
  GIT,
  DOCTOR,
  EXTENSIONS,
  SEARCH,
  SQLITE,
  DEBUGGER,
  AGENT,
  OUTLINE,
  REFERENCES, // results of Find All References; shown on demand, not in the toolbar
  PULLS,
  ROADMAP,
  SETTINGS,
  PLUGIN_PANEL // a sidebar panel a plugin declared; RedactorWindow::plugin_panel says which
};

// The name a view is saved and configured under ("file_tree", "doctor", ...). Defined in SessionStorage.cpp.
const char *SidebarKindToString(SidebarViewKind kind);

// One icon on the activity bar: a built-in view or an extension's panel.
struct SidebarEntry
{
  std::string id;    // what sidebar_hidden and sidebar_order name it by: SidebarKindToString, or the panel key
  std::string title;
  std::string icon;  // image resource
  SidebarViewKind kind = SidebarViewKind::FILE_TREE; // PLUGIN_PANEL for an extension's panel
  std::string panel; // the panel key ("<plugin>/<panel id>") it shows, if a panel (Source Control, SQLite are too)
};

enum class FilePickerMode
{
  NONE,
  OPEN_FILE,
  OPEN_FOLDER
};

struct FilePickerState
{
  FilePickerMode mode = FilePickerMode::NONE;
  std::string current_dir = ".";
  TextInput path_input;
  IZ selected_index = 0;
};

struct ErrorPopup
{
  std::string title;
  std::string msg;
};

struct ErrorView
{
  std::vector<ErrorPopup> errors;

  inline void Error(std::string title, std::string msg) {
    errors.push_back({title, msg});
  }
};

struct AiEditState
{
  bool open = false;
  TextInput input;
  std::string instruction;
  std::string original_code;
  std::string proposed_code;
  BufferRange target_range;
  uint64_t request_id = 0;
  bool is_generating = false;
  bool show_diff_preview = false;
};

struct ClaudeSelectionInfo {
  std::string file;
  bool has_file = false;
  int start_line = 0, start_col = 0, end_line = 0, end_col = 0;
  std::string text;
};
