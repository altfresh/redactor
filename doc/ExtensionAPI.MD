# Extension API Design

## Current State

```cpp
// Currently hardcoded in Editor.hpp
struct Editor {
  TreeSitter ts;           // Hardcoded syntax highlighting
  LspService &lsp_service; // Hardcoded LSP
  HighlightScopes &hl;
  // ...
};
```

- TreeSitter is the only extension point
- Language is selected via enum (CPP, JSTS, HTML, MARKDOWN)
- LSP servers are configured at compile time via `LspLaunch`

## Problem

1. Adding a new language requires code changes
2. Can't add custom formatters, linters, or commands
3. No way to add editor commands (like "Format Document")
4. Hard to enable/disable language support at runtime

## Solution: Extension Plugin System

### Extension API

```cpp
// src/Ext/ExtensionAPI.hpp
#pragma once
#include <string>
#include <vector>
#include <optional>
#include "Basics/Types.hpp"

struct DocumentInfo {
  std::string path;
  std::string content;
  I32 cursor_line;
  I32 cursor_col;
};

struct Completion {
  std::string label;
  std::string detail;
  std::string insert_text;
  I32 priority;
};

struct HighlightRange {
  I32 start;
  I32 end;
  std::string scope;
};

struct Diagnostic {
  I32 line;
  I32 col;
  std::string message;
  std::string severity; // "error", "warning", "info"
};

struct TextEdit {
  I32 from;
  I32 to;
  std::string text;
};

struct ExtensionAPI
{
  virtual ~ExtensionAPI() = default;
  
  // Language Info
  virtual std::string_view Name() = 0;
  virtual std::vector<std::string> FileExtensions() = 0;
  
  // Syntax Highlighting
  virtual std::vector<HighlightRange> GetHighlights(DocumentInfo &doc) = 0;
  
  // Completions (optional)
  virtual std::optional<std::vector<Completion>> GetCompletions(DocumentInfo &doc) = 0;
  
  // Diagnostics (optional)
  virtual std::optional<std::vector<Diagnostic>> GetDiagnostics(DocumentInfo &doc) = 0;
  
  // Formatting (optional)
  virtual std::optional<std::vector<TextEdit>> Format(DocumentInfo &doc) = 0;
  
  // Commands (optional)
  virtual std::optional<std::string> ExecuteCommand(DocumentInfo &doc, std::string_view cmd) = 0;
};
```

### Extension Registry

```cpp
// src/Ext/ExtensionRegistry.hpp
#pragma once
#include "ExtensionAPI.hpp"
#include <vector>
#include <memory>

struct ExtensionRegistry
{
  std::vector<std::unique_ptr<ExtensionAPI>> extensions;
  
  void Register(std::unique_ptr<ExtensionAPI> ext);
  void Unregister(std::string_view name);
  
  auto FindByExtension(std::string_view ext) -> ExtensionAPI*;
  auto FindByPath(std::string_view path) -> ExtensionAPI*;
  
  std::vector<std::string> GetCommandNames();
  auto ExecuteCommand(DocumentInfo &doc, std::string_view cmd) -> std::optional<std::string>;
};
```

### Extension Loader

```cpp
// src/Ext/ExtensionLoader.hpp
#pragma once
#include "ExtensionRegistry.hpp"

struct ExtensionLoader
{
  ExtensionRegistry registry;
  
  void LoadBuiltins();
  void LoadFromDirectory(std::string_view path);
};
```

## Built-in Extensions

```cpp
// src/Ext/LangCPP.cpp
struct CppExtension : ExtensionAPI
{
  std::string_view Name() override { return "cpp"; }
  std::vector<std::string> FileExtensions() override { return {".cpp", ".hpp", ".h", ".cc"}; }
  
  std::vector<HighlightRange> GetHighlights(DocumentInfo &doc) override {
    // Use tree-sitter-cpp
  }
  
  std::optional<std::vector<Completion>> GetCompletions(DocumentInfo &doc) override {
    // Forward to LSP
  }
  
  std::optional<std::vector<Diagnostic>> GetDiagnostics(DocumentInfo &doc) override {
    // Forward to LSP
  }
};
```

## Editor Integration

```cpp
// src/TextEngine/Editor.hpp (modified)
struct Editor {
  // Before:
  TreeSitter ts;
  
  // After:
  ExtensionAPI *ext = nullptr;  // Selected based on file extension
  
  auto GetHighlights() -> std::vector<HighlightRange> {
    if (!ext) return {};
    return ext->GetHighlights({path, buffer.str(), cursor_a.line, cursor_a.col});
  }
  
  auto GetCompletions() -> std::vector<Completion> {
    if (!ext) return {};
    auto result = ext->GetCompletions({path, buffer.str(), cursor_a.line, cursor_a.col});
    return result.value_or({});
  }
};
```

## Config Integration

```toml
# redactor.toml
[extensions]
enabled = ["cpp", "python", "rust"]
load_directory = "./extensions"

[extension.cpp]
# LSP config per extension
lsp = "clangd"
args = ["--background-index"]

[extension.python]
lsp = "pylsp"
```

## File Structure

```
src/Ext/
├── ExtensionAPI.hpp      # Interface all extensions implement
├── ExtensionRegistry.hpp # Manages loaded extensions
├── ExtensionLoader.hpp  # Loads extensions from disk
├── LangCPP.cpp          # Built-in C++ support
├── LangPython.cpp       # Built-in Python support (future)
├── LangMarkdown.cpp     # Built-in Markdown support (future)
└── treesitter/           # tree-sitter implementations
    ├── TreeSitterCPP.cpp
    └── TreeSitterJSTS.cpp
```

## Benefits

1. **Runtime language selection** - Choose languages via config
2. **Plugin ecosystem** - Third-party extensions
3. **Testable** - Test extensions in isolation
4. **Clean separation** - Extension API is stable, implementations vary

## Migration Path

1. Create `ExtensionAPI` interface
2. Wrap existing TreeSitter as `CppExtension`
3. Wrap existing LSP calls as `LspExtension` implementing `ExtensionAPI`
4. Add `ExtensionRegistry` to `Redactor`
5. Update `Editor` to use `ExtensionAPI*` instead of direct `TreeSitter`
6. Add config for enabling/disabling extensions

## Future Enhancements

- **Hot reload** - Reload extensions without restarting
- **Remote extensions** - Load extensions from URLs
- **Settings per extension** - `[extension.cpp.formatting]`
- **UI for managing extensions** - Enable/disable in preferences
