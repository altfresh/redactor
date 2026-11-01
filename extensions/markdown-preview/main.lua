-- Markdown Preview: renders the active markdown file in a sidebar panel.
-- Demonstrates:
--   - redactor.editor for the active buffer's path, language and text
--   - redactor.ui's ui.markdown widget, which wraps to the panel's width and
--     shows images (relative paths from `base`, here the file's folder)
--   - redactor.panel's setRoot, called from the panel's render function
--
-- The panel re-renders after each edit, save and editor switch.

local ui = require("redactor.ui")
local panel = require("redactor.panel")
local editor = require("redactor.editor")

function renderPreview(panelId)
  local root
  if editor.getLanguage() ~= "markdown" then
    root = ui.column({
      ui.text("Open a markdown file to preview it."),
    })
  else
    local path = editor.getFilePath()
    local name = path ~= "" and path:match("([^/\\]+)$") or "Untitled"
    -- Images with relative paths are found next to the file.
    local dir = path:match("^(.*)[/\\][^/\\]*$") or ""
    root = ui.column({
      ui.text(name),
      ui.markdown(editor.getText(), { base = dir }),
    })
  end
  panel.setRoot(root)
end
