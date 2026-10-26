# Redactor Architecture Diagram

A component map of the current code. For what each part does, see [Architecture Overview](architecture.md).

```mermaid
flowchart TB
    user(["User / browser client"])
    agent(["Agent process<br/>Claude Code, OpenCode, or any ACP agent"])
    lsps(["Language servers"])
    tools(["git, gh, shell"])

    subgraph entry["Entry points · src/Boot, src/Redactor"]
        boot["Boot_Redactor.cpp<br/>main()"]
        app["RedactorApp<br/>event loop, window list"]
        win["RedactorWindow<br/>+ _Events, _Tabs, _Lsp, _Session"]
        server["RedactorServer<br/>--serve, WebSocket"]
    end

    subgraph ui["UI · src/Redactor views, src/UI, src/Gfx"]
        views["Views<br/>DockTree, FileTree, TabView, SearchView,<br/>GitWiring, PrView, SettingsView, StatusBar"]
        agentui["AgentView + ClaudeWiring<br/>agent panel and review hunks"]
        immui["UI toolkit<br/>Builder, Layout, Focus, TextArea"]
        gfx["Gfx<br/>Graphics, ScreenCache, FontFallback"]
        term["Terminal<br/>TerminalUI, VtWindow, Teletype"]
    end

    subgraph core["Core services · src/TextEngine, src/Services"]
        editor["Editor / TextEngine<br/>Buffer = vector of lines"]
        edit2["TxtActionLog (undo)<br/>VimEngine, Diff, Merge, Csv"]
        ts["Tree-sitter highlight"]
        cmd["CommandRegistry"]
        gitsvc["GitService"]
        lspsvc["LspService"]
        remote["RemoteClient / RemoteLspBridge"]
    end

    subgraph proto["Protocol clients"]
        lspc["LSP · LspClient + JsonRpc"]
        dap["DAP · DapService"]
        acp["ACP · AcpClient"]
        bridge["ClaudeBridge<br/>(ixwebsocket)"]
    end

    subgraph ext["Extensibility · src/Ext"]
        umka["Umka runner + host API"]
        lua["Lua runner + host API"]
        js["QuickJS runner + host API"]
        wasm["WASM runner (wasm3)"]
        sqlext["SQLite host API + explorer"]
        host["GitHost / GithubHost"]
    end

    subgraph vendor["Vendored · vendored/"]
        sdl["SDL3, SDL_image, SDL_ttf"]
        libs["tree-sitter grammars, sqlite3,<br/>md4c, cJSON, toml-c, umka, lua, quickjs, wasm3"]
    end

    user --> boot --> app --> win
    user -.->|"--serve"| server
    server --> win
    win --> views
    win --> agentui
    win --> term
    views --> immui --> gfx
    agentui --> immui
    gfx --> sdl
    win --> editor
    editor --> edit2
    editor --> ts
    win --> cmd
    cmd --> gitsvc
    cmd --> lspsvc
    server --> remote
    remote --> lspsvc
    lspsvc --> lspc
    win --> dap
    agentui --> bridge --> acp
    acp --> agent
    lspc --> lsps
    gitsvc --> tools
    host --> tools
    win --> umka
    win --> lua
    win --> js
    win --> wasm
    win --> sqlext
    ts --> libs
    sqlext --> libs
    term --> sdl
```

## Notes

- Arrows are simplified. Some edges, such as `win` to `umka`, go through the extension registry rather than calling the runners directly.
- Two entry modes share the core. The desktop path is `Boot → RedactorApp → RedactorWindow`. The `--serve` path builds a `RedactorServer` WebSocket endpoint that drives the same window and service objects for a browser client.
- `ClaudeBridge` and `RedactorServer` use ixwebsocket's `shared_ptr` types at that boundary, as AGENTS.md allows.
- Platform-specific terminal backends (`Teletype_Unix`, `_Win32`, `_Web`, `_Wasm`) are collapsed into `Teletype`.
