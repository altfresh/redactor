// Standalone end-to-end proof for the Redactor AT-SPI backend.
// Builds a small accessibility tree (Application > Window > editor) over a real
// Buffer, registers it on the a11y bus, and pumps D-Bus so a screen-reader-style
// client (pyatspi) can query role, name, text, caret and word boundaries.

#include "A11y/A11y.hpp"
#include "A11y/AccText.hpp"
#include "TextEngine/Buffer.hpp"
#include <cstdio>
#include <unistd.h>

int main()
{
  // A small source file as the editor content.
  Buffer buf;
  const char *code =
      "int main(void) {\n"
      "    int count = 0;\n"
      "    return count;\n"
      "}\n";
  buf.Insert(BufferCurs{0, 0}, code);

  // Caret on line 2 (0-based line 1), column 8 -> inside "count".
  AccPlainCaret caret;
  caret.caret = BufferCurs{1, 8};
  caret.anchor = BufferCurs{1, 8};

  AccText text(&buf, &caret);

  // Build the tree.
  AccTree tree;
  const U64 ROOT = 1, WINDOW = 2, EDITOR = 3, PALETTE_BTN = 4;
  tree.root = ROOT;
  tree.focused = EDITOR;

  AccNode app;
  app.id = ROOT; app.parent = 0; app.role = AccRole::Application;
  app.name = "Redactor";
  app.states = ACC_ENABLED | ACC_VISIBLE | ACC_SHOWING;
  app.children = {WINDOW};
  tree.nodes[ROOT] = app;

  AccNode win;
  win.id = WINDOW; win.parent = ROOT; win.role = AccRole::Window;
  win.name = "main.c \xe2\x80\x94 Redactor";
  win.states = ACC_ENABLED | ACC_VISIBLE | ACC_SHOWING | ACC_ACTIVE;
  win.bounds = {0, 0, 1200, 800};
  win.children = {EDITOR, PALETTE_BTN};
  tree.nodes[WINDOW] = win;

  AccNode ed;
  ed.id = EDITOR; ed.parent = WINDOW; ed.role = AccRole::MultilineText;
  ed.name = "main.c";
  ed.states = ACC_EDITABLE | ACC_MULTILINE | ACC_FOCUSABLE | ACC_FOCUSED |
              ACC_ENABLED | ACC_VISIBLE | ACC_SHOWING;
  ed.bounds = {40, 60, 1000, 700};
  ed.text = &text;
  tree.nodes[EDITOR] = ed;

  AccNode btn;
  btn.id = PALETTE_BTN; btn.parent = WINDOW; btn.role = AccRole::PushButton;
  btn.name = "Command Palette";
  btn.states = ACC_FOCUSABLE | ACC_ENABLED | ACC_VISIBLE | ACC_SHOWING;
  btn.bounds = {1040, 10, 150, 30};
  btn.actions = {"activate"};
  btn.action_cookie = 0xC0FFEE;
  tree.nodes[PALETTE_BTN] = btn;

  Box<A11yBridge> bridge = A11yCreateAtSpi("Redactor");
  if (!bridge)
  {
    fprintf(stderr, "HARNESS: AT-SPI bridge unavailable (no a11y bus)\n");
    return 2;
  }
  bridge->SetTree(&tree);
  fprintf(stderr, "HARNESS: registered=%d — serving for 20s\n", bridge->Active() ? 1 : 0);
  fflush(stderr);

  // Pump D-Bus for ~20 seconds so the client can query.
  for (int i = 0; i < 2000; i++)
  {
    bridge->Pump();
    usleep(10 * 1000);  // 10ms
  }
  return 0;
}
