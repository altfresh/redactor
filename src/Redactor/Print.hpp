#pragma once

// Printing: the active editor's text as a self-contained HTML page (print
// colors, line numbers, the file's name as a header, print CSS), which File:
// Print opens in the browser for its print dialog, and File: Export as HTML
// writes where the user picks.

#include <string>

struct Editor;
struct RedactorApp;
struct RedactorWindow;

struct PrintOptions
{
  bool line_numbers = true;
  bool selection_only = false;  // with a selection, only it; with none, everything
  int tab_size = 4;
  bool render_markdown = true;  // a Markdown file as the reader sees it, not its source
  bool auto_print = true;       // a script calling window.print() once the page loads
  std::string title;            // empty: the file's name, or "Untitled"
};

// The whole page, <!doctype html> to </html>. The syntax colors are the
// light theme's whatever the app's theme is, since paper is white.
auto RenderPrintHtml(Editor &editor, const PrintOptions &options) -> std::string;

// The options the commands print with: the editor settings, and the
// selection alone when the active editor has one.
auto PrintOptionsFor(RedactorWindow &window) -> PrintOptions;

// "file://" and the path, with a drive letter as file:///C:/... and the
// characters a URL can't hold percent-encoded.
auto FileUrl(const std::string &path) -> std::string;

// workbench.action.print and workbench.action.exportHtml.
void RegisterPrintCommands(RedactorApp &app);
