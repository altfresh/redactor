-- Example Redactor Lua Plugin
-- Demonstrates:
--   - editor.hasSelection() / editor.getSelectionText() / editor.replaceSelection()
--   - commands.notifyWarning() / commands.notifyInfo()
--   - Lua's built-in string functions (string.upper, string.lower)

local editor = require("redactor.editor")
local commands = require("redactor.commands")

local function uppercaseSelection()
  if not editor.hasSelection() then
    commands.notifyWarning("Case Transform", "Select some text first")
    return
  end
  local text = editor.getSelectionText()
  editor.replaceSelection(string.upper(text))
  commands.notifyInfo("Case Transform", "Converted to uppercase")
end

local function lowercaseSelection()
  if not editor.hasSelection() then
    commands.notifyWarning("Case Transform", "Select some text first")
    return
  end
  local text = editor.getSelectionText()
  editor.replaceSelection(string.lower(text))
  commands.notifyInfo("Case Transform", "Converted to lowercase")
end

return {
  uppercaseSelection = uppercaseSelection,
  lowercaseSelection = lowercaseSelection,
}
