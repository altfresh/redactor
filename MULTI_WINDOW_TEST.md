# Multi-Window Testing Checklist

## Build Info
- **Branch:** `feature/multi-window-support`
- **Binary:** `build/redactor`
- **PR:** https://github.com/ske2004/redactor/pull/120

## Automated Verification ✅

- [x] Application launches without crashes
- [x] Embedding engine initializes
- [x] Config loads correctly
- [x] Fonts load successfully
- [x] Terminal creates
- [x] Commands registered (workbench.action.newWindow, workbench.action.closeWindow)
- [x] Window management methods implemented
- [x] Event routing code in place

## Manual Testing Checklist

### 1. Single Window Functionality

- [ ] **Launch Application**
  - Run: `./build/redactor`
  - Window appears with correct title "redactor"
  - No crashes or errors in terminal

- [ ] **File Operations**
  - Open a file (e.g., src/Redactor/RedactorApp.cpp)
  - Edit the file - typing works
  - Syntax highlighting works
  - Save file - changes persist

- [ ] **LSP Functionality**
  - Open a C++ file
  - Trigger autocomplete (usually Ctrl+Space)
  - Verify completions appear
  - Check for diagnostics (errors/warnings)

- [ ] **Terminal**
  - Create terminal (check command palette)
  - Type commands
  - Output displays correctly
  - Can interact with shell

### 2. Multi-Window Creation

- [ ] **Create Second Window**
  - Open command palette (Ctrl+Shift+P or similar)
  - Search for "New Window" or execute: `workbench.action.newWindow`
  - Second window appears at 1280x720
  - First window remains functional

- [ ] **Window Independence**
  - Each window has its own title bar
  - Each window can be moved independently
  - Each window can be resized independently
  - Each window can be minimized independently

### 3. Multi-Window Editing

- [ ] **Different Files**
  - Window 1: Open `src/Redactor/RedactorApp.cpp`
  - Window 2: Open `src/Redactor/RedactorWindow.cpp`
  - Edit in both windows simultaneously
  - Both editors remain responsive

- [ ] **Same File (Shared Buffer)**
  - Window 1: Open `src/Redactor/Command.hpp`
  - Window 2: Open the same file `src/Redactor/Command.hpp`
  - **Expected:** Both windows show the same content
  - Edit in Window 1: Type some text
  - **Expected:** Window 2 should reflect the change (shared buffer)
  - Edit in Window 2: Type different text
  - **Expected:** Window 1 should reflect the change

### 4. Focus and Input Routing

- [ ] **Mouse Focus**
  - Click in Window 1
  - Type text - should go to Window 1
  - Click in Window 2
  - Type text - should go to Window 2
  - **No input bleeding between windows**

- [ ] **Keyboard Focus**
  - Alt+Tab (or Cmd+Tab on Mac) between windows
  - Verify keyboard input goes to focused window
  - Window title bar shows focus state

- [ ] **Command Execution**
  - Window 1: Execute a command (e.g., "Go to Line")
  - **Expected:** Command affects Window 1 only
  - Window 2: Execute same command
  - **Expected:** Command affects Window 2 only

### 5. Window Closing

- [ ] **Close Secondary Window**
  - Create 3 windows total
  - Execute `workbench.action.closeWindow` in Window 2
  - **Expected:** Window 2 closes
  - **Expected:** Windows 1 and 3 remain open and functional

- [ ] **Close Primary Window**
  - Close the first window created
  - **Expected:** Other windows continue running
  - **Expected:** Application doesn't quit

- [ ] **Last Window Behavior**
  - Close all windows except one
  - Try to execute `workbench.action.closeWindow`
  - **Expected:** Last window should NOT close (line 913 check)
  - Close via window X button
  - **Expected:** Application quits (line 129 in RedactorApp.cpp)

### 6. Resource Sharing

- [ ] **LSP Service**
  - Window 1: Open C++ file, trigger completion
  - Window 2: Open different C++ file, trigger completion
  - **Expected:** Both work (shared LSP service)
  - Check terminal: Only ONE clangd process running

- [ ] **Editor Buffers**
  - Window 1: Open file A and file B in tabs
  - Window 2: Open file A (same file as Window 1)
  - Window 3: Open file B (same file as Window 1)
  - **Expected:** All windows showing same file share buffer
  - Edit in Window 1's file A
  - **Expected:** Window 2 updates (same buffer)
  - **Expected:** Window 3 shows file B (different buffer)

### 7. UI State Independence

- [ ] **Dock Layout**
  - Window 1: Arrange tabs in specific layout
  - Window 2: Create different tab layout
  - **Expected:** Each window maintains its own layout

- [ ] **Terminals**
  - Window 1: Create terminal, run `ls`
  - Window 2: Create terminal, run `pwd`
  - **Expected:** Each window has independent terminal
  - **Expected:** Commands don't interfere

- [ ] **Sidebar State**
  - Window 1: Expand file tree, scroll to bottom
  - Window 2: Open sidebar
  - **Expected:** Window 2 sidebar at default position (independent)

### 8. Stress Testing

- [ ] **Many Windows**
  - Create 5+ windows
  - Open files in each
  - Type in each window
  - **Expected:** No lag, crashes, or memory leaks
  - Close all windows one by one
  - **Expected:** Application remains stable

- [ ] **Rapid Operations**
  - Quickly create and close windows (10+ times)
  - **Expected:** No crashes or resource leaks
  - Check `top` or Activity Monitor for memory usage

### 9. Edge Cases

- [ ] **Window Events**
  - Minimize Window 1
  - Focus Window 2, continue working
  - Restore Window 1
  - **Expected:** Window 1 resumes normally

- [ ] **Resize**
  - Resize Window 1 to very small size
  - **Expected:** UI adapts, no crashes
  - Resize to very large size
  - **Expected:** Rendering correct

- [ ] **External Window Close**
  - Close window using OS window manager (X button)
  - **Expected:** Window closes gracefully
  - **Expected:** Other windows unaffected

### 10. Memory Profiling (Optional)

- [ ] **Resource Duplication**
  - Create 1 window, note memory usage (e.g., 150MB)
  - Create 2nd window, note memory increase (expect ~+5MB for fonts/textures)
  - Create 3rd window, note memory increase
  - **Expected:** ~2-5MB increase per window (ResourcePack duplication)
  - Related issue: #121 (SDL_GPU optimization)

## Known Issues / Expected Behavior

1. **Resource Duplication:** Each window has its own ResourcePack (~2-5MB). This is expected with SDL_Renderer. See issue #121 for future SDL_GPU optimization.

2. **Last Window Protection:** The close window command (line 913) prevents closing the last window. Use the window X button to quit the application.

3. **Shared Buffers:** Opening the same file in multiple windows shows the same content (shared EditorController). This is by design.

## Testing Environment

- **OS:** Linux (adjust commands for macOS/Windows)
- **Display:** X11 or Wayland
- **SDL Version:** SDL3
- **Build Type:** RelWithDebInfo

## Reporting Issues

If you find bugs, please report to PR #120 with:
- Steps to reproduce
- Expected vs actual behavior
- Terminal output / error messages
- Screenshots if relevant

## Success Criteria

- ✅ All checkboxes above pass
- ✅ No crashes during normal use
- ✅ Each window maintains independent UI state
- ✅ Shared resources (LSP, editor buffers) work correctly
- ✅ Event routing works without input bleeding
