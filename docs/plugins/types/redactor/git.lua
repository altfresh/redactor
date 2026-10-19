---@meta
-- Type definitions for require("redactor.git"). Git service. Requests return true when queued; results arrive in onGitResult(kind, reqId, payload).
-- Keep in step with docs/plugins/lua-api.md, which is the reference.

local M = {}

--- True if the Git service is available.
---@return boolean
function M.available() end

--- True if the plugin has the "git" permission and the user has not denied it.
---@return boolean
function M.permitted() end

--- Repository status. Result kind "status".
---@param reqId integer
---@return boolean
function M.getStatus(reqId) end

--- Local branches. Result kind "branches".
---@param reqId integer
---@return boolean
function M.getBranches(reqId) end

--- Commit log. Defaults: maxCount 20, ref HEAD. Result kind "commits".
---@param reqId integer
---@param maxCount? integer
---@param ref? string
---@return boolean
function M.getCommits(reqId, maxCount, ref) end

--- Stash list. Result kind "stashes".
---@param reqId integer
---@return boolean
function M.getStashes(reqId) end

--- Diff of a file.
---@param reqId integer
---@param path string
---@param staged? boolean
---@return boolean
function M.getDiff(reqId, path, staged) end

--- Stages a file.
---@param reqId integer
---@param path string
---@return boolean
function M.stageFile(reqId, path) end

--- Unstages a file.
---@param reqId integer
---@param path string
---@return boolean
function M.unstageFile(reqId, path) end

--- Discards changes to a file.
---@param reqId integer
---@param path string
---@return boolean
function M.discardFile(reqId, path) end

--- Shows a commit.
---@param reqId integer
---@param hash string
---@return boolean
function M.showCommit(reqId, hash) end

--- History of a file.
---@param reqId integer
---@param path string
---@param maxCount? integer
---@return boolean
function M.getFileHistory(reqId, path, maxCount) end

--- A file as it was in a commit.
---@param reqId integer
---@param hash string
---@param path string
---@return boolean
function M.showCommitFile(reqId, hash, path) end

--- Opens a file in the editor.
---@param path string
---@return boolean
function M.openFile(path) end

--- Opens a conflicted file.
---@param path string
---@return boolean
function M.openConflict(path) end

--- Path of the active file.
---@return string
function M.activeFile() end

--- Stages all changes.
---@param reqId integer
---@return boolean
function M.stageAll(reqId) end

--- Commits the staged changes.
---@param reqId integer
---@param message string
---@return boolean
function M.commit(reqId, message) end

--- Switches branches.
---@param reqId integer
---@param branch string
---@return boolean
function M.switchBranch(reqId, branch) end

--- Creates a branch.
---@param reqId integer
---@param branch string
---@return boolean
function M.createBranch(reqId, branch) end

--- Stashes changes.
---@param reqId integer
---@param message? string
---@return boolean
function M.stash(reqId, message) end

--- Pops a stash.
---@param reqId integer
---@param stashRef? string
---@return boolean
function M.stashPop(reqId, stashRef) end

--- Drops a stash.
---@param reqId integer
---@param stashRef? string
---@return boolean
function M.stashDrop(reqId, stashRef) end

--- Fetches from a remote.
---@param reqId integer
---@param remote? string
---@return boolean
function M.fetch(reqId, remote) end

--- Pulls from a remote.
---@param reqId integer
---@param remote? string
---@param branch? string
---@return boolean
function M.pull(reqId, remote, branch) end

--- Pushes to a remote.
---@param reqId integer
---@param remote? string
---@param branch? string
---@param setUpstream? boolean
---@return boolean
function M.push(reqId, remote, branch, setUpstream) end

--- Parses a "status" payload.
---@param payload string
---@return table
function M.parseStatus(payload) end

--- Parses a "branches" payload.
---@param payload string
---@return table
function M.parseBranches(payload) end

--- Parses a "commits" payload.
---@param payload string
---@return table
function M.parseCommits(payload) end

--- Parses a "stashes" payload.
---@param payload string
---@return table
function M.parseStashes(payload) end

return M
