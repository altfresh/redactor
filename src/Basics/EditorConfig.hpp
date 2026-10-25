#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

// The settings of https://editorconfig.org that Redactor uses, for one file.
// A property that no section gave (or that was "unset") stays empty.
struct EditorConfigProps
{
  std::optional<bool> indent_tabs;               // indent_style: tab (true) or space (false)
  std::optional<int> indent_size;                // columns per level; 0 for "tab" (use tab_width)
  std::optional<int> tab_width;
  std::optional<std::string> end_of_line;        // "lf", "crlf" or "cr"
  std::optional<bool> trim_trailing_whitespace;
  std::optional<bool> insert_final_newline;
};

// Whether `glob` (the text of a [section]) covers `relative_path`, a path
// with '/' separators relative to the .editorconfig's directory. Without a '/'
// the glob is for the file name, in any directory; with one it is anchored at
// that directory. * stays in a directory, ** crosses them, ? is one character,
// [abc] [a-z] [!abc] one of a set, {a,b} and {1..3} choices; \ escapes.
bool EditorConfigGlobMatch(std::string_view glob, std::string_view relative_path);

// Reads one .editorconfig's `text` and applies the sections that cover
// `relative_path` to `props`, in order, so a later section beats an earlier
// one. `root` is set to whether the file says root = true. Keys and values
// are case-insensitive; unknown keys, bad values and junk lines are skipped.
void ApplyEditorConfigText(EditorConfigProps &props, std::string_view text, std::string_view relative_path, bool &root);

// What the .editorconfig files above `file` say about it: from the topmost
// one down to the nearest, which wins, stopping the climb at one with
// root = true. Reads the files each time, so edits count at once.
EditorConfigProps EditorConfigFor(const std::filesystem::path &file);
