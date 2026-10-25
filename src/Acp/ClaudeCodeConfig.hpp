#pragma once

#include <string>
#include <vector>

// What Claude Code will load for a project, read from its files on disk: the
// account/login state, hooks in the settings files, skills, subagents, and MCP
// servers. Shown read-only in the agent panel's Config picker; a row opens the
// file it comes from.

struct ClaudeConfigEntry
{
  enum class Kind { HOOK, SKILL, AGENT, MCP, ACCOUNT };
  Kind kind = Kind::HOOK;
  std::string text;   // the row: "<Event> · <matcher> · <command>", "<name> · <description>", "<server> · <command/url>", or "<email> · <tier>"
  std::string source; // "user", "project", "local" or "env"
  std::string path;   // the file it comes from
  int line = 0;       // 0-based line to jump to in that file
};

// Account and authentication state for Claude Code (from ~/.claude.json,
// ~/.claude/.credentials.json, ~/.claude/settings.json, or ANTHROPIC_API_KEY).
struct ClaudeAccount
{
  bool logged_in = false;
  std::string auth_method;  // "claude.ai", "apiKey", etc.
  std::string email;        // e.g. "user@example.com"
  std::string organization; // e.g. "Acme Corp"
  std::string subscription; // e.g. "pro", "team", "enterprise"
  std::string path;         // config file where the account was found
  int line = 0;             // 0-based line in that file
};
auto ReadClaudeAccount(const std::string &home) -> ClaudeAccount;

// User files live under `home`/.claude, `home`/.claude.json, `home`/.mcp.json;
// project files under `cwd`/.claude, `cwd`/.mcp.json (either may be empty to skip).
// Account first, then hooks, then skills, then subagents, then MCP servers.
auto ScanClaudeConfig(const std::string &home, const std::string &cwd) -> std::vector<ClaudeConfigEntry>;

// The `name` and `description` of a markdown file's YAML frontmatter (empty if
// absent). Handles plain, quoted and block (`>`, `|`) scalars.
struct ClaudeFrontmatter
{
  std::string name;
  std::string description;
};
auto ParseClaudeFrontmatter(const std::string &text) -> ClaudeFrontmatter;
