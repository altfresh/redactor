# Redactor: Open Source Release Strategy

Redactor has incredible potential as an educational and lightweight professional text editor. The custom immediate-mode UI, custom RAII memory primitives, embedded scripting (Umka), and built-in terminal make it an amazing codebase for learning systems programming and editor architecture. 

However, based on the current state (v0.12.0), **it is not quite ready for a smooth 1.0 public release**. There are a few critical gaps in continuous integration, documentation accuracy, and basic text editing features that will frustrate early adopters and contributors.

Here is a strategic 80/20 plan to get Redactor release-ready and build an active community around it.

---


## 2. Feature Completeness (MVP Focus)

According to `doc/Features.md`, several essential IDE features are missing or incomplete. To prevent user frustration upon release, we need a baseline functional MVP.

### 80/20 Actions (Release Blockers):
- **Fix Syntax Highlighting:** JS/TS is currently mapped to the C++ parser, and HTML to the Markdown parser (`Treesitter.cpp`). This is a 5-minute fix that drastically improves first impressions.
- **Implement Redo (Ctrl+Y / Shift+Z):** While undo might be present, the lack of redo is cited as missing. Data loss / editing friction is the fastest way to lose users.
- **Make Autocomplete Functional:** It currently displays but cannot be accepted via keyboard/click. Hook up the acceptance logic.
- **Action Menu (Ctrl+P):** A command palette without search is just a modal. Implement simple substring filtering for the action menu.

*Note: Go-to-definition and inline diagnostics can be deferred to a "v1.1" release if we market the initial release as an early beta, but the basics above are non-negotiable.*

## 3. Documentation & Ease of Contribution

To attract learners and build a community, the barrier to entry must be low. The codebase uses Unity builds (`<Submodule>_All.cpp`) and custom RAII primitives (`RefCnt`, `Box`), which are cool but non-standard and need explanation.

### 80/20 Actions (Release Blockers):
- **Update README:** Fix the opening line. It currently says "written in C" when the codebase is firmly C++20. Update the timeline (it still references Q4 2025).
- **Architecture Overview:** Add a short guide explaining the architecture (how the Event loop, UI, TextEngine, and LSP connect). Learners need a map before diving into the code.
- **Label GitHub Issues:** Create and tag issues with `good first issue` and `help wanted`. Specifically, the keyboard shortcut system (`Shortcut.cpp`) is currently decorative—this is a perfect isolated task for a new contributor to hook up!

## 4. Marketing as an Educational Tool

Your idea to position this as an educational tool is brilliant.

**The Pitch:** 
> *"Redactor: A blazingly fast, lightweight C++20 text editor built from scratch. Learn how editors work under the hood—from custom memory primitives to immediate-mode UI and embedded scripting—while using a tool that grows with you."*

- **Highlight the tech stack:** Students want to learn SDL3, Tree-sitter, and embedded scripting (Umka/Wasm). 
- **Showcase the Custom RAII:** Emphasize the educational value of learning custom memory management without standard library bloat.
- **Create a "How it Works" blog post/video series:** Use Redactor's development as content to drive traffic to the repo.

---

## 5. Long-Term Roadmap

Once the 1.0 MVP is out, here is how the project should evolve to transition from an educational tool to a professional driver:

### Phase 1: Core Reliability (Months 1-3)
- Fully functional LSP (Go-to-definition, Hover, Workspace symbols).
- Functional Keyboard Shortcut dispatcher.
- Complete Windows/macOS native integrations (file dialogs, etc.).

### Phase 2: Extensibility & Web (Months 3-6)
- **WebAssembly Build:** Fix the SDL3_image Emscripten issues so Redactor can run entirely in the browser (huge for educational marketing—"Try it instantly in your browser!").
- **Plugin Ecosystem:** Finalize the extension API. Expose the WASM3 runtime and Umka API so the community can build plugins without recompiling C++.

### Phase 3: Professional Features (Months 6+)
- **AI Integration:** Implement the `claude_bridge` and `llm_service` stubs to provide AI autocompletion and chat.
- **Advanced Terminal:** Support scrolling regions and remaining CSI sequences for full Tmux/Vim compatibility inside Redactor.
- **Performance:** Optimize the Text Engine's cursor mapping (currently a linear scan) and the UI focus system for massive files.

---

## Next Steps

We don't need to do all of this at once. If you'd like, I can immediately spin up subagents to start executing the quick wins:
1. Fixing the Tree-sitter mappings.
2. Updating the CI workflow to run tests and trigger on PRs.
3. Updating the README and docs.

Let me know which area you'd like to tackle first!
