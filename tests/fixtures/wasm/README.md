# WASM test fixtures

`redactor_probe.wasm` is the test plugin for the WASM host imports
(`tests/test_plugins_and_settings.cpp`, `test_wasm_probe_plugin_edits_the_editor`).
It is built from `redactor_probe.rs`:

    rustc --target wasm32-unknown-unknown --crate-type cdylib -C opt-level=s \
          -C panic=abort -C lto=fat -C codegen-units=1 -C strip=symbols \
          -C link-arg=--gc-sections -o redactor_probe.wasm redactor_probe.rs

Requires the `wasm32-unknown-unknown` Rust target (`rustup target add wasm32-unknown-unknown`).
