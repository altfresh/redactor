---@meta
-- Type definitions for require("redactor.panel"). Sidebar panels. Call setRoot inside the render function.
-- Keep in step with docs/plugins/lua-api.md, which is the reference.

local M = {}

--- Makes the widget the panel's root. False if no panel is being rendered.
---@param handle integer|table
---@return boolean
function M.setRoot(handle) end

return M
