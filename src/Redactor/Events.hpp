#pragma once

#include "Basics/Types.hpp"
#include <string>
#include <vector>

struct FileOpened
{
  std::string path;
  std::string content;
};

struct FileClosed
{
  std::string path;
};

struct FileSaved
{
  std::string path;
};

struct TextChanged
{
  std::string path;
  I32 from;
  I32 to;
};

struct CursorMoved
{
  std::string path;
  I32 line;
  I32 col;
};

struct CompletionRequested
{
  std::string path;
  I32 line;
  I32 col;
};

struct CompletionResults
{
  std::string path;
  std::vector<std::string> completions;
};

struct Diagnostics
{
  std::string path;
  struct Diagnostic {
    I32 line;
    I32 col;
    I32 end_col;
    std::string message;
    std::string severity;
  };
  std::vector<Diagnostic> diagnostics;
};

struct EditorClosed
{
  I32 tab_index;
};

struct EditorFocused
{
  std::string path;
};

struct SelectionChanged
{
  std::string path;
  I32 from_line;
  I32 from_col;
  I32 to_line;
  I32 to_col;
};

struct DocumentTypeDetected
{
  std::string path;
  std::string doc_type;
};

struct ThemeChanged
{
  std::string theme_name;
};

struct ConfigReloaded
{
};
