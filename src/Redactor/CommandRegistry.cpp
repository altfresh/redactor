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

static auto _CommandLower(std::string_view text) -> std::string
{
  std::string out(text);
  for (char &c : out) c = (char)std::tolower(static_cast<unsigned char>(c));
  return out;
}

// How closely a command's label matches: 0 it contains the query, 1 it
// contains each of its words ("sort sel": Sort Lines: Sort Selection), 2
// only its letters in order.
static int _MatchTier(std::string_view query, std::string_view label)
{
  std::string q = _CommandLower(query), l = _CommandLower(label);
  if (l.find(q) != std::string::npos) return 0;
  size_t start = 0;
  while (start < q.size()) {
    size_t end = q.find(' ', start);
    if (end == std::string::npos) end = q.size();
    if (end > start && l.find(q.substr(start, end - start)) == std::string::npos) return 2;
    start = end + 1;
  }
  return 1;
}

auto CommandRegistry::FindMatching(std::string_view query, const CommandContext &ctx) const -> std::vector<const Command *>
{
  std::vector<std::pair<int, const Command *>> matches;
  for (const auto &cmd : commands) {
    if (cmd.is_enabled && !cmd.is_enabled(ctx)) {
      continue;
    }
    std::string label = cmd.GetDisplayLabel();
    if (FuzzyMatch(query, label) || FuzzyMatch(query, cmd.id)) {
      matches.push_back({_MatchTier(query, label), &cmd});
    }
  }
  // The closest first; in the order they were registered within each.
  std::stable_sort(matches.begin(), matches.end(), [](const auto &a, const auto &b) { return a.first < b.first; });
  std::vector<const Command *> result;
  for (auto &[tier, cmd] : matches) result.push_back(cmd);
  return result;
}

void CommandRegistry::Clear()
{
  commands.clear();
  id_index.clear();
}
