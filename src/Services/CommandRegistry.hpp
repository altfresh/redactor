#pragma once

#include "Basics/Types.hpp"
#include "Command.hpp"
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

struct CommandRegistry {
  std::vector<Command> commands;
  std::unordered_map<std::string, size_t> id_index;

  // Bumped by Register and Clear: whatever is derived from the commands'
  // labels (FindMatching's cache, the palette's rows) checks it to go stale.
  U64 generation = 0;

  void Register(Command cmd);
  auto Get(std::string_view id) const -> const Command *;
  auto GetAll() const -> const std::vector<Command> &;
  auto Execute(std::string_view id, CommandContext &ctx) -> bool;
  auto FindMatching(std::string_view query, const CommandContext &ctx) const -> std::vector<const Command *>;
  // The same, into `out` (replaced), so a caller that runs every frame keeps its capacity.
  void FindMatching(std::string_view query, const CommandContext &ctx, std::vector<const Command *> &out) const;
  void Clear();

private:
  // The last query's matches before the enablement check: the commands whose
  // label or id contains it, closest first. Rebuilt when the query or the
  // generation changes, so typing re-matches but an idle palette doesn't.
  struct Match {
    int tier;
    size_t index;
  };
  mutable bool match_valid = false;
  mutable std::string match_query;
  mutable U64 match_generation = 0;
  mutable std::vector<Match> matches;
  // Each command's GetDisplayLabel, for the generation labels_generation.
  mutable bool labels_valid = false;
  mutable U64 labels_generation = 0;
  mutable std::vector<std::string> labels;
};
