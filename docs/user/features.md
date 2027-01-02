# Editor Features

Redactor is designed to be a blazingly fast, lightweight, and extensible text editor. Here is an overview of its core capabilities and how to use them.

## Core Editing
- **High Performance:** Custom immediate-mode UI rendering ensures 60+ FPS, minimal latency, and instant startup times.
- **Multiple Cursors:** Edit multiple lines at once. (Use `Ctrl+D` to select next occurrence, or `Ctrl+Shift+L` to select all occurrences).
- **Line Editing:** Move a line with `Alt+Up/Down`, copy it with `Shift+Alt+Up/Down`, delete it with `Ctrl+Shift+K`, and open a new line below or above with `Ctrl+Enter` / `Ctrl+Shift+Enter`. `Ctrl+Backspace` and `Ctrl+Delete` delete a word. Enter keeps the line's indentation in every file.
- **Join Lines:** `Ctrl+J` joins the cursor's line with the next (or every line a selection spans), at each cursor: the line break and the next line's indentation become one space. The emacs keymap preset leaves it unbound (palette only).
- **Large Files:** A file over 20 MiB (`large_file_threshold` under `[editor]` in `redactor.toml`, in bytes; `0` for no limit), or one with a line longer than 256 KiB, opens without syntax highlighting, folding, the change gutter and the language server, so it opens, scrolls and edits quickly: only what is on screen is drawn.
- **Indent, Brackets and Folding:** `Ctrl+]` / `Ctrl+[` indent and outdent whole lines; `Ctrl+Shift+\` jumps to the matching bracket; `Ctrl+Shift+[` / `Ctrl+Shift+]` fold and unfold the block at the cursor, and `Ctrl+K Ctrl+0` / `Ctrl+K Ctrl+J` fold and unfold everything.
- **Sticky Scroll and Breadcrumbs:** Scrolled into a block (a class, a function, an `if`), its first line stays pinned at the top of the editor, up to five levels deep, so you can see what you are in; click a pinned line to go to it. A bar above the text shows the file's path in the project and the blocks around the cursor; click a block to go to its first line. Both are on by default: turn them off in Settings (or `sticky_scroll` and `breadcrumbs` under `[editor]` in `redactor.toml`), or for one editor with **Toggle Sticky Scroll** and **Toggle Breadcrumbs**.
- **Whitespace and Indent Guides:** Settings (or `show_whitespace` and `indent_guides` under `[editor]` in `redactor.toml`) can draw faint marks over spaces and tabs, and a guide at each level of indentation. The commands **Toggle Show Whitespace** and **Toggle Indent Guides** switch them for one editor. Word wrap, auto-close pairs and these now also apply to editors opened later, not just the ones open when you changed them.
- **Spellcheck:** Misspelled words are underlined in text files, in Markdown (not its code or link targets) and in the comments of code files. Words come from the system dictionary (`/usr/share/dict/words`, where there is one) and your own `dictionary.txt` next to `redactor.toml`. **Spellcheck: Suggest Corrections** opens the quick-fix menu on the word at the cursor, with corrections and **Add to dictionary**; **Spellcheck: Next/Previous Misspelling** move between them. Turn it off in Settings, with `spellcheck = false` under `[editor]`, or for one editor with **Toggle Spellcheck**.
- **Bookmarks:** `Ctrl+F2` sets or clears a bookmark on the cursor's line (a bar at the gutter's left edge); `Ctrl+K Ctrl+N` / `Ctrl+K Ctrl+P` jump to the next and previous one, wrapping around. **Go to Bookmark...** lists the bookmarks of every open file, and **Clear Bookmarks** removes them. A bookmark stays with its line as lines are added or removed above it, and is kept with the session.
- **Go to Line:** `Ctrl+G`, then a number (`42`) or a line and column (`42:5`).
- **Hex View:** A file that isn't text (it has a NUL byte, or isn't UTF-8) opens as a read-only hexdump instead of being handed to another app; a big one is read only as far as you scroll. Arrow keys, Home/End and Page Up/Down move a byte cursor (Shift selects, `Ctrl+C` copies the selected bytes as hex), the status bar shows the byte's offset and value, and `Ctrl+G` takes an offset (`64` or `0x40`). **Reopen Editor as Hex** shows any saved file this way, and **Reopen Editor as Text** goes back.
- **Find and Replace:** `Ctrl+F` / `Ctrl+H`, with toggles for match case (`Aa`), whole word (`W`) and regular expressions (`.*`). Regular expressions use JavaScript syntax and can match across lines (`\n`; `^` and `$` match at each line's edge; `.` stops at the end of a line, so use `[\s\S]` to cross it). A replacement can use `$1`, `$<name>` and `$&`.
- **Replace in Files:** In Search in Files (`Ctrl+Shift+F`) with a folder set, type a replacement and choose **Preview Replace** to see every changed line before and after, then **Apply**. Files open in an editor are changed there as one undo step and left unsaved; other files are written, unless they changed since the preview.
- **Saving:** Settings can trim trailing whitespace and add a final newline on save, and **Autosave** can write files after a pause or when the window loses focus (`editor.autosave` in `redactor.toml`: `off`, `after_delay`, `on_focus_change`). Autosave writes the text as it is and never overwrites a file that changed on disk.
- **Printing:** **File > Print...** (`Ctrl+Alt+P`) opens the file in your browser as a page ready to print, with line numbers, light syntax colors whatever the theme, and long lines wrapped; the browser's print dialog does the rest (and can save a PDF). With text selected, only the selection prints. A Markdown file prints rendered, its fenced code blocks colored by their language. **File > Export as HTML...** saves the same page to a file.
- **EditorConfig:** A `.editorconfig` file is read for `indent_style`, `indent_size`, `end_of_line`, `trim_trailing_whitespace` and `insert_final_newline`, and takes priority over the settings for the files it covers.
- **Vim Mode:** Toggle Vim emulation in the settings to use standard Vim keybindings for movement and editing.
- **Tree-sitter Highlighting:** Accurate, syntax-aware code highlighting for over 15 languages, including C/C++, JS/TS, Python, Rust, Go, and more.
- **File Management:** Split panes, drag-and-drop file moving, fuzzy file switcher (`Ctrl+P`), and a command palette (`Ctrl+Shift+P`).

## Learning to Code: Umka Lessons
The **Lessons** panel turns an Umka course into rustlings-style lessons. **Start the Umka course** copies the one that comes with the editor to `~/redactor-courses/umka` and opens it (run it again later and it opens what you left); or open the folder of any course (one with an `exercises.json`). Each exercise is a small program with work left in it: the panel shows the task, **Open** takes you to the file, and saving it (or **Check**) runs it with the Umka interpreter that ships with the editor and compares the output with what the exercise expects. **Hint**, **Explain** and **Show the solution** (after a failed check) are there when you are stuck, and what you have finished is remembered. Nothing needs to be installed.

## Language Server Protocol (LSP)
Redactor provides rich IDE features out of the box via LSP:
- Auto-completion
- Go to Definition / Declaration / Implementation
- Hover for Documentation (`Ctrl+K Ctrl+I`)
- Rename and Code Actions
- Inline Diagnostics and Error Highlighting

Language servers (like `clangd`, `vtsls`, `pyright`, `rust-analyzer`) are automatically launched based on your project files. You can configure them in `redactor.toml`.

## Built-in Terminal
No need to switch to another window! Redactor includes a fully featured terminal emulator:
- Supports 24-bit RGB colors, mouse reporting, and scrollback search.
- Tab management with drag-to-reorder.
- Can be launched standalone via `redactor --terminal`.
- **Terminals in panes:** besides the panel, a terminal can be a tab of the editor area, in any split next to your files. `Ctrl+Alt+Enter` opens one in a new pane to the right, `Ctrl+Shift+Alt+Enter` below, and **Terminal: Open in Editor Area** in the current pane. In one, `Ctrl+Shift+Left/Right` moves between panes, `Ctrl+Shift+T` opens another tab and `Ctrl+Shift+W` closes it; other keys go to the shell. The tab closes when its shell exits. Saved sessions don't keep these terminals.

### Desktop mode
`redactor --desktop [dir]` is a home screen made of terminal panes: fullscreen, without a title bar or menus. It starts on Home, where **New Terminal** opens a shell in `dir` (so does `Ctrl+Alt+Enter`). The folder isn't opened as a project, so a home folder of any size starts at once; **Open Folder** opens one. On Wayland it runs natively rather than through XWayland (set `SDL_VIDEO_DRIVER` to choose). It runs on top of your window manager, which still handles other apps, monitors and screen locking. Split it with the keys above, open files with the command palette (`Ctrl+Shift+P`), show the sidebar with **Toggle Primary Sidebar**, and leave with **Close Window**. In Sway, `exec redactor --desktop ~` starts it at login.

It goes well with the **Hacker** theme (Settings, or `theme = "hacker"` in `redactor.toml`): green phosphor on black, for the editor, the terminal and the interface.

## AI Integration
Redactor is built for the AI era:
- **Inline Completions:** Get ghost-text suggestions from local or cloud LLMs.
- **Agent Panel:** Chat with a coding agent (like Claude) directly in the editor. The agent can read your files, understand the context, and propose changes.
- **Diff & Review:** AI edits are presented in a beautiful 3-pane merge editor or review tab. Accept or reject changes hunk-by-hunk.
- **Semantic Code Search:** Fast embedding-based code search using fast hash projection and SQLite FTS5.

## Debugging (DAP)
A built-in Debug Adapter Protocol client allows you to step through code, set breakpoints (`F9`), and inspect variables directly in the editor. (Supports `lldb-dap`, `debugpy`, `dlv`, etc.)

## Git Integration
A source control sidebar allows you to easily stage/unstage files, commit changes, view diffs, and check file history and blame without leaving the editor.

## SQLite Database Explorer
Redactor includes a built-in SQLite client and interactive SQL query scratchpad:
- **Automatic File Association:** Opening any `.db`, `.sqlite`, `.sqlite3`, or SQLite-header file from the file tree, quick-open picker (`Ctrl+P`), or drag-and-drop seamlessly connects to the database, opens the SQLite sidebar, and launches a query tab instead of opening binary data.
- **Standalone Mode:** Launch directly as a dedicated database tool via `redactor --sqlite [optional_db_file]`.
- **Database Explorer:** Browse tables, schema definitions, columns, primary keys, and indices directly in the sidebar.
- **Interactive Query Scratchpad:** Execute SQL queries with `Ctrl+Enter`, view tabular results with column sorting, and check execution performance.
- **Data Export:** Export query results to CSV or JSON (`SQLite: Export Query Results as CSV/JSON`); you choose where the file goes.

