# Changelog

## [0.3.0]

### Internal

LSP: Improved JSON serialization/deserialization.

## [0.2.0]

### Added
- LSP: Added support for `textDocument` lifecycle events:
  - `didOpen`
  - `didChange`
  - `didClose`
- LSP: Added support for `textDocument/publishDiagnostics` notification.
- The doctor (+) button now shows clangd diagnostics for the current file.
- LSP: Refactored JSON RPC away from LSP handling

### Fixes
- Fixed crashes in MsgQue.

## [0.1.0]

### Internal

- LSP: Tracking message responses in JSON RPC.
- LSP: Parsing JSON RPC responses.
- LSP: Types for initial message types (initialize/didOpen/didChange/didClose/complete)
- Changed about 30% of the code to follow the style guide.
- Added Changelog.MD
- Added [Contributing.MD](./Contributing.MD)