# Tree Sitter Pack

Syntax highlighting with [Tree-sitter](https://tree-sitter.github.io/). Each file is parsed as you type, so highlighting follows the code's real structure rather than line-by-line patterns.

## Languages

| Language | Files |
|---|---|
| C / C++ | `.c` `.h` `.cpp` `.hpp` `.cc` `.cxx` |
| TypeScript / JavaScript | `.ts` `.tsx` `.mts` `.js` `.jsx` `.mjs` |
| Python | `.py` `.pyw` `.pyi` |
| Rust | `.rs` |
| Diff / patch | `.patch`, and `diff` code blocks in Markdown (`.diff` files open in the built-in diff viewer) |
| Go | `.go` |
| PHP | `.php` `.phtml` `.phps` `.php3`-`.php8` |
| Bash | `.sh` `.bash` |
| HTML | `.html` `.htm` |
| CSS | `.css` |
| SCSS | `.scss` |
| Astro | `.astro` |
| JSON | `.json` `.jsonc` |
| TOML | `.toml` |
| SQL | `.sql` |
| Markdown | `.md` `.markdown` |

## Languages inside languages

- **Astro:** the frontmatter and `<script>` tags are highlighted as TypeScript, and `<style>` as CSS, or as SCSS with `<style lang="scss">`.
- **Markdown:** inline formatting (emphasis, code spans, links) has its own grammar, `markdown-inline`. Fenced code blocks in rendered Markdown are highlighted by their tag, a language name or file extension. Aliases work too: `c++`, `javascript`, `shell`, `zsh`, `golang`, `python3`.

## Colors

The highlights name scopes like `keyword`, `string` and `function`. Your theme's `editor.scope.*` colors paint them. To change one, set it under `[colors]` in `redactor.toml`:

```toml
[colors]
"editor.scope.keyword" = "#C678DD"
```

## Files

Each language folder holds the queries for it:

- `highlights.scm`: which parts of the tree get which scope.
- `injections.scm` (Astro only, so far): which parts another language highlights.

The grammars themselves are compiled into Redactor (`vendored/tree-sitter-*`).

## Adding a language

1. Vendor the grammar under `vendored/`.
2. In `CMakeLists.txt`, add an `add_tree_sitter_grammar()` call and an entry in `TREE_SITTER_GRAMMARS`.
3. Add a row to the language table in `src/Ext/Treesitter.cpp`, with its file extensions.
4. Add `extensions/treesitter/<language>/highlights.scm`, and an `injections.scm` if the language embeds others.
