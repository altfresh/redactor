# redactor-web

The helper behind Redactor's web tabs (**Browser: Open URL...**). It renders one
page off-screen with [Servo](https://servo.org) (the `servo` crate, software
rendering) and hands the pixels to Redactor, which shows them in a tab and
forwards mouse and keyboard input back.

It is optional and not part of the CMake build. Build it with

    cargo build --release --manifest-path tools/redactor-web/Cargo.toml

A first build takes a few minutes (SpiderMonkey comes prebuilt) and about 3 GB
in `target/`; the binary is about 110 MB stripped.

Redactor looks for it, in order: `$REDACTOR_WEB_HELPER`, `redactor-web` next to
the `redactor` binary, `../tools/redactor-web/target/release/redactor-web`
relative to it (a build from this repo), then `PATH`. Without it a web tab says
how to build it.

## Protocol

    redactor-web --frame-file <path> --width <px> --height <px> [--scale <f>] [url]

One JSON object per line: commands on stdin, events on stdout, logs on stderr.
Pixels don't go through the pipe: each `frame` event means the frame file now
holds a `width * height` RGBA image, rows top to bottom with no padding. The
helper doesn't write the file again until Redactor answers `frame_done`, so at
most one frame is in flight and Redactor never reads a half-written one.

Commands (`"cmd"`): `load {url}`, `back`, `forward`, `reload`,
`resize {width, height, scale}`, `mouse_move {x, y}`,
`mouse_button {x, y, button (0 left, 1 middle, 2 right), down}`, `mouse_leave`,
`wheel {x, y, dx, dy}` (pixels; positive reveals what is above or left),
`key {down, key (a DOM key value: "a", "Enter"), code?, mods? {ctrl, shift, alt, meta}}`,
`text {text}`, `focus {focused}`, `frame_done`, `quit`.
Coordinates are device pixels from the page's top left.

Events (`"ev"`): `ready`, `frame {width, height, seq}`, `url {url}`,
`title {title}`, `load {status: started | head_parsed | complete}`,
`history {can_go_back, can_go_forward}`, `cursor {cursor}`,
`crashed {reason}`, `error {message}`.

The helper exits on `quit` or when stdin closes. It ignores SIGTERM (Servo's
handlers), so stop it with `quit` or SIGKILL.

`tests/fake_web_helper.py` speaks the same protocol, offline, for Redactor's tests.
