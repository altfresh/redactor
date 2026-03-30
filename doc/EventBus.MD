# Event Bus Design

## Problem

Current coupling is tight:
- `EditorController` directly owns `std::vector<std::unique_ptr<Editor>>`
- `Editor` directly calls `LspClient` methods
- Components communicate via direct method calls and includes

This makes it hard to:
- Add new event types (file opened, saved, etc.)
- Test components in isolation
- Add features without modifying existing code

## Solution: Event Bus

```cpp
// src/Basics/EventBus.hpp
#pragma once
#include <functional>
#include <unordered_map>
#include <typeindex>
#include <vector>

struct EventBus
{
  using Handler = std::function<void(const void*)>;
  
  std::unordered_map<std::type_index, std::vector<Handler>> _handlers;
  
  template<typename T>
  void Subscribe(Handler handler) {
    _handlers[std::type_index(typeid(T))].push_back(handler);
  }
  
  template<typename T>
  void Publish(const T &event) {
    auto it = _handlers.find(std::type_index(typeid(T)));
    if (it == _handlers.end()) return;
    for (auto &handler : it->second) {
      handler(static_cast<const void*>(&event));
    }
  }
};
```

## Events

```cpp
// src/Redactor/Events.hpp
#pragma once
#include <string>

struct FileOpened {
  std::string path;
  std::string content;
};

struct FileSaved {
  std::string path;
};

struct FileClosed {
  std::string path;
};

struct CursorMoved {
  std::string path;
  I32 line;
  I32 col;
};

struct TextChanged {
  std::string path;
};

struct EditorFocused {
  std::string path;
};

struct CompletionRequested {
  std::string path;
  I32 line;
  I32 col;
};
```

## Usage Example

```cpp
// Before (tight coupling):
struct EditorController {
  std::vector<std::unique_ptr<Editor>> editors;
  
  void OpenPath(...) {
    auto editor = std::make_unique<Editor>(...);
    // Direct call to notify LSP
    lsp_service.GetClient(path)->DidOpen(...);
    editors.push_back(std::move(editor));
  }
};

// After (event-driven):
struct EditorController {
  void OpenPath(...) {
    auto editor = std::make_unique<Editor>(...);
    editors.push_back(std::move(editor));
    EventBus::Publish(FileOpened{path, content});
  }
};

// LSP Service subscribes to events:
struct LspService {
  LspService(...) {
    EventBus::Subscribe<FileOpened>([this](const void *e) {
      auto &ev = *static_cast<const FileOpened*>(e);
      GetClient(ev.path)->DidOpen(ev.content);
    });
  }
};
```

## Benefits

1. **Loose coupling**: Components don't need to know about each other
2. **Easy testing**: Subscribe handlers in tests without real components
3. **Extensible**: Add new event types without modifying existing code
4. **Debugging**: Easy to trace events flowing through system

## Migration Path

1. Create `EventBus` singleton in `Basics/`
2. Define events in `Redactor/Events.hpp`
3. Replace direct calls with `EventBus::Publish()` in EditorController
4. Move LSP initialization to subscribe to events

## Alternative: Signal/Slot

For simpler cases, consider C++20 `std::signal` (not standardized) or manual observer pattern:

```cpp
struct Observable {
  std::vector<std::function<void()>> observers;
  void Notify() { for (auto &o : observers) o(); }
};
```
