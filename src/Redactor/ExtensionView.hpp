#pragma once

// An extension's page, opened from the Extensions panel: its name with
// Activate/Deactivate, and its README.md rendered (not editable).

#include "Redactor/MarkdownView.hpp"
#include <filesystem>
#include <string>
#include <unordered_map>

struct RedactorWindow;
struct UiBuilder;
struct Editor;

struct ExtensionView {
  struct Readme
  {
    std::string text;
    std::filesystem::file_time_type modified;
  };
  // By extension name; read again when the file changes.
  std::unordered_map<std::string, Readme> readmes;
  // How far each page is scrolled, by extension name. The scroll column's
  // own state is dropped a few frames after its tab is hidden, so switching
  // tabs and back would start it at the top again.
  std::unordered_map<std::string, F32> scroll_y;
  MarkdownView markdown;

  // Draws the page of `editor` (an is_extension_detail tab) filling a leaf
  // `width` layout units wide.
  void Draw(RedactorWindow &window, UiBuilder &ui, Editor &editor, F32 width);
};
