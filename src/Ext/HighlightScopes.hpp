#pragma once

#include "Basics/Types.hpp"
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

struct HighlightStyle
{
  Rgba color;
};

// Transparent, so a scope name looks up without first copying it into a string.
struct ScopeNameHash : std::hash<std::string_view>
{
  using is_transparent = void;
};

struct HighlightScopes
{
  using Id = I32;

  std::vector<HighlightStyle> styles;
  std::unordered_map<std::string, Id, ScopeNameHash, std::equal_to<>> id_map;

  void Register(std::string_view scope, HighlightStyle style);
  auto Map(std::string_view scope) const -> Id ;
  auto HasScope(std::string_view scope) const -> bool;
  auto Get(Id id) const -> std::optional<HighlightStyle>;
  auto GetOr(Id id, HighlightStyle alt) const -> HighlightStyle;
};