#pragma once

#include "Basics/Box.hpp"
#include "Terminal/TerminalUI.hpp"
#include "TextEngine/ContentView.hpp"

struct Editor;
struct RedactorWindow;
enum class DockSplitDirection;

// A terminal in a tab of the editor area, so it can go in any split pane,
// next to files. The panel's terminals are RedactorWindow::terminals.
struct TerminalView : ContentView
{
  static constexpr ContentKind KIND = ContentKind::TERMINAL;

  Box<TerminalUI> term;

  explicit TerminalView(Box<TerminalUI> t) : ContentView(KIND), term(std::move(t)) {}
  auto Draw(Editor &editor, Rect view, GfxBuilder &gfx, ResourcePack &res) -> void override;
  auto Event(Editor &editor, SDL_Event &event, ResourcePack &res) -> bool override;
};

// The terminal view of a tab, or null when it shows something else.
auto TerminalViewOf(const Editor *editor) -> TerminalView *;
auto TerminalTabTitle(const TerminalView &view) -> std::string;

// Opens a shell in a tab of the active pane, or, with a direction, in a new
// pane split off it, and gives it the keyboard.
void OpenTerminalTab(RedactorWindow &window);
void OpenTerminalSplit(RedactorWindow &window, DockSplitDirection direction);
// Closes the tabs whose shell exited.
void CloseExitedTerminalTabs(RedactorWindow &window);
