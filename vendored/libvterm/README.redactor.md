# libvterm 0.3.3

From <https://www.leonerd.org.uk/code/libvterm/libvterm-0.3.3.tar.gz>
(SHA-256 `09156f43dd2128bd347cbeebe50d9a571d32c64e0cf18d211197946aff7226e0`),
MIT (LICENSE). Only `src/` (with its generated `encoding/*.inc` and
`fullwidth.inc`), `include/` and `LICENSE`; unchanged.

Built with `-DREDACTOR_LIBVTERM=ON`: `src/Terminal/VtWindow_Libvterm.cpp` puts
it behind `VtWindow` in place of our own parser (a spike, see
`docs/internal/terminal-roadmap.md`).
