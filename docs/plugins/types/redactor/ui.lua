---@meta
-- Type definitions for require("redactor.ui"). Widget trees and modals. Handles are integers; declarative widgets are tables.
-- Keep in step with docs/plugins/lua-api.md, which is the reference.

local M = {}

-- Declarative and handle-based widgets: see docs/plugins/lua-api.md section 5.

--- A static text label (handle).
---@param content string
---@return integer
function M.newText(content) end

--- A clickable button (handle).
---@param id string
---@param label string
---@return integer
function M.newButton(id, label) end

--- A single-line text input (handle).
---@param id string
---@param placeholder string
---@param value string
---@return integer
function M.newTextInput(id, placeholder, value) end

--- Current text of the input with that id in the open modal or panel.
---@param id string
---@return string
function M.getInputText(id) end

--- Sets an input's text and cursor.
---@param id string
---@param value string
---@return boolean
function M.setInputText(id, value) end

--- Fixed spacing in pixels (handle).
---@param width number
---@param height number
---@return integer
function M.newGap(width, height) end

--- Elastic space (handle).
---@return integer
function M.newSpacer() end

--- Horizontal container (handle).
---@return integer
function M.newRow() end

--- Vertical container (handle).
---@return integer
function M.newColumn() end

--- A container meant for showModal (handle).
---@param id string
---@return integer
function M.newModal(id) end

--- Appends child to parent.
---@param parent integer
---@param child integer
function M.addChild(parent, child) end

--- Declarative text widget.
---@param content_or_table string|table
---@return table
function M.text(content_or_table) end

--- Declarative markdown, wrapped to the sidebar panel width. Links are not clickable. Quotes are indented, without a bar.
---@param source string
---@return table
function M.markdown(source) end

--- Declarative button with an optional closure callback.
---@param label_or_id string
---@param label? string
---@param onClick? fun(id: string, label: string)
---@return table
function M.button(label_or_id, label, onClick) end

--- Declarative horizontal container.
---@param children_or_table table
---@return table
function M.row(children_or_table) end

--- Declarative vertical container.
---@param children_or_table table
---@return table
function M.column(children_or_table) end

--- Declarative text input with an optional onChange closure.
---@param id_or_table string|table
---@param placeholder? string
---@param value? string
---@param onChange? fun(id: string, text: string)
---@return table
function M.textInput(id_or_table, placeholder, value, onChange) end

--- Declarative fixed spacing.
---@param width number
---@param height number
---@return table
function M.gap(width, height) end

--- Declarative elastic spacing.
---@param flex? number
---@return table
function M.spacer(flex) end

--- Declarative modal container.
---@param tbl table
---@return table
function M.modal(tbl) end

--- Shows a modal dialog.
---@param modal_or_table table|integer
---@param onResult? string|fun(widgetId: string, label: string)
---@return boolean
function M.showModal(modal_or_table, onResult) end

--- Closes the open plugin modal, if any.
function M.closeModal() end

--- Zoom factor of "filetree", "terminal", "editor", "sidebar" or "global".
---@param target? string
---@return number
function M.getZoom(target) end

--- Sets zoom, clamped to 0.25-4.0.
---@param target string
---@param factor number
---@return boolean
function M.setZoom(target, factor) end

--- Increases the zoom of the target by 0.1.
function M.zoomIn() end

--- Decreases the zoom of the target by 0.1.
function M.zoomOut() end

--- Resets the zoom to 1.0.
function M.zoomReset() end

return M
