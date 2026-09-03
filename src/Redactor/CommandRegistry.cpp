#include "CommandRegistry.hpp"
#include <algorithm>
#include <cctype>

void CommandRegistry::Register(Command cmd)
{
  std::string id = cmd.id;
  auto it = id_index.find(id);
  if (it != id_index.end()) {
    commands[it->second] = std::move(cmd);
  } else {
    id_index[id] = commands.size();
    commands.push_back(std::move(cmd));
  }
}

auto CommandRegistry::Get(std::string_view id) const -> const Command *
{
  auto it = id_index.find(std::string(id));
  if (it != id_index.end() && it->second < commands.size()) {
    return &commands[it->second];
  }
  return nullptr;
}

auto CommandRegistry::GetAll() const -> const std::vector<Command> &
{
  return commands;
}

auto CommandRegistry::Execute(std::string_view id, CommandContext &ctx) -> bool
{
  const Command *cmd = Get(id);
  if (!cmd || !cmd->execute) {
    return false;
  }
  if (cmd->is_enabled && !cmd->is_enabled(ctx)) {
    return false;
  }
  return cmd->execute(ctx);
}

static bool FuzzyMatch(std::string_view query, std::string_view text)
{
  if (query.empty()) return true;
  size_t qi = 0;
  for (char tc : text) {
    if (std::tolower(static_cast<unsigned char>(tc)) == std::tolower(static_cast<unsigned char>(query[qi]))) {
      qi++;
      if (qi == query.size()) return true;
    }
  }
  return false;
}

auto CommandRegistry::FindMatching(std::string_view query, const CommandContext &ctx) const -> std::vector<const Command *>
{
  std::vector<const Command *> matches;
  for (const auto &cmd : commands) {
    if (cmd.is_enabled && !cmd.is_enabled(ctx)) {
      continue;
    }
    std::string label = cmd.GetDisplayLabel();
    if (FuzzyMatch(query, label) || FuzzyMatch(query, cmd.id)) {
      matches.push_back(&cmd);
    }
  }
  return matches;
}

void CommandRegistry::Clear()
{
  commands.clear();
  id_index.clear();
}
