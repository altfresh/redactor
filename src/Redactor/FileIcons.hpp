#pragma once

#include "Basics/FS.hpp"
#include "Basics/Types.hpp"
#include <string_view>
#include <string>

struct FileIconInfo
{
  std::string_view icon_id;
  Rgba color;
};

inline auto GetFileIcon(std::string_view filename, bool is_directory = false, bool is_open = false) -> FileIconInfo
{
  if (is_directory) {
    if (is_open) {
      return {"img.icons.open_dir", 0xE8B84BFF}; // Gold/Yellow open folder
    } else {
      return {"img.icons.open_dir", 0xD6A838FF}; // Gold/Yellow closed folder
    }
  }

  std::string ext = std::filesystem::path(filename).extension().string();
  if (ext == ".cpp" || ext == ".cxx" || ext == ".cc" || ext == ".c") {
    return {"img.icons.open_file", 0x5C9CD6FF}; // C/C++ Blue
  } else if (ext == ".hpp" || ext == ".h" || ext == ".hxx" || ext == ".hh") {
    return {"img.icons.open_file", 0x9B59B6FF}; // Header Purple
  } else if (ext == ".ts" || ext == ".tsx") {
    return {"img.icons.open_file", 0x3178C6FF}; // TS Blue
  } else if (ext == ".js" || ext == ".jsx" || ext == ".mjs" || ext == ".cjs") {
    return {"img.icons.open_file", 0xF7DF1EFF}; // JS Yellow
  } else if (ext == ".html" || ext == ".htm") {
    return {"img.icons.open_file", 0xE34F26FF}; // HTML Orange/Red
  } else if (ext == ".css" || ext == ".scss" || ext == ".less") {
    return {"img.icons.open_file", 0x264DE4FF}; // CSS Blue
  } else if (ext == ".json") {
    return {"img.icons.open_file", 0xFBC02DFF}; // JSON Gold
  } else if (ext == ".toml" || ext == ".yaml" || ext == ".yml" || ext == ".ini") {
    return {"img.icons.open_file", 0x9C27B0FF}; // Config Purple
  } else if (ext == ".md" || ext == ".markdown") {
    return {"img.icons.open_file", 0x42A5F5FF}; // Markdown Light Blue
  } else if (ext == ".wasm" || ext == ".wat") {
    return {"img.icons.open_file", 0x654FF0FF}; // WebAssembly Purple
  } else if (ext == ".db" || ext == ".sqlite" || ext == ".sqlite3") {
    return {"img.icons.sqlite", 0x4CAF50FF}; // SQLite Database Green
  } else if (ext == ".txt" || ext == ".log") {
    return {"img.icons.open_file", 0xCCCCCCFF}; // Text Grey
  }

  return {"img.icons.open_file", 0xAAAAAAFF}; // Default file icon
}
