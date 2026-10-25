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

void test_claude_code_config_account()
{
  namespace fs = std::filesystem;
  fs::path dir = fs::temp_directory_path() / "redactor_claude_account_test";
  fs::remove_all(dir);
  fs::path home = dir / "home";

  // Empty / non-existent home
  ClaudeAccount acc = ReadClaudeAccount(home.string());
  assert(!acc.logged_in);

  // oauthAccount in ~/.claude.json
  _CccWrite(home / ".claude.json", R"({
  "oauthAccount": {
    "emailAddress": "alice@example.com",
    "organizationName": "Acme Corp",
    "seatTier": "team"
  }
})");
  acc = ReadClaudeAccount(home.string());
  assert(acc.logged_in);
  assert(acc.email == "alice@example.com");
  assert(acc.organization == "Acme Corp");
  assert(acc.subscription == "team");
  assert(acc.auth_method == "claude.ai");
  assert(acc.path == (home / ".claude.json").string());
  assert(acc.line == 1);

  // Fallback to claudeAiOauth in ~/.claude/.credentials.json
  fs::path home2 = dir / "home2";
  _CccWrite(home2 / ".claude/.credentials.json", R"({
  "claudeAiOauth": {
    "subscriptionType": "enterprise",
    "accessToken": "secret-token"
  }
})");
  acc = ReadClaudeAccount(home2.string());
  assert(acc.logged_in);
  assert(acc.subscription == "enterprise");
  assert(acc.auth_method == "claude.ai");
  assert(acc.path == (home2 / ".claude/.credentials.json").string());

  // Fallback to apiKey in settings.json
  fs::path home3 = dir / "home3";
  _CccWrite(home3 / ".claude/settings.json", R"({
  "apiKey": "sk-ant-api03-abcdef123456"
})");
  acc = ReadClaudeAccount(home3.string());
  assert(acc.logged_in);
  assert(acc.auth_method == "apiKey");
  assert(acc.email.find("sk-ant") != std::string::npos);

  fs::remove_all(dir);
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
  "oauthAccount": {
    "emailAddress": "dev@redactor.io",
    "seatTier": "pro"
  },
  "mcpServers": {
    "git": {
      "command": "uvx",
      "args": ["mcp-server-git"]
    }
  }
})");
  _CccWrite(home / ".claude/mcp-needs-auth-cache.json", R"({"git": {"timestamp": 12345}})");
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
  assert(entries.size() == 12);
  const char *dot = " \xC2\xB7 ";
  assert(entries[0].kind == ClaudeConfigEntry::Kind::ACCOUNT);
  assert(entries[0].text == std::string("dev@redactor.io") + dot + "Pro (claude.ai)");
  assert(entries[0].source == "user");
  assert(entries[0].path == (home / ".claude.json").string());
  assert(entries[0].line == 1);
  assert(entries[1].kind == ClaudeConfigEntry::Kind::HOOK);
  assert(entries[1].text == std::string("PreToolUse") + dot + "Bash" + dot + "check.sh");
  assert(entries[1].source == "user");
  assert(entries[1].path == (home / ".claude/settings.json").string());
  assert(entries[1].line == 2);
  assert(entries[2].text == std::string("Stop") + dot + "*" + dot + "notify.sh");
  assert(entries[2].line == 5);
  assert(entries[3].text == std::string("Stop") + dot + "*" + dot + "log.sh");
  assert(entries[4].text == std::string("SessionStart") + dot + "*" + dot + "local.sh");
  assert(entries[4].source == "local");
  assert(entries[5].kind == ClaudeConfigEntry::Kind::SKILL);
  assert(entries[5].text == std::string("pdf") + dot + "Work with PDFs");
  assert(entries[6].text == "nofront"); // no frontmatter: the folder name
  assert(entries[6].source == "project");
  assert(entries[7].kind == ClaudeConfigEntry::Kind::AGENT);
  assert(entries[7].text == std::string("reviewer") + dot + "Reviews code");
  assert(entries[7].path == (project / ".claude/agents/reviewer.md").string());
  assert(entries[8].kind == ClaudeConfigEntry::Kind::MCP);
  assert(entries[8].text == std::string("git") + dot + "uvx mcp-server-git" + dot + "needs auth");
  assert(entries[8].source == "user");
  assert(entries[8].path == (home / ".claude.json").string());
  assert(entries[8].line == 6);
  assert(entries[9].kind == ClaudeConfigEntry::Kind::MCP);
  assert(entries[9].text == std::string("memory") + dot + "npx -y @modelcontextprotocol/server-memory");
  assert(entries[9].source == "project");
  assert(entries[9].path == (project / ".mcp.json").string());
  assert(entries[9].line == 2);
  assert(entries[10].kind == ClaudeConfigEntry::Kind::MCP);
  assert(entries[10].text == std::string("remote") + dot + "http://localhost:8000/sse");
  assert(entries[10].source == "project");
  assert(entries[10].path == (project / ".mcp.json").string());
  assert(entries[10].line == 6);
  assert(entries[11].kind == ClaudeConfigEntry::Kind::MCP);
  assert(entries[11].text == std::string("fetch") + dot + "uvx mcp-server-fetch");
  assert(entries[11].source == "local");
  assert(entries[11].path == (project / ".claude/settings.local.json").string());
  assert(entries[11].line == 6);

  // Nothing there: nothing listed, no crash.
  assert(ScanClaudeConfig((dir / "none").string(), "").empty());
  fs::remove_all(dir);
}

REGISTER_TEST(test_claude_code_config_frontmatter);
REGISTER_TEST(test_claude_code_config_account);
REGISTER_TEST(test_claude_code_config_scan);
