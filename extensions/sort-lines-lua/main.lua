-- Example Redactor Lua plugin: the Lua port of sort-lines. Demonstrates:
--   - editor.hasSelection() / editor.getSelectionText() / editor.replaceSelection()
--   - commands.notifyWarning()
--   - table.sort and table.concat from the Lua standard library

local editor = require("redactor.editor")
local commands = require("redactor.commands")

local function splitLines(s)
  local lines = {}
  for line in (s .. "\n"):gmatch("(.-)\n") do
    lines[#lines + 1] = line
  end
  return lines
end

local function sortSelection()
  if not editor.hasSelection() then
    commands.notifyWarning("Sort Lines", "Select some lines first")
    return
  end

  local lines = splitLines(editor.getSelectionText())
  table.sort(lines) -- ascending
  editor.replaceSelection(table.concat(lines, "\n"))
end

return {
  sortSelection = sortSelection,
}
