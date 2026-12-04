#pragma once

// An extension's page, opened from the Extensions panel: its name with
// Activate/Deactivate, and its README.md rendered (not editable).

#include "Redactor/MarkdownView.hpp"
#include <filesystem>
#include <string>
#include <unordered_map>

struct RedactorWindow;
struct RedactorApp;
struct UiBuilder;
struct Editor;

// Turns a plugin on or off and saves the choice (extensions_enabled /
// extensions_disabled in the config), so it holds after a restart. Returns
// whether the plugin is on afterwards: one whose script fails to load stays off.
bool SetExtensionEnabled(RedactorApp &app, const std::string &name, bool enabled);

struct ExtensionView {
  struct Readme
  {
    std::string text;
    std::filesystem::file_time_type modified;
  };
  // By extension name; read again when the file changes.
  std::unordered_map<std::string, Readme> readmes;
  MarkdownView markdown;
  // A "#section" link was clicked on `jump_page`: scroll to that heading
  // next frame. Empty slug: none.
  std::string jump_page, jump_slug;

  // Draws the page of `editor` (an is_extension_detail tab) filling a leaf
  // `width` layout units wide.
  void Draw(RedactorWindow &window, UiBuilder &ui, Editor &editor, F32 width);
};
