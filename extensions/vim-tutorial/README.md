# Vim Tutorial

Opens a Vim tutorial in a new scratch buffer, to practice on. It goes through every command Redactor's Vim mode has.

## Usage

1. Turn on **Vim Mode** in Settings. The lessons need it.
2. Run **Vim Tutorial: Start** from the command palette (Ctrl+Shift+P).
3. Follow the lessons in the buffer that opens. The lines marked `--->` are for practice.

The buffer is a scratch copy. Edit it freely, and close it without saving when you're done.

## Lessons

1. Moving and editing: `h` `j` `k` `l`, `x`, `i`, `a`, `A`, `I`
2. Deleting: `dw`, `d$` `D`, motions (`w` `b` `e` `0` `^` `$`), counts, `dd`, `u` and Ctrl+R
3. Putting, replacing and changing: `p` `P`, `r`, `cw`, `c$` `C`, `cc` `S`, `s`, `~`, `J`
4. Moving around and searching: `G` `gg` `123G`, Ctrl+D Ctrl+U, `/` `?` `n` `N`, `*` `#`, `%`, `f` `F` `t` `T`
5. Opening lines, copying and repeating: `o` `O`, `yw` `yy` `Y` `y$`, `>>` `<<`, `.`
6. Text objects: `iw` `aw`, quotes, brackets, with `d` `c` `y`
7. Visual mode: `v`, `V`, selecting text objects
8. Macros: `qa` ... `q`, `@a`, `3@a`
9. Commands: `:w` `:q` `:wq` `:e` `:sp` `:vsp` `:123` `:noh`, and the Vim preset's Ctrl+W window keys

The tutor ends with a summary of every command, and what Vim mode doesn't have yet.

## How it works

It's an [Umka](https://github.com/vtereshkov/umka-lang) plugin (`main.um`). It opens the tutorial text (a backtick string) with `editor::newBuffer()` and says so with `commands::notifyInfo()`. The full host API is in `docs/UMKA_PLUGIN_API.md`.

Every `--->` exercise is played through the Vim engine by `tests/test_vim_keys.cpp`, which also checks the exercise is still in `main.um`. Change the two together.
