---@meta
-- Type definitions for require("redactor.sqlite"). SQLite databases. Needs the "sqlite" or "database" permission.
-- Keep in step with docs/plugins/lua-api.md, which is the reference.

local M = {}

--- True if the permission is granted.
---@return boolean
function M.permitted() end

--- Opens a database (or ":memory:"). Returns a handle > 0, or -1 and an error.
---@param path string
---@return integer handle
---@return string? error
function M.open(path) end

--- Closes a connection.
---@param handle integer
---@return boolean
function M.close(handle) end

--- True if the handle is open.
---@param handle integer
---@return boolean
function M.isOpen(handle) end

--- Last error message, "" if none.
---@param handle integer
---@return string
function M.lastError(handle) end

--- Runs DDL or DML. Returns { success, rows_affected, last_insert_rowid, error }.
---@param handle integer
---@param sql string
---@param params? any[]
---@return table
function M.execute(handle, sql, params) end

--- Runs a query. Returns { columns, rows, error }.
---@param handle integer
---@param sql string
---@param params? any[]
---@return table
function M.query(handle, sql, params) end

--- Runs a query. Returns a list of row tables.
---@param handle integer
---@param sql string
---@param params? any[]
---@return table
function M.queryObjects(handle, sql, params) end

--- Runs a query. Returns a JSON array of objects.
---@param handle integer
---@param sql string
---@return string
function M.queryJson(handle, sql) end

--- Table names.
---@param handle integer
---@return string[]
function M.tables(handle) end

--- CREATE TABLE statement, or "" if not found.
---@param handle integer
---@param tableName string
---@return string
function M.schema(handle, tableName) end

--- Column metadata tables.
---@param handle integer
---@param tableName string
---@return table
function M.tableInfo(handle, tableName) end

return M
