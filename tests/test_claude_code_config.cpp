#include "test_common.hpp"
#include "Acp/ClaudeCodeConfig.hpp"
#include <cassert>
#include <filesystem>
#include <fstream>

static void _CccWrite(const std::filesystem::path &path, const std::string &text)
{
  std::filesystem::create_directories(path.parent_path());
  std::ofstream(path) << text;
}

void test_claude_code_config_frontmatter()
{
  ClaudeFrontmatter fm = ParseClaudeFrontmatter("---\nname: foo\ndescription: \"Does: things\"\ntools: Read\n---\nbody\n");
  assert(fm.name == "foo");
  assert(fm.description == "Does: things");
  fm = ParseClaudeFrontmatter("---\ndescription: >\n  first line\n  second line\nname: bar\n---\n");
  assert(fm.name == "bar");
  assert(fm.description == "first line second line");
  fm = ParseClaudeFrontmatter("no frontmatter\nname: x\n");
  assert(fm.name.empty() && fm.description.empty());
}

void test_claude_code_config_scan()
{
  namespace fs = std::filesystem;
  fs::path dir = fs::temp_directory_path() / "redactor_claude_code_config";
  fs::remove_all(dir);
  fs::path home = dir / "home";
  fs::path project = dir / "project";
  _CccWrite(home / ".claude/settings.json", R"({
  "hooks": {
    "PreToolUse": [
      {"matcher": "Bash", "hooks": [{"type": "command", "command": "check.sh"}]}
    ],
    "Stop": [
      {"hooks": [{"type": "command", "command": "notify.sh"}, {"type": "command", "command": "log.sh"}]}
    ]
  }
})");
  _CccWrite(project / ".claude/settings.local.json", R"({
  "hooks": {
    "SessionStart": [{"hooks": [{"type": "command", "command": "local.sh"}]}]
  },
  "mcp": {
    "servers": {
      "fetch": {
        "command": "uvx",
        "args": ["mcp-server-fetch"]
      }
    }
  }
})");
  _CccWrite(home / ".claude/skills/pdf/SKILL.md", "---\nname: pdf\ndescription: Work with PDFs\n---\nbody\n");
  _CccWrite(project / ".claude/skills/nofront/SKILL.md", "just text\n");
  _CccWrite(project / ".claude/skills/empty/notes.txt", "no SKILL.md here\n");
  _CccWrite(project / ".claude/agents/reviewer.md", "---\nname: reviewer\ndescription: Reviews code\n---\nprompt\n");
  _CccWrite(home / ".claude.json", R"({
  "mcpServers": {
    "git": {
      "command": "uvx",
      "args": ["mcp-server-git"]
    }
  }
})");
  _CccWrite(project / ".mcp.json", R"({
  "mcpServers": {
    "memory": {
      "command": "npx",
      "args": ["-y", "@modelcontextprotocol/server-memory"]
    },
    "remote": {
      "url": "http://localhost:8000/sse"
    }
  }
})");

  auto entries = ScanClaudeConfig(home.string(), project.string());
  assert(entries.size() == 11);
  const char *dot = " \xC2\xB7 ";
  assert(entries[0].kind == ClaudeConfigEntry::Kind::HOOK);
  assert(entries[0].text == std::string("PreToolUse") + dot + "Bash" + dot + "check.sh");
  assert(entries[0].source == "user");
  assert(entries[0].path == (home / ".claude/settings.json").string());
  assert(entries[0].line == 2);
  assert(entries[1].text == std::string("Stop") + dot + "*" + dot + "notify.sh");
  assert(entries[1].line == 5);
  assert(entries[2].text == std::string("Stop") + dot + "*" + dot + "log.sh");
  assert(entries[3].text == std::string("SessionStart") + dot + "*" + dot + "local.sh");
  assert(entries[3].source == "local");
  assert(entries[4].kind == ClaudeConfigEntry::Kind::SKILL);
  assert(entries[4].text == std::string("pdf") + dot + "Work with PDFs");
  assert(entries[5].text == "nofront"); // no frontmatter: the folder name
  assert(entries[5].source == "project");
  assert(entries[6].kind == ClaudeConfigEntry::Kind::AGENT);
  assert(entries[6].text == std::string("reviewer") + dot + "Reviews code");
  assert(entries[6].path == (project / ".claude/agents/reviewer.md").string());
  assert(entries[7].kind == ClaudeConfigEntry::Kind::MCP);
  assert(entries[7].text == std::string("git") + dot + "uvx mcp-server-git");
  assert(entries[7].source == "user");
  assert(entries[7].path == (home / ".claude.json").string());
  assert(entries[7].line == 2);
  assert(entries[8].kind == ClaudeConfigEntry::Kind::MCP);
  assert(entries[8].text == std::string("memory") + dot + "npx -y @modelcontextprotocol/server-memory");
  assert(entries[8].source == "project");
  assert(entries[8].path == (project / ".mcp.json").string());
  assert(entries[8].line == 2);
  assert(entries[9].kind == ClaudeConfigEntry::Kind::MCP);
  assert(entries[9].text == std::string("remote") + dot + "http://localhost:8000/sse");
  assert(entries[9].source == "project");
  assert(entries[9].path == (project / ".mcp.json").string());
  assert(entries[9].line == 6);
  assert(entries[10].kind == ClaudeConfigEntry::Kind::MCP);
  assert(entries[10].text == std::string("fetch") + dot + "uvx mcp-server-fetch");
  assert(entries[10].source == "local");
  assert(entries[10].path == (project / ".claude/settings.local.json").string());
  assert(entries[10].line == 6);

  // Nothing there: nothing listed, no crash.
  assert(ScanClaudeConfig((dir / "none").string(), "").empty());
  fs::remove_all(dir);
}

REGISTER_TEST(test_claude_code_config_frontmatter);
REGISTER_TEST(test_claude_code_config_scan);
