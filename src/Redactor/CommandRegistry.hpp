#pragma once

#include "Command.hpp"
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

struct CommandRegistry {
  std::vector<Command> commands;
  std::unordered_map<std::string, size_t> id_index;

  void Register(Command cmd);
  auto Get(std::string_view id) const -> const Command *;
  auto GetAll() const -> const std::vector<Command> &;
  auto Execute(std::string_view id, CommandContext &ctx) -> bool;
  auto FindMatching(std::string_view query, const CommandContext &ctx) const -> std::vector<const Command *>;
  void Clear();
};
