-- Example Redactor Lua plugin: the Lua port of comment-toggle. Demonstrates:
--   - editor.getCursorLine() / editor.getLine()
--   - editor.remove() + editor.insertText() to rewrite a line
--     (each command call is one undo step)
--
-- Like the Umka version, it comments only the line the cursor is on.
-- It has no shortcut: comment-toggle already uses Ctrl+/.

local editor = require("redactor.editor")

local function toggleComment()
  local line = editor.getCursorLine()
  local text = editor.getLine(line)
  local indent, rest = text:match("^([ \t]*)(.*)$")

  local newRest
  if rest:sub(1, 3) == "// " then
    newRest = rest:sub(4)
  elseif rest:sub(1, 2) == "//" then
    newRest = rest:sub(3)
  else
    newRest = "// " .. rest
  end

  editor.remove(line, 0, line, #text)
  editor.insertText(line, 0, indent .. newRest)
end

return {
  toggleComment = toggleComment,
}
