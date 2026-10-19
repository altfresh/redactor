# Lua plugin type definitions

LuaLS (lua-language-server) type definitions for the `redactor.*` Lua modules, for autocomplete
and signature help while writing Redactor plugins. The reference is `docs/plugins/lua-api.md`;
these files follow it.

Point LuaLS at this folder. In the plugin's project, add a `.luarc.json`:

```json
{
  "workspace.library": ["/path/to/redactor/docs/plugins/types"],
  "runtime.version": "Lua 5.4"
}
```

Then require the modules by their full names:

```lua
local editor = require("redactor.editor")
local async = require("redactor.async")
local process = require("redactor.process")
```

The short names (`require("editor")`) also work at runtime, but these definitions cover the
`redactor.*` names.
