---@meta
-- Type definitions for require("redactor.github"). GitHub service (gh CLI). Results arrive in onGithubResult(kind, reqId, payload).
-- Keep in step with docs/plugins/lua-api.md, which is the reference.

local M = {}

--- True if the GitHub service is available in this build.
---@return boolean
function M.available() end

--- True if "github" is declared in the manifest and not refused by the user.
---@return boolean
function M.permitted() end

--- Open PRs. Result kind "pulls".
---@param reqId integer
---@return boolean
function M.listPulls(reqId) end

--- Open issues. Result kind "issues".
---@param reqId integer
---@return boolean
function M.listIssues(reqId) end

--- Merge commands up to PR #upto. Result kind "plan".
---@param reqId integer
---@param upto integer
---@param method? string
---@return boolean
function M.planMerge(reqId, upto, method) end

--- Parses a "pulls" payload.
---@param payload string
---@return table
function M.parsePulls(payload) end

--- Parses an "issues" payload.
---@param payload string
---@return table
function M.parseIssues(payload) end

--- Parses a "plan" payload into command strings.
---@param payload string
---@return string[]
function M.parsePlan(payload) end

return M
