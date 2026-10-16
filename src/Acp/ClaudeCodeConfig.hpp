#pragma once

#include <string>
#include <vector>

// What Claude Code will load for a project, read from its files on disk: the
// hooks in the settings files, the skills, the subagents, and the MCP servers.
// Shown read-only in the agent panel's Config picker; a row opens the file it comes from.

struct ClaudeConfigEntry
{
  enum class Kind { HOOK, SKILL, AGENT, MCP };
  Kind kind = Kind::HOOK;
  std::string text;   // the row: "<Event> · <matcher> · <command>", "<name> · <description>", or "<server> · <command/url>"
  std::string source; // "user", "project" or "local"
  std::string path;   // the file it comes from
  int line = 0;       // 0-based line to jump to in that file
};

// User files live under `home`/.claude, `home`/.claude.json, `home`/.mcp.json;
// project files under `cwd`/.claude, `cwd`/.mcp.json (either may be empty to skip).
// Hooks first, then skills, then subagents, then MCP servers.
auto ScanClaudeConfig(const std::string &home, const std::string &cwd) -> std::vector<ClaudeConfigEntry>;

// The `name` and `description` of a markdown file's YAML frontmatter (empty if
// absent). Handles plain, quoted and block (`>`, `|`) scalars.
struct ClaudeFrontmatter
{
  std::string name;
  std::string description;
};
auto ParseClaudeFrontmatter(const std::string &text) -> ClaudeFrontmatter;
