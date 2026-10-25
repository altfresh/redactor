#include "CommandRegistry.hpp"
#include <algorithm>
#include <cctype>

void CommandRegistry::Register(Command cmd)
{
  generation++;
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
  std::vector<const Command *> result;
  FindMatching(query, ctx, result);
  return result;
}

void CommandRegistry::FindMatching(std::string_view query, const CommandContext &ctx, std::vector<const Command *> &out) const
{
  if (!labels_valid || labels_generation != generation || labels.size() != commands.size()) {
    labels_valid = true;
    labels_generation = generation;
    labels.clear();
    for (const Command &cmd : commands) {
      labels.push_back(cmd.GetDisplayLabel());
    }
  }
  if (!match_valid || match_generation != generation || match_query != query) {
    match_valid = true;
    match_generation = generation;
    match_query = query;
    matches.clear();
    for (size_t i = 0; i < commands.size(); i++) {
      if (FuzzyMatch(query, labels[i]) || FuzzyMatch(query, commands[i].id)) {
        matches.push_back({_MatchTier(query, labels[i]), i});
      }
    }
    // The closest first; in the order they were registered within each.
    std::stable_sort(matches.begin(), matches.end(), [](const Match &a, const Match &b) { return a.tier < b.tier; });
  }
  // Enablement is checked on every call: it can change while the query doesn't.
  out.clear();
  for (const Match &match : matches) {
    const Command *cmd = &commands[match.index];
    if (cmd->is_enabled && !cmd->is_enabled(ctx)) {
      continue;
    }
    out.push_back(cmd);
  }
}

void CommandRegistry::Clear()
{
  generation++;
  commands.clear();
  id_index.clear();
}
