# Vim Tutorial

Opens a short Vim tutorial in a new scratch buffer, to practice on.

## Usage

1. Turn on **Vim Mode** in Settings. The lessons need it.
2. Run **Vim Tutorial: Start** from the command palette (Ctrl+Shift+P).
3. Follow the lessons in the buffer that opens. The lines marked `--->` are for practice.

The buffer is a scratch copy. Edit it freely, and close it without saving when you're done.

## Lessons

1. Moving the cursor: `h` `j` `k` `l`
2. Deleting characters: `x`
3. Deleting words: `dw`
4. Inserting text: `i`, then `Esc`
5. Appending text: `a`, then `Esc`

## How it works

It's an [Umka](https://github.com/vtereshkov/umka-lang) plugin (`main.um`). It opens the tutorial text with `editor::newBuffer()` and says so with `commands::notifyInfo()`. The full host API is in `docs/UMKA_PLUGIN_API.md`.
